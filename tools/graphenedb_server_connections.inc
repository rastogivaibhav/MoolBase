// Receives requests on one thread, so a slow client occupies a table slot
// instead of a worker. Workers only ever see requests that finished arriving.

// How many connections may be receiving at once.
static size_t receiving_capacity(size_t queue_capacity) {
  return std::max<size_t>(16, queue_capacity);
}

// False only when the listening socket itself is unusable.
static bool accept_error_is_transient(int error) {
  return error != EBADF && error != EINVAL && error != ENOTSOCK &&
         error != EOPNOTSUPP && error != EFAULT;
}

class ConnectionReader {
 public:
  using Clock = std::chrono::steady_clock;
  using Dispatch = std::function<bool(ConnectionTask)>;

  struct Limits {
    size_t max_connections{0};
    size_t max_request_bytes{0};
    size_t max_buffered_bytes{0};  // Receiving, queued and active together.
    Clock::duration idle_timeout{};
    Clock::duration total_timeout{};
  };

  ConnectionReader(Limits limits, std::atomic<size_t>& buffered_bytes,
                   ServerMetrics& metrics, Dispatch dispatch)
      : limits_(limits), buffered_bytes_(buffered_bytes), metrics_(metrics), dispatch_(std::move(dispatch)) {}
  ConnectionReader(const ConnectionReader&) = delete;
  ConnectionReader& operator=(const ConnectionReader&) = delete;

  // Waits briefly for activity and handles it. False when the listener failed.
  bool poll_once(int listen_fd) {
    polled_.assign(1, pollfd{listen_fd, POLLIN, 0});
    for (const auto& connection : connections_) polled_.push_back(pollfd{connection.fd, POLLIN, 0});
    if (::poll(polled_.data(), static_cast<nfds_t>(polled_.size()), 100) < 0) {
      if (errno != EINTR) std::this_thread::sleep_for(std::chrono::milliseconds(50));
      return true;
    }
    const auto now = Clock::now();
    std::vector<Connection> receiving;
    receiving.reserve(connections_.size());
    for (size_t i = 0; i < connections_.size(); ++i) {
      if (!advance(connections_[i], polled_[i + 1].revents != 0, now)) receiving.push_back(std::move(connections_[i]));
    }
    connections_ = std::move(receiving);
    while (buffered_bytes_.load(std::memory_order_relaxed) > limits_.max_buffered_bytes && !connections_.empty()) {
      evict_oldest();
    }
    if (polled_[0].revents == 0) return true;
    return (polled_[0].revents & POLLNVAL) == 0 && accept_ready(listen_fd, now);
  }

  // Dispatches requests that have already arrived in full and closes the rest.
  void finish() {
    const auto now = Clock::now();
    for (auto& connection : connections_) {
      if (!advance(connection, true, now)) discard(connection);
    }
    connections_.clear();
  }

 private:
  struct Connection {
    int fd{-1};
    std::string peer_ip;
    ReceivedRequest request;
    Clock::time_point accepted_at;
    Clock::time_point last_activity;
  };

  // True when the connection was dispatched or closed.
  bool advance(Connection& connection, bool readable, Clock::time_point now) {
    if (readable) {
      char buffer[16384];
      const ssize_t count = ::recv(connection.fd, buffer, sizeof(buffer), MSG_DONTWAIT);
      if (count > 0) {
        connection.request.bytes.append(buffer, static_cast<size_t>(count));
        buffered_bytes_.fetch_add(static_cast<size_t>(count), std::memory_order_relaxed);
        connection.last_activity = now;
        if (request_complete(connection.request)) return dispatch(connection);
      } else if (count == 0 && !connection.request.bytes.empty()) {
        connection.request.incomplete = true;
        return dispatch(connection);
      } else if (count == 0 || (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)) {
        discard(connection);
        return true;
      }
    }
    if (now - connection.last_activity >= limits_.idle_timeout ||
        now - connection.accepted_at >= limits_.total_timeout) {
      connection.request.timed_out = true;
      return dispatch(connection);
    }
    return false;
  }

