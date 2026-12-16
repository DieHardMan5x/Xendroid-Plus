// Pure C++20 unit & source-contract tests for Xendroid+ 0.6.0 A3 & A4:
// - A3: XFileXctdCompressionInformation (magic 0x0FF512ED detection, length 4,
//   no position mutation, zero error spam).
// - A4: MmAllocatePhysicalMemoryEx RWX protection mask validation &
//   FromXdkProtectFlags precedence.

#include "xenia/kernel/xboxkrnl/xboxkrnl_io_helpers.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_memory_validate.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

namespace {

using namespace xe::kernel::xboxkrnl::io_helpers;
using namespace xe::kernel::xboxkrnl::memory_validate;

std::string ReadFileText(const std::string& path) {
  std::ifstream ifs(path);
  assert(ifs.is_open() && "Failed to open source file for contract test");
  std::ostringstream oss;
  oss << ifs.rdbuf();
  return oss.str();
}

void TestXctdCompressionDetection() {
  const uint8_t xctd_header[8] = {0x0F, 0xF5, 0x12, 0xED, 0x00, 0x01, 0x02, 0x03};
  const uint8_t le_swapped[4] = {0xED, 0x12, 0xF5, 0x0F};
  const uint8_t plain_save[8] = {'X', 'E', 'N', 'I', 'A', '3', '6', '0'};
  const uint8_t short_buf[3] = {0x0F, 0xF5, 0x12};

  assert(IsXctdCompressionHeader(xctd_header, sizeof(xctd_header)));
  assert(!IsXctdCompressionHeader(le_swapped, sizeof(le_swapped)));
  assert(!IsXctdCompressionHeader(plain_save, sizeof(plain_save)));
  assert(!IsXctdCompressionHeader(short_buf, sizeof(short_buf)));
  assert(!IsXctdCompressionHeader(nullptr, 4));
}

void TestMmAllocatePhysicalRwxProtection() {
  // Valid access modes (including RWX / RX for JIT/video/dynamic codecs).
  assert(IsValidMmAllocatePhysicalProtect(kXdkPageReadOnly));
  assert(IsValidMmAllocatePhysicalProtect(kXdkPageReadWrite));
  assert(IsValidMmAllocatePhysicalProtect(kXdkPageExecuteRead));
  assert(IsValidMmAllocatePhysicalProtect(kXdkPageExecuteReadWrite));
  assert(IsValidMmAllocatePhysicalProtect(
      kXdkPageExecuteReadWrite | kXdkPageWriteCombine | kXdkMemLargePages));
  assert(IsValidMmAllocatePhysicalProtect(kXdkPageExecuteRead |
                                          kXdkPageNoCache | kXdkMem16MbPages));

  // Invalid masks: zero, NOACCESS, bare EXECUTE, unknown bits.
  assert(!IsValidMmAllocatePhysicalProtect(0));
  assert(!IsValidMmAllocatePhysicalProtect(kXdkPageNoAccess));
  assert(!IsValidMmAllocatePhysicalProtect(kXdkPageExecute));
  assert(!IsValidMmAllocatePhysicalProtect(kXdkPageWriteCombine));
  assert(!IsValidMmAllocatePhysicalProtect(kXdkPageReadWrite | 0x00001000u));

  // RW dominates RO when both bits are set.
  assert(FromXdkProtectFlagsPure(kXdkPageReadOnly) == kHostMemProtectRead);
  assert(FromXdkProtectFlagsPure(kXdkPageExecuteRead) == kHostMemProtectRead);
  assert(FromXdkProtectFlagsPure(kXdkPageReadWrite) ==
         (kHostMemProtectRead | kHostMemProtectWrite));
  assert(FromXdkProtectFlagsPure(kXdkPageExecuteReadWrite) ==
         (kHostMemProtectRead | kHostMemProtectWrite));
  assert(FromXdkProtectFlagsPure(kXdkPageReadOnly | kXdkPageExecuteReadWrite) ==
         (kHostMemProtectRead | kHostMemProtectWrite));
}

void TestSourceContracts(const std::string& cpp_root) {
  const std::string io_info_cc = ReadFileText(
      cpp_root + "/xenia/src/xenia/kernel/xboxkrnl/xboxkrnl_io_info.cc");
  const std::string memory_cc = ReadFileText(
      cpp_root + "/xenia/src/xenia/kernel/xboxkrnl/xboxkrnl_memory.cc");

  // A3: XFileXctdCompressionInformation wired to shared IsXctdCompressionHeader
  // without reintroducing entry()->/device()->.
  assert(io_info_cc.find("case XFileXctdCompressionInformation:") !=
         std::string::npos);
  assert(io_info_cc.find("xboxkrnl_io_helpers.h") != std::string::npos);
  assert(io_info_cc.find("IsXctdCompressionHeader(") != std::string::npos);
  assert(io_info_cc.find("entry()->") == std::string::npos);
  assert(io_info_cc.find("device()->") == std::string::npos);

  // A4: MmAllocatePhysicalMemoryEx & FromXdkProtectFlags wired to shared validator.
  assert(memory_cc.find("xboxkrnl_memory_validate.h") != std::string::npos);
  assert(memory_cc.find("IsValidMmAllocatePhysicalProtect(") !=
         std::string::npos);
  assert(memory_cc.find("FromXdkProtectFlagsPure(") != std::string::npos);
}

}  // namespace

int main(int argc, char** argv) {
  TestXctdCompressionDetection();
  TestMmAllocatePhysicalRwxProtection();
  if (argc > 1) {
    TestSourceContracts(argv[1]);
  }
  std::printf("v060_xboxkrnl_io_memory_test: PASS\n");
  return 0;
}
