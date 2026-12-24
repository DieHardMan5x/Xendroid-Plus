// v0.6.0 (#78): what a title may allocate and free, and addresses outside the
// page table of a heap. memory.cc and xboxkrnl_memory.cc are the production
// files, on address space the test reserves; the rest of the kernel is faked.

#include "v060_kernel_export_host.h"

#include <memory>
#include <vector>

#if defined(_WIN32)
extern "C" {
__declspec(dllimport) void* __stdcall VirtualAlloc(void*, size_t, unsigned long,
                                                   unsigned long);
__declspec(dllimport) int __stdcall VirtualFree(void*, size_t, unsigned long);
}
#else
#include <sys/mman.h>
#endif

#include "xenia/memory.cc"

namespace xe::kernel {
class KernelState {
 public:
  explicit KernelState(Memory* memory) : memory_(memory) {}
  Memory* memory() const { return memory_; }
  cpu::Processor* processor() const { return nullptr; }

 private:
  Memory* memory_;
};
}  // namespace xe::kernel

#include "xenia/kernel/xboxkrnl/xboxkrnl_memory.cc"

namespace xe {

// The host memory: address space reserved where Memory asks for each view, and
// committed only where the test's allocations are.
namespace memory {

size_t page_size() { return 0x1000; }
size_t allocation_granularity() { return 0x1000; }

FileMappingHandle CreateFileMappingHandle(const std::filesystem::path&, size_t,
                                          PageAccess, bool) {
  return (FileMappingHandle)(intptr_t(1));
}
void CloseFileMappingHandle(FileMappingHandle, const std::filesystem::path&) {}

#if defined(_WIN32)
void* MapFileView(FileMappingHandle, void* base, size_t length, PageAccess,
                  size_t) {
  return VirtualAlloc(base, length, 0x2000 /* MEM_RESERVE */, 4);
}
bool UnmapFileView(FileMappingHandle, void* base, size_t) {
  return VirtualFree(base, 0, 0x8000 /* MEM_RELEASE */) != 0;
}
void* AllocFixed(void* base, size_t length, AllocationType, PageAccess) {
  // Memory::Initialize commits all of the physical memory, which no test needs.
  return length > 0x1000000
             ? base
             : VirtualAlloc(base, length, 0x1000 /* MEM_COMMIT */, 4);
}
#else
void* MapFileView(FileMappingHandle, void* base, size_t length, PageAccess,
                  size_t) {
  void* view =
      mmap(base, length, PROT_READ | PROT_WRITE,
           MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (view != base && view != MAP_FAILED) {
    munmap(view, length);
  }
  return view == base ? view : nullptr;
}
bool UnmapFileView(FileMappingHandle, void* base, size_t length) {
  return munmap(base, length) == 0;
}
void* AllocFixed(void* base, size_t, AllocationType, PageAccess) {
  return base;
}
#endif

bool DeallocFixed(void*, size_t, DeallocationType) { return true; }
bool Protect(void*, size_t, PageAccess, PageAccess* old_access) {
  if (old_access) {
    *old_access = PageAccess::kReadWrite;
  }
  return true;
}
bool ReserveFileViewPages(void*, size_t) { return false; }
void* MapFileViewPages(FileMappingHandle, void*, size_t, PageAccess, size_t) {
  return nullptr;
}
bool ReleaseFileViewPages(FileMappingHandle, void*, size_t) { return true; }
void AdviseHugePages(void*, size_t) {}

}  // namespace memory

void FatalError(const std::string_view) { std::abort(); }
uint64_t Clock::QueryHostTickCount() { return 0; }
void ByteStream::Read(uint8_t*, size_t) { std::abort(); }
void ByteStream::Write(const uint8_t*, size_t) { std::abort(); }

bool IsGuestRamOpaqueFdEnabled() { return false; }
GuestRamOpaqueFd::~GuestRamOpaqueFd() = default;
bool GuestRamOpaqueFd::TryAllocateAndProbe(const std::string&, size_t) {
  return false;
}
void GuestRamOpaqueFd::Shutdown() {}

namespace cpu {

MMIOHandler* MMIOHandler::global_handler_ = nullptr;
MMIOHandler::MMIOHandler(uint8_t*, uint8_t*, uint8_t*, HostToGuestVirtual,
                         const void*, AccessViolationCallback, void*,
                         MmioAccessRecordCallback, void*) {}
MMIOHandler::~MMIOHandler() = default;
std::unique_ptr<MMIOHandler> MMIOHandler::Install(
    uint8_t* virtual_membase, uint8_t* physical_membase, uint8_t* membase_end,
    HostToGuestVirtual host_to_guest, const void* host_to_guest_context,
    AccessViolationCallback violation, void* violation_context,
    MmioAccessRecordCallback record, void* record_context) {
  return std::unique_ptr<MMIOHandler>(new MMIOHandler(
      virtual_membase, physical_membase, membase_end, host_to_guest,
      host_to_guest_context, violation, violation_context, record,
      record_context));
}
bool MMIOHandler::RegisterRange(uint32_t, uint32_t, uint32_t, void*,
                                MMIOReadCallback, MMIOWriteCallback) {
  return true;
}
MMIORange* MMIOHandler::LookupRange(uint32_t) { return nullptr; }

std::vector<Module*> Processor::GetModules() { return {}; }
void Processor::InvalidateCodeRange(uint32_t, uint32_t) {}
bool XexModule::GetPageSectionType(uint32_t, xex2_section_type*) const {
  return false;
}

}  // namespace cpu

namespace kernel {

static KernelState* test_kernel_state = nullptr;
KernelState* kernel_state() { return test_kernel_state; }

}  // namespace kernel
}  // namespace xe

using namespace xe;
using namespace xe::kernel;

static constexpr uint32_t kReadWrite = kMemoryProtectRead | kMemoryProtectWrite;
static constexpr uint32_t kReserveCommit =
    kMemoryAllocationReserve | kMemoryAllocationCommit;

// An export's answer: the status and what it left in the title's variables.
struct Answer {
  uint32_t status;
  uint32_t base;
  uint32_t size;
};

static Answer Allocate(uint32_t base, uint32_t size, uint32_t type,
                       uint32_t protect = X_PAGE_READWRITE) {
  xe::be<uint32_t> base_be = base, size_be = size;
  const uint32_t status = xboxkrnl::NtAllocateVirtualMemory_entry(
      reinterpret_cast<uint32_t*>(&base_be),
      reinterpret_cast<uint32_t*>(&size_be), type, protect, 0);
  return {status, base_be, size_be};
}

static Answer Free(uint32_t base, uint32_t size, uint32_t type) {
  xe::be<uint32_t> base_be = base, size_be = size;
  const uint32_t status = xboxkrnl::NtFreeVirtualMemory_entry(
      reinterpret_cast<uint32_t*>(&base_be),
      reinterpret_cast<uint32_t*>(&size_be), type, 0);
  return {status, base_be, size_be};
}

// The base of the region an address is in, or 0 when its page is free.
static uint32_t RegionOf(uint32_t address, uint32_t* size = nullptr,
                         uint32_t* state = nullptr) {
  HeapAllocationInfo info = {};
  EXPORT_CHECK(
      kernel_memory()->LookupHeap(address)->QueryRegionInfo(address, &info));
  if (size) {
    *size = info.allocation_size;
  }
  if (state) {
    *state = info.state;
  }
  return info.state ? info.allocation_base : 0;
}

// Every query and Release answer false for an address with no page, on both
// sides of the heap, without reading past the page table.
static void TestAddressesOutsideThePageTable() {
  for (const uint32_t page_size : {0x1000u, 0x10000u}) {
    BaseHeap* heap = kernel_memory()->LookupHeapByType(false, page_size);
    const uint32_t end = heap->heap_base() + heap->heap_size();
    const uint32_t free_pages = heap->unreserved_page_count();
    for (const uint32_t address :
         {end, end + page_size - 1, end + page_size, 0xFFFFFFFFu,
          heap->heap_base() - 1}) {
      if (address - heap->heap_base() < heap->heap_size()) {
        continue;
      }
      HeapAllocationInfo info = {};
      uint32_t value = 0, base = address;
      EXPORT_CHECK(!heap->QueryRegionInfo(address, &info));
      EXPORT_CHECK(!heap->QueryRegionInfoUpTo(address, 1, &info));
      EXPORT_CHECK(!heap->QuerySize(address, &value));
      EXPORT_CHECK(!heap->QueryBaseAndSize(&base, &value));
      EXPORT_CHECK(!heap->QueryProtect(address, &value));
      EXPORT_CHECK(!heap->Release(address, &value));
    }
    // The last page and the one after it, which does not exist.
    EXPORT_CHECK(!heap->AllocFixed(end - page_size, 2 * page_size, page_size,
                                   kMemoryAllocationReserve, kReadWrite));
    EXPORT_CHECK(heap->unreserved_page_count() == free_pages);
  }
}

// A free page reads as the start of a region without pages.
static void TestReleaseOfAFreePage() {
  for (const uint32_t page_size : {0x1000u, 0x10000u}) {
    BaseHeap* heap = kernel_memory()->LookupHeapByType(false, page_size);
    const uint32_t free_pages = heap->unreserved_page_count();
    EXPORT_CHECK(!heap->Release(heap->heap_base()));
    EXPORT_CHECK(!heap->Release(heap->heap_base() + 0x200000));
    EXPORT_CHECK(heap->unreserved_page_count() == free_pages);

    uint32_t address = 0, size = 0;
    EXPORT_CHECK(heap->Alloc(4 * page_size, page_size, kReserveCommit,
                             kReadWrite, false, &address));
    // Only the start of the region releases it, and once.
    EXPORT_CHECK(!heap->Release(address + page_size));
    EXPORT_CHECK(heap->Release(address, &size) && size == 4 * page_size);
    EXPORT_CHECK(!heap->Release(address));
    EXPORT_CHECK(heap->unreserved_page_count() == free_pages);
  }
}

// #78: the title gives back a few pages of a reservation and goes on using the
// others, whether they are at the start, in the middle or at the end.
static void TestReleaseOfPartOfAReservation() {
  for (const uint32_t large : {0u, uint32_t(X_MEM_LARGE_PAGES)}) {
    const uint32_t page = large ? 0x10000 : 0x1000;
    for (const uint32_t first : {0u, 3u, 6u}) {
      BaseHeap* heap = kernel_memory()->LookupHeapByType(false, page);
      const uint32_t free_pages = heap->unreserved_page_count();
      const Answer region =
          Allocate(0, 8 * page, X_MEM_RESERVE | X_MEM_COMMIT | large);
      EXPORT_CHECK(region.status == X_STATUS_SUCCESS);
      EXPORT_CHECK(region.size == 8 * page);

      const uint32_t hole = region.base + first * page;
      const Answer freed = Free(hole, 2 * page, X_MEM_RELEASE);
      EXPORT_CHECK(freed.status == X_STATUS_SUCCESS);
      EXPORT_CHECK(freed.base == hole && freed.size == 2 * page);
      EXPORT_CHECK(heap->unreserved_page_count() == free_pages - 6);

      for (uint32_t i = 0; i < 8; ++i) {
        const uint32_t address = region.base + i * page;
        uint32_t size = 0, state = 0;
        const uint32_t base = RegionOf(address, &size, &state);
        if (i >= first && i < first + 2) {
          EXPORT_CHECK(!base);
          continue;
        }
        // The pages on each side are regions of their own, still committed.
        const bool before = i < first;
        EXPORT_CHECK(base == (before ? region.base : hole + 2 * page));
        EXPORT_CHECK(size == (before ? first : 6 - first) * page);
        EXPORT_CHECK(state == kReserveCommit);
      }

      // Each side goes by its own base, and the pages are free for others.
      if (first) {
        EXPORT_CHECK(Free(region.base, 0, X_MEM_RELEASE).size == first * page);
      }
      if (first < 6) {
        const Answer rest = Free(hole + 2 * page, 0, X_MEM_RELEASE);
        EXPORT_CHECK(rest.status == X_STATUS_SUCCESS);
        EXPORT_CHECK(rest.size == (6 - first) * page);
      }
      EXPORT_CHECK(heap->unreserved_page_count() == free_pages);
      EXPORT_CHECK(heap->AllocFixed(region.base, 8 * page, page,
                                    kMemoryAllocationReserve, kReadWrite));
      EXPORT_CHECK(heap->Release(region.base));
    }
  }
}

static void TestFreeStatuses() {
  const Answer a = Allocate(0, 0x10000, X_MEM_RESERVE | X_MEM_COMMIT);
  const Answer b = Allocate(a.base + 0x10000, 0x10000, X_MEM_RESERVE);
  EXPORT_CHECK(b.status == X_STATUS_SUCCESS && b.base == a.base + 0x10000);

  // Nothing below changes a page.
  EXPORT_CHECK(Free(a.base, 0, 0).status == X_STATUS_INVALID_PARAMETER);
  EXPORT_CHECK(Free(a.base, 0, X_MEM_DECOMMIT | X_MEM_RELEASE).status ==
               X_STATUS_INVALID_PARAMETER);
  EXPORT_CHECK(Free(0, 0x1000, X_MEM_RELEASE).status ==
               X_STATUS_INVALID_PARAMETER);
  EXPORT_CHECK(Free(a.base, 0x40000000, X_MEM_RELEASE).status ==
               X_STATUS_INVALID_PARAMETER);
  EXPORT_CHECK(Free(b.base + 0x10000, 0, X_MEM_RELEASE).status ==
               X_STATUS_MEMORY_NOT_ALLOCATED);
  EXPORT_CHECK(Free(a.base + 0x1000, 0, X_MEM_RELEASE).status ==
               X_STATUS_FREE_VM_NOT_AT_BASE);
  // A range over two reservations.
  EXPORT_CHECK(Free(a.base + 0xF000, 0x2000, X_MEM_RELEASE).status ==
               X_STATUS_UNABLE_TO_FREE_VM);
  EXPORT_CHECK(Free(a.base + 0xF000, 0x2000, X_MEM_DECOMMIT).status ==
               X_STATUS_UNABLE_TO_FREE_VM);
  uint32_t state = 0;
  EXPORT_CHECK(RegionOf(a.base + 0xF000, nullptr, &state) == a.base);
  EXPORT_CHECK(state == kReserveCommit);
  EXPORT_CHECK(RegionOf(b.base) == b.base);

  // A decommit takes the pages that start inside the range and keeps them
  // reserved. Size 0 takes none.
  Answer freed = Free(a.base, 0, X_MEM_DECOMMIT);
  EXPORT_CHECK(freed.status == X_STATUS_SUCCESS && !freed.size);
  RegionOf(a.base, nullptr, &state);
  EXPORT_CHECK(state == kReserveCommit);
  freed = Free(a.base + 0x800, 0x1000, X_MEM_DECOMMIT);
  EXPORT_CHECK(freed.status == X_STATUS_SUCCESS);
  EXPORT_CHECK(freed.base == a.base + 0x1000 && freed.size == 0x1000);
  RegionOf(a.base, nullptr, &state);
  EXPORT_CHECK(state == kReserveCommit);
  EXPORT_CHECK(RegionOf(a.base + 0x1000, nullptr, &state) == a.base);
  EXPORT_CHECK(state == kMemoryAllocationReserve);

  EXPORT_CHECK(Free(a.base, 0, X_MEM_RELEASE).size == 0x10000);
  EXPORT_CHECK(Free(b.base, 0, X_MEM_RELEASE).size == 0x10000);
  // Once it is gone there is nothing to free.
  EXPORT_CHECK(Free(a.base, 0, X_MEM_RELEASE).status ==
               X_STATUS_MEMORY_NOT_ALLOCATED);
}

static void TestAllocateStatuses() {
  // Placed on a 64 KB boundary, sized in pages.
  const Answer a = Allocate(0, 0x2800, X_MEM_RESERVE);
  EXPORT_CHECK(a.status == X_STATUS_SUCCESS);
  EXPORT_CHECK(!(a.base & 0xFFFF) && a.size == 0x3000);
  const Answer after = Allocate(0, 0x1000, X_MEM_RESERVE);
  EXPORT_CHECK(!(after.base & 0xFFFF) && after.base != a.base);

  // A reservation can't take pages of another, nor a commit pages without one.
  EXPORT_CHECK(Allocate(a.base, 0x1000, X_MEM_RESERVE).status ==
               X_STATUS_CONFLICTING_ADDRESSES);
  EXPORT_CHECK(Allocate(a.base, 0x1000, X_MEM_RESERVE | X_MEM_COMMIT).status ==
               X_STATUS_CONFLICTING_ADDRESSES);
  EXPORT_CHECK(Allocate(a.base + 0x2000, 0x2000, X_MEM_COMMIT).status ==
               X_STATUS_CONFLICTING_ADDRESSES);
  EXPORT_CHECK(Allocate(a.base + 0x3000, 0x1000, X_MEM_COMMIT).status ==
               X_STATUS_CONFLICTING_ADDRESSES);
  uint32_t state = 0;
  RegionOf(a.base + 0x2000, nullptr, &state);
  EXPORT_CHECK(state == kMemoryAllocationReserve);
  EXPORT_CHECK(!RegionOf(a.base + 0x3000));

  // Outside of the title's address space, and sizes that leave it.
  EXPORT_CHECK(Allocate(0x30000000, 0x1000, X_MEM_RESERVE).status ==
               X_STATUS_INVALID_PARAMETER);
  EXPORT_CHECK(Allocate(0x2FFE0000, 0x20000, X_MEM_RESERVE).status ==
               X_STATUS_INVALID_PARAMETER);
  EXPORT_CHECK(Allocate(0x70000000, 0x10000, X_MEM_RESERVE).status ==
               X_STATUS_INVALID_PARAMETER);
  EXPORT_CHECK(Allocate(0, uint32_t(-0x1000), X_MEM_RESERVE).status ==
               X_STATUS_INVALID_PARAMETER);

  // A commit takes the pages that start inside the range, zeroed, and leaves
  // the ones already committed alone.
  Answer commit = Allocate(a.base, 0x1000, X_MEM_COMMIT);
  EXPORT_CHECK(commit.status == X_STATUS_SUCCESS);
  uint8_t* bytes = kernel_memory()->TranslateVirtual(a.base);
  std::memset(bytes, 0xAB, 0x1000);
  commit = Allocate(a.base + 0x800, 0x1000, X_MEM_COMMIT);
  EXPORT_CHECK(commit.status == X_STATUS_SUCCESS);
  EXPORT_CHECK(commit.base == a.base + 0x1000 && commit.size == 0x1000);
  commit = Allocate(a.base, 0x3000, X_MEM_COMMIT);
  EXPORT_CHECK(commit.status == X_STATUS_SUCCESS && commit.size == 0x3000);
  EXPORT_CHECK(bytes[0] == 0xAB && bytes[0xFFF] == 0xAB);
  EXPORT_CHECK(!bytes[0x1000] && !bytes[0x2FFF]);

  // A reset leaves the pages, the base and the size as they are.
  const Answer reset = Allocate(a.base + 4, 0x10, X_MEM_RESET);
  EXPORT_CHECK(reset.status == X_STATUS_SUCCESS);
  EXPORT_CHECK(reset.base == a.base + 4 && reset.size == 0x10);
  EXPORT_CHECK(bytes[0] == 0xAB);

  EXPORT_CHECK(Free(a.base, 0, X_MEM_RELEASE).size == 0x3000);
  EXPORT_CHECK(Free(after.base, 0, X_MEM_RELEASE).size == 0x1000);
}

// A state saved when reservations went up to the kernel page table brings them
// back past the end of the title's space. The title still uses and frees them
// (Forza 4 commits its heap there), but gets no new one.
static void TestRestoredReservationsPastTheSpace() {
  Memory* memory = kernel_memory();
  BaseHeap* heap = memory->LookupHeap(0x3E7F0000);
  // The kernel's own allocations share the range and are never the title's.
  const uint32_t system = memory->SystemHeapAlloc(0x2D8);
  const auto system_is_out_of_reach = [system]() {
    EXPORT_CHECK(Allocate(system, 0x1000, X_MEM_COMMIT).status ==
                 X_STATUS_INVALID_PARAMETER);
    EXPORT_CHECK(Free(system, 0x1000, X_MEM_DECOMMIT).status ==
                 X_STATUS_INVALID_PARAMETER);
    EXPORT_CHECK(Free(system, 0, X_MEM_RELEASE).status ==
                 X_STATUS_INVALID_PARAMETER);
    EXPORT_CHECK(RegionOf(system) == system);
  };
  EXPORT_CHECK(system >= 0x30000000 && system < 0x3E7F0000);
  system_is_out_of_reach();

  EXPORT_CHECK(heap->AllocFixed(0x3E7F0000, 0x10000, 0x1000,
                                kMemoryAllocationReserve, kReadWrite));
  // Nothing was restored yet.
  EXPORT_CHECK(Allocate(0x3E7F6000, 0x1000, X_MEM_COMMIT).status ==
               X_STATUS_INVALID_PARAMETER);
  memory->FindRestoredTitleReservations();
  system_is_out_of_reach();
  Answer commit = Allocate(0x3E7F6000, 0x1000, X_MEM_COMMIT | X_MEM_TOP_DOWN);
  EXPORT_CHECK(commit.status == X_STATUS_SUCCESS);
  EXPORT_CHECK(commit.base == 0x3E7F6000 && commit.size == 0x1000);
  uint32_t state = 0;
  EXPORT_CHECK(RegionOf(0x3E7F6000, nullptr, &state) == 0x3E7F0000);
  EXPORT_CHECK(state == kReserveCommit);
  EXPORT_CHECK(Allocate(0x3E7FF000, 0x2000, X_MEM_COMMIT).status ==
               X_STATUS_INVALID_PARAMETER);
  EXPORT_CHECK(Allocate(0x3E800000, 0x1000, X_MEM_COMMIT).status ==
               X_STATUS_INVALID_PARAMETER);
  EXPORT_CHECK(Allocate(0x3E800000, 0x1000, X_MEM_RESERVE).status ==
               X_STATUS_INVALID_PARAMETER);
  EXPORT_CHECK(Free(0x3E7F6000, 0x1000, X_MEM_DECOMMIT).status ==
               X_STATUS_SUCCESS);
  EXPORT_CHECK(Free(0x3E7F0000, 0, X_MEM_RELEASE).size == 0x10000);
  EXPORT_CHECK(!RegionOf(0x3E7F0000));

  // One across the end of the space.
  EXPORT_CHECK(heap->AllocFixed(0x2FFE0000, 0x20000, 0x1000,
                                kMemoryAllocationReserve, kReadWrite));
  EXPORT_CHECK(Allocate(0x2FFE0000, 0x20000, X_MEM_COMMIT).status ==
               X_STATUS_SUCCESS);
  EXPORT_CHECK(Free(0x2FFE0000, 0, X_MEM_RELEASE).size == 0x20000);

  // A restored state with none leaves the whole range to the kernel.
  memory->FindRestoredTitleReservations();
  system_is_out_of_reach();
  EXPORT_CHECK(!memory->IsRestoredTitleAddress(0x3E7F0000));
  memory->SystemHeapFree(system);

  // The kernel page table stays out of reach.
  EXPORT_CHECK(Free(0x3FC00000, 0, X_MEM_RELEASE).status ==
               X_STATUS_INVALID_PARAMETER);
  EXPORT_CHECK(Allocate(0x3FC00000, 0x1000, X_MEM_COMMIT).status ==
               X_STATUS_INVALID_PARAMETER);
}

// MEM_NOZERO finds what the pages held before they were released.
static void TestReleasedPagesKeepTheirData() {
  constexpr uint32_t kPage = 0x10000;
  constexpr uint32_t kCommit = X_MEM_RESERVE | X_MEM_COMMIT | X_MEM_LARGE_PAGES;
  const Answer region = Allocate(0, 4 * kPage, kCommit);
  EXPORT_CHECK(region.status == X_STATUS_SUCCESS);
  uint8_t* bytes = kernel_memory()->TranslateVirtual(region.base);
  std::memset(bytes, 0xAB, 4 * kPage);

  const uint32_t hole = region.base + kPage;
  EXPORT_CHECK(Free(hole, kPage, X_MEM_RELEASE).status == X_STATUS_SUCCESS);
  EXPORT_CHECK(Allocate(hole, kPage, kCommit | X_MEM_NOZERO).status ==
               X_STATUS_SUCCESS);
  EXPORT_CHECK(bytes[kPage] == 0xAB && bytes[2 * kPage - 1] == 0xAB);
  EXPORT_CHECK(Free(hole, 0, X_MEM_RELEASE).size == kPage);
  EXPORT_CHECK(Allocate(hole, kPage, kCommit).status == X_STATUS_SUCCESS);
  EXPORT_CHECK(!bytes[kPage] && !bytes[2 * kPage - 1]);
  // The neighbors never noticed.
  EXPORT_CHECK(bytes[kPage - 1] == 0xAB && bytes[2 * kPage] == 0xAB);

  EXPORT_CHECK(Free(hole, 0, X_MEM_RELEASE).size == kPage);
  EXPORT_CHECK(Free(region.base, 0, X_MEM_RELEASE).size == kPage);
  EXPORT_CHECK(Free(hole + kPage, 0, X_MEM_RELEASE).size == 2 * kPage);
}

// A title restores a protection by passing back the one it was given.
static void TestOldProtectionCanBeRestored() {
  const Answer region = Allocate(0, 0x1000, X_MEM_RESERVE | X_MEM_COMMIT);
  const auto protect = [&region](uint32_t flags) {
    xe::be<uint32_t> base = region.base, size = 0x1000, old = 0;
    EXPORT_CHECK(xboxkrnl::NtProtectVirtualMemory_entry(
                     reinterpret_cast<uint32_t*>(&base),
                     reinterpret_cast<uint32_t*>(&size), flags,
                     reinterpret_cast<uint32_t*>(&old),
                     0) == X_STATUS_SUCCESS);
    return uint32_t(old);
  };
  const uint32_t old = protect(X_PAGE_READONLY);
  EXPORT_CHECK(old == X_PAGE_READWRITE);
  protect(old);
  uint32_t current = 0;
  EXPORT_CHECK(kernel_memory()
                   ->LookupHeap(region.base)
                   ->QueryProtect(region.base, &current));
  EXPORT_CHECK(current == kReadWrite);
  EXPORT_CHECK(Free(region.base, 0, X_MEM_RELEASE).status == X_STATUS_SUCCESS);
}

int main() {
  auto memory = std::make_unique<Memory>();
  EXPORT_CHECK(memory->Initialize());
  KernelState state(memory.get());
  kernel::test_kernel_state = &state;

  TestAddressesOutsideThePageTable();
  TestReleaseOfAFreePage();
  TestReleaseOfPartOfAReservation();
  TestFreeStatuses();
  TestAllocateStatuses();
  TestRestoredReservationsPastTheSpace();
  TestReleasedPagesKeepTheirData();
  TestOldProtectionCanBeRestored();

  std::printf("v060_virtual_memory_test: PASS\n");
  return 0;
}
