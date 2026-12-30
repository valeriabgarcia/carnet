#pragma once

#include <cstdio>
#include <format>
#include <print>
#include <system_error>
#include <utility>

namespace carnet {

// std::println() for messages that nobody may be there to read. It ignores a closed or missing output, which makes
// std::println() throw.
template <typename... Args>
void printMessage(std::FILE* stream, std::format_string<Args...> format, Args&&... args) {
  try {
    std::println(stream, format, std::forward<Args>(args)...);
  } catch (const std::system_error&) {
  }
}

} // namespace carnet
