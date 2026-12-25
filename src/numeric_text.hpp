#pragma once
// Durable numbers must read back the same whatever locale the host selects, so
// nothing stored may go through the global C or C++ locale.
#include <algorithm>
#include <charconv>
#include <locale>
#include <string>
#include <utility>

namespace graphene::numeric_text {

// Creates a stream that formats and parses independently of the host locale.
template <typename Stream, typename... Args>
Stream classic(Args&&... args) {
  Stream stream(std::forward<Args>(args)...);
  stream.imbue(std::locale::classic());
  return stream;
}

// Parses all of text. Earlier versions wrote the host's decimal separator, so a
// comma is accepted in its place.
inline bool parse_double(std::string text, double* out) {
  std::replace(text.begin(), text.end(), ',', '.');
  const char* end = text.data() + text.size();
  const auto result = std::from_chars(text.data(), end, *out);
  return result.ec == std::errc{} && result.ptr == end;
}

} // namespace graphene::numeric_text