  // Also true when the request can already be refused.
  bool request_complete(ReceivedRequest& request) const {
    if (request.bytes.size() > limits_.max_request_bytes) return request.too_large = true;
    if (request.body_start == 0) {
      const size_t header_end = request.bytes.find("\r\n\r\n", request.header_scanned);
      if (header_end == std::string::npos) {
        request.header_scanned = request.bytes.size() - std::min<size_t>(3, request.bytes.size());
        return false;
      }
      request.body_start = header_end + 4;
      const std::string headers = request.bytes.substr(0, request.body_start);
      const std::string encoding = lower_copy(header_value(headers, "transfer-encoding"));
      if (!encoding.empty() && encoding != "identity") return request.unsupported_transfer_encoding = true;
      const auto length = parse_content_length(headers);
      request.content_length_present = length.present;
      if (!length.valid) return request.malformed_content_length = true;
      request.content_length = length.value;
      // Subtract rather than add: the declared length may be near SIZE_MAX.
      if (length.value > limits_.max_request_bytes - request.body_start) return request.too_large = true;
    }
    return request.bytes.size() - request.body_start >= request.content_length;
  }

  bool accept_ready(int listen_fd, Clock::time_point now) {
    for (int accepted = 0; accepted < 64; ++accepted) {
      sockaddr_in peer{};
      socklen_t peer_len = sizeof(peer);
      const int fd = ::accept(listen_fd, reinterpret_cast<sockaddr*>(&peer), &peer_len);
      if (fd < 0) {
        const int error = errno;
        if (error == EAGAIN || error == EWOULDBLOCK) return true;
        if (!accept_error_is_transient(error)) {
          if (!g_stop) std::cerr << "accept: " << std::strerror(error) << "\n";
          return false;
        }
        // The pending connection stays queued, so an immediate retry would spin.
        if (error == EMFILE || error == ENFILE || error == ENOBUFS || error == ENOMEM) {
          std::this_thread::sleep_for(std::chrono::milliseconds(50));
          return true;
        }
        continue;
      }
      // Some systems let accepted sockets inherit O_NONBLOCK; responses block.
      ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL, 0) & ~O_NONBLOCK);
      if (connections_.size() >= limits_.max_connections) {
        // A normal request arrives within a second, so an older one is stalling.
        if (now - connections_.front().accepted_at < std::chrono::seconds(1)) {
          refuse(fd);
          continue;
        }
        evict_oldest();
      }
      char address[INET_ADDRSTRLEN]{};
      const char* ip = ::inet_ntop(AF_INET, &peer.sin_addr, address, sizeof(address));
      Connection connection{fd, ip ? ip : "unknown", {}, now, now};
      if (!advance(connection, true, now)) connections_.push_back(std::move(connection));
    }
    return true;
  }

  bool dispatch(Connection& connection) {
    const int fd = connection.fd;
    const size_t held = connection.request.bytes.size();
    if (!dispatch_(ConnectionTask{fd, std::move(connection.peer_ip), std::move(connection.request)})) {
      buffered_bytes_.fetch_sub(held, std::memory_order_relaxed);
      send_overloaded(fd);
    }
    return true;
  }

  void evict_oldest() {
    buffered_bytes_.fetch_sub(connections_.front().request.bytes.size(), std::memory_order_relaxed);
    refuse(connections_.front().fd);
    connections_.erase(connections_.begin());
  }

  void refuse(int fd) {
    metrics_.queue_rejected.fetch_add(1, std::memory_order_relaxed);
    send_overloaded(fd);
  }

  // Never waits for the client: this thread serves every other connection.
  static void send_overloaded(int fd) {
    const auto reply = response(503, "{\"error\":\"server_overloaded\"}", {}, "application/json", 1);
    (void)::send(fd, reply.data(), reply.size(), MSG_DONTWAIT);
    ::close(fd);
  }

  void discard(Connection& connection) {
    buffered_bytes_.fetch_sub(connection.request.bytes.size(), std::memory_order_relaxed);
    ::close(connection.fd);
  }

  Limits limits_;
  std::atomic<size_t>& buffered_bytes_;
  ServerMetrics& metrics_;
  Dispatch dispatch_;
  std::vector<Connection> connections_;  // Oldest first.
  std::vector<pollfd> polled_;
};
