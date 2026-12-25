// Hands each line to the test, formatted as the emulator would.
#ifndef STUB_LOGGING_H_
#define STUB_LOGGING_H_
#include <cstdint>
#include <string>
#include <string_view>

#include "third_party/fmt/include/fmt/format.h"

namespace xe {
[[noreturn]] void FatalError(std::string_view message);
namespace logging {
uint32_t GetFrameNumber();
void TestLogLine(char level, std::string line);
}  // namespace logging
}  // namespace xe

#define STUB_XELOG(level, ...) \
  ::xe::logging::TestLogLine(level, ::fmt::format(__VA_ARGS__))
#define XELOGE(...) STUB_XELOG('e', __VA_ARGS__)
#define XELOGW(...) STUB_XELOG('w', __VA_ARGS__)
#define XELOGI(...) STUB_XELOG('i', __VA_ARGS__)
#define XELOGD(...) STUB_XELOG('d', __VA_ARGS__)
#endif
