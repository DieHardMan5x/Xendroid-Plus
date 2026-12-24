// For the suites that include a source file of exports (xboxkrnl_*.cc): the log
// and the registration do nothing, and KernelState is the suite's own, defined
// after this with what the file uses of it.
#ifndef V060_KERNEL_EXPORT_HOST_H_
#define V060_KERNEL_EXPORT_HOST_H_

#include "v060_test_cvars.h"

// The real one brings in the whole kernel.
#define XENIA_KERNEL_KERNEL_STATE_H_

#include <cstdio>
#include <string_view>
#include <utility>

#include "xenia/base/logging.h"
#include "xenia/base/string_buffer.h"
#include "xenia/base/string_util.h"
#include "xenia/cpu/export_resolver.h"
#include "xenia/cpu/processor.h"
#include "xenia/kernel/kernel.h"
#include "xenia/kernel/util/kernel_fwd.h"

#define EXPORT_CHECK(condition)                                    \
  do {                                                             \
    if (!(condition)) {                                            \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, \
                   #condition);                                    \
      std::exit(1);                                                \
    }                                                              \
  } while (0)

namespace cvars {
bool log_high_frequency_kernel_calls = false;
}

namespace xe {

namespace logging {
bool ShouldLog(LogLevel, uint32_t) { return false; }
namespace internal {
std::pair<char*, size_t> GetThreadBuffer() {
  static char buffer[1024];
  return {buffer, sizeof(buffer)};
}
void AppendLogLine(LogLevel, char, size_t) {}
}  // namespace internal
}  // namespace logging

void StringBuffer::Reset() {}
void StringBuffer::Append(char) {}
void StringBuffer::Append(const char*) {}
void StringBuffer::AppendHexUInt32(uint32_t) {}
void StringBuffer::AppendParenthesizedHexUInt32(uint32_t) {}
std::string_view StringBuffer::to_string_view() const { return {}; }

namespace kernel {

namespace shim {
StringBuffer* thread_local_string_buffer() { std::abort(); }
}  // namespace shim

namespace xboxkrnl {
cpu::Export* RegisterExport_xboxkrnl(cpu::Export* export_entry) {
  return export_entry;
}
}  // namespace xboxkrnl

}  // namespace kernel
}  // namespace xe

#endif  // V060_KERNEL_EXPORT_HOST_H_
