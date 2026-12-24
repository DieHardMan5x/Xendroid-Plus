// The title's memory for the suites that include production sources: an
// xe::Memory over an array of the test, without the heaps of memory.cc. Include
// it after v060_kernel_export_host.h, in one source file.
#ifndef V060_TEST_GUEST_MEMORY_H_
#define V060_TEST_GUEST_MEMORY_H_

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "xenia/memory.h"

namespace xe {

// What SystemHeapAlloc gives starts at the second half; the first is the test's.
constexpr uint32_t kTestGuestMemorySize = 0x100000;
constexpr uint32_t kTestSystemHeapStart = kTestGuestMemorySize / 2;
alignas(0x1000) uint8_t test_guest_memory[kTestGuestMemorySize];
uint32_t test_system_heap_next = kTestSystemHeapStart;
std::vector<uint32_t> test_system_heap_freed;

// The heaps come with the constructor of Memory, so none runs. The base is
// private: an explicit instantiation may name it anyway.
void SetTestMemoryBase(Memory* memory, uint8_t* base);
template <auto Member>
struct TestMemoryBase {
  friend void SetTestMemoryBase(Memory* memory, uint8_t* base) {
    memory->*Member = base;
  }
};
template struct TestMemoryBase<&Memory::virtual_membase_>;

Memory* TestMemory() {
  alignas(Memory) static uint8_t storage[sizeof(Memory)];
  static Memory* const memory = [] {
    auto* const instance = reinterpret_cast<Memory*>(storage);
    SetTestMemoryBase(instance, test_guest_memory);
    return instance;
  }();
  return memory;
}

// Everything the last case left there is gone, and what no one writes shows.
void ResetTestMemory(uint8_t fill = 0xCD) {
  std::memset(test_guest_memory, fill, sizeof(test_guest_memory));
  test_system_heap_next = kTestSystemHeapStart;
  test_system_heap_freed.clear();
}

const BaseHeap* Memory::LookupHeap(uint32_t) const { return nullptr; }

uint32_t Memory::HostToGuestVirtual(const void* host_address) const {
  return uint32_t(static_cast<const uint8_t*>(host_address) -
                  virtual_membase_);
}

uint32_t Memory::SystemHeapAlloc(uint32_t size, uint32_t alignment, uint32_t) {
  const uint32_t address =
      (test_system_heap_next + alignment - 1) & ~(alignment - 1);
  if (size > kTestGuestMemorySize - address) {
    return 0;
  }
  test_system_heap_next = address + size;
  std::memset(test_guest_memory + address, 0, size);
  return address;
}

void Memory::SystemHeapFree(uint32_t address, uint32_t*) {
  test_system_heap_freed.push_back(address);
}

// memory.cc of base does these with instructions of the host the tests may lack.
template <typename T>
void TestCopyAndSwap(void* dest, const void* src, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    T value;
    std::memcpy(&value, static_cast<const uint8_t*>(src) + i * sizeof(T),
                sizeof(T));
    value = byte_swap(value);
    std::memcpy(static_cast<uint8_t*>(dest) + i * sizeof(T), &value, sizeof(T));
  }
}
void copy_and_swap_16_aligned(void* dest, const void* src, size_t count) {
  TestCopyAndSwap<uint16_t>(dest, src, count);
}
void copy_and_swap_16_unaligned(void* dest, const void* src, size_t count) {
  TestCopyAndSwap<uint16_t>(dest, src, count);
}
void copy_and_swap_32_aligned(void* dest, const void* src, size_t count) {
  TestCopyAndSwap<uint32_t>(dest, src, count);
}
void copy_and_swap_32_unaligned(void* dest, const void* src, size_t count) {
  TestCopyAndSwap<uint32_t>(dest, src, count);
}
void copy_and_swap_64_aligned(void* dest, const void* src, size_t count) {
  TestCopyAndSwap<uint64_t>(dest, src, count);
}
void copy_and_swap_64_unaligned(void* dest, const void* src, size_t count) {
  TestCopyAndSwap<uint64_t>(dest, src, count);
}

}  // namespace xe

#endif  // V060_TEST_GUEST_MEMORY_H_
