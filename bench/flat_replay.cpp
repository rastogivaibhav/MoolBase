// Compare two FlatVectorIndex headers on the same Phase 3B corpus.
// Arguments: dimension, data file, binary output containing (ID,score) pairs.
#include "graphene/vector_index.hpp"

#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

int main(int argc, char** argv) {
  if (argc != 4) throw std::invalid_argument("dimension data output");
  const unsigned dim = std::stoul(argv[1]);
  if (dim != 100 && dim != 384) throw std::invalid_argument("Phase 3B dimensions required");
  std::ifstream in(argv[2], std::ios::binary);
  in.exceptions(std::ios::failbit | std::ios::badbit);
  std::ofstream out(argv[3], std::ios::binary);
  out.exceptions(std::ios::failbit | std::ios::badbit);
  std::vector<float> row(dim);
  auto read = [&] { in.read(reinterpret_cast<char*>(row.data()), dim * sizeof(float)); };
  graphene::FlatVectorIndex index(dim);
  for (unsigned id = 0; id < 100000; ++id) {
    read();
    if (!index.add(id, row)) throw std::runtime_error("failed to index row");
  }
  for (int i = 0; i < 100; ++i) read();  // Skip replacements.
  using Clock = std::chrono::steady_clock;
  std::vector<double> timings;
  for (int i = -5; i < 1000; ++i) {
    read();
    auto start = Clock::now();
    auto hits = index.search(row, 10);
    auto end = Clock::now();
    if (hits.size() != 10) throw std::runtime_error("short result");
    if (i < 0) continue;
    timings.push_back(std::chrono::duration<double, std::milli>(end - start).count());
    for (const auto& h : hits) {
      out.write(reinterpret_cast<const char*>(&h.node_id), sizeof(h.node_id));
      out.write(reinterpret_cast<const char*>(&h.score), sizeof(h.score));
    }
  }
  out.close();
  std::sort(timings.begin(), timings.end());
  std::cout << "p50_ms=" << timings[499] << " p95_ms=" << timings[949] << '\n';
}
