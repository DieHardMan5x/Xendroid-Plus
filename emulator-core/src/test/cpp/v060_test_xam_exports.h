// For the suites that include a source file of xam exports: they are called as
// the title does, through what each one registers, with the arguments in the
// registers. Include it before that file, in one source file.
#ifndef V060_TEST_XAM_EXPORTS_H_
#define V060_TEST_XAM_EXPORTS_H_

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <map>
#include <string>
#include <string_view>

#include "v060_test_guest_memory.h"
#include "xenia/cpu/export_resolver.h"
#include "xenia/cpu/ppc/ppc_context.h"

namespace xe::kernel::xam {

std::map<std::string_view, cpu::Export*>& TestExports() {
  static std::map<std::string_view, cpu::Export*> exports;
  return exports;
}

cpu::Export* RegisterExport_xam(cpu::Export* export_entry) {
  TestExports()[export_entry->name] = export_entry;
  return export_entry;
}

}  // namespace xe::kernel::xam

// Asked for by the translation of the arguments.
size_t xe::memory::allocation_granularity() { return 0x1000; }

// What the export leaves in r3. One that returns nothing leaves the first
// argument there.
inline uint32_t CallExport(std::string_view name,
                           std::initializer_list<uint32_t> arguments) {
  const auto& exports = xe::kernel::xam::TestExports();
  const auto it = exports.find(name);
  if (it == exports.end()) {
    std::fprintf(stderr, "FAIL: no %.*s\n", int(name.size()), name.data());
    std::exit(1);
  }
  static xe::cpu::ppc::PPCContext context;
  context.virtual_membase = xe::TestMemory()->virtual_membase();
  size_t index = 3;
  for (const uint32_t argument : arguments) {
    context.r[index++] = argument;
  }
  it->second->function_data.trampoline(&context);
  return uint32_t(context.r[3]);
}

// The title's memory at an address.
template <typename T>
T* Guest(uint32_t address) {
  return xe::TestMemory()->TranslateVirtual<T*>(address);
}
inline uint32_t ReadGuest32(uint32_t address) {
  return Guest<xe::be<uint32_t>>(address)->get();
}
inline void WriteGuest32(uint32_t address, uint32_t value) {
  *Guest<xe::be<uint32_t>>(address) = value;
}
inline void WriteGuestText(uint32_t address, const std::string& text) {
  std::memcpy(Guest<char>(address), text.c_str(), text.size() + 1);
}

#endif  // V060_TEST_XAM_EXPORTS_H_
