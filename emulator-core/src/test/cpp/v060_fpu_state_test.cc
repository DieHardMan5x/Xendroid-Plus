// v0.6.0 (#169): KeSaveFloatingPointState and KeRestoreFloatingPointState, which
// a title's DPC calls around its own use of the FPU of the thread it
// interrupted. The exports are the production ones, called as the JIT calls
// them, on guest threads kept in the test's memory.

#include "v060_kernel_export_host.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <memory>
#include <vector>

namespace xe::kernel {
struct X_TIME_STAMP_BUNDLE {
  uint64_t interrupt_time;
};
class KernelState {
 public:
  Memory* memory() const { return nullptr; }
  uint32_t GetKeTimestampBundle() { return 0; }
};
}  // namespace xe::kernel

#include "xenia/cpu/backend/assembler.h"
#include "xenia/cpu/breakpoint.h"
#include "xenia/cpu/stack_walker.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_misc.cc"

namespace xe {

size_t memory::allocation_granularity() { return 0x1000; }

namespace cpu {

namespace backend {
Backend::Backend() = default;
Backend::~Backend() = default;
bool Backend::Initialize(Processor*) { return true; }
void* Backend::AllocThreadData() { return nullptr; }
void Backend::FreeThreadData(void*) {}
uint32_t Backend::ReservedLoad32(ppc::PPCContext*, uint32_t) { return 0; }
uint64_t Backend::ReservedLoad64(ppc::PPCContext*, uint32_t) { return 0; }
bool Backend::ReservedStore32(ppc::PPCContext*, uint32_t, uint32_t) {
  return false;
}
bool Backend::ReservedStore64(ppc::PPCContext*, uint32_t, uint64_t) {
  return false;
}
}  // namespace backend

Breakpoint::~Breakpoint() = default;
EntryTable::EntryTable() = default;
EntryTable::~EntryTable() = default;
ppc::PPCFrontend::~PPCFrontend() = default;
Processor::Processor(Memory* memory, ExportResolver* export_resolver)
    : memory_(memory), export_resolver_(export_resolver) {}
Processor::~Processor() = default;
bool Processor::Setup(std::unique_ptr<backend::Backend> backend) {
  backend_ = std::move(backend);
  return true;
}

}  // namespace cpu

namespace kernel {
KernelState* kernel_state() { return nullptr; }
}  // namespace kernel

}  // namespace xe

using namespace xe;
using namespace xe::kernel;

// Keeps the mode the title's code would run in, as the real ones do in the
// host's register.
class TestBackend final : public cpu::backend::Backend {
 public:
  uint32_t rounding_mode = 0;
  void SetGuestRoundingMode(void* ctx, unsigned int mode) override {
    rounding_mode = mode & 7;
    auto& fpscr = static_cast<cpu::ppc::PPCContext*>(ctx)->fpscr;
    fpscr.bits.rn = mode;
    fpscr.bits.ni = mode >> 2;
  }

  void CommitExecutableRange(uint32_t, uint32_t) override {}
  std::unique_ptr<cpu::backend::Assembler> CreateAssembler() override {
    return nullptr;
  }
  std::unique_ptr<cpu::GuestFunction> CreateGuestFunction(cpu::Module*,
                                                          uint32_t) override {
    return nullptr;
  }
  uint64_t CalculateNextHostInstruction(cpu::ThreadDebugInfo*,
                                        uint64_t) override {
    return 0;
  }
};

// Guest addresses. Below 64 KB, where a context of the test never is: on Windows
// PPCContext::TranslateVirtual moves what is above its own low half.
constexpr uint32_t kPcr = 0x1000, kThread = 0x2000, kOtherThread = 0x3000;
constexpr uint32_t kUnrelated = 0x4000;

static uint8_t guest_memory[0x5000];
static cpu::ppc::PPCContext context;
static TestBackend* test_backend;

// What the title's code runs with.
struct Fpu {
  uint64_t f[32];
  uint32_t fpscr;
  uint32_t rounding_mode;
  bool operator==(const Fpu&) const = default;
};

// Every register different, with values a conversion would change: a signaling
// NaN, a denormal and a negative zero.
static Fpu MakeFpu(uint64_t seed, uint32_t fpscr) {
  Fpu fpu = {{}, fpscr, fpscr & 7};
  for (uint64_t i = 0; i < 32; ++i) {
    fpu.f[i] = 0x4000000000000000 + seed + i;
  }
  fpu.f[1] = 0x7FF0000000000001 + seed;
  fpu.f[2] = seed + 1;
  fpu.f[31] = 0x8000000000000000;
  return fpu;
}

static void SetFpu(const Fpu& fpu) {
  std::memcpy(context.f, fpu.f, sizeof(fpu.f));
  context.fpscr.value = fpu.fpscr;
  test_backend->rounding_mode = fpu.rounding_mode;
}

static Fpu CurrentFpu() {
  Fpu fpu = {{}, context.fpscr.value, test_backend->rounding_mode};
  std::memcpy(fpu.f, context.f, sizeof(fpu.f));
  return fpu;
}

static void RunOn(uint32_t thread) {
  context.TranslateVirtual<X_KPCR*>(kPcr)->prcb_data.current_thread = thread;
}

static void Save() {
  xboxkrnl::EXPORT_xboxkrnl_KeSaveFloatingPointState->function_data.trampoline(
      &context);
}

static void Restore() {
  xboxkrnl::EXPORT_xboxkrnl_KeRestoreFloatingPointState->function_data
      .trampoline(&context);
}

// Rounds toward zero without denormals, with an exception enabled and another
// one already seen.
constexpr uint32_t kFpscr = 0x82000085;

static void TestSaveDirtyRestore() {
  const Fpu interrupted = MakeFpu(0x1000, kFpscr);
  RunOn(kThread);
  SetFpu(interrupted);
  Save();
  // What runs until the restore starts with the default modes.
  EXPORT_CHECK(!context.fpscr.value && !test_backend->rounding_mode);
  SetFpu(MakeFpu(0x2000, 0x40000002));
  Restore();
  EXPORT_CHECK(CurrentFpu() == interrupted);
}

// In the thread's structure, where the console's kernel keeps it, and nowhere
// else.
static void TestWhereItIsSaved() {
  std::memset(guest_memory + kThread, 0xCD, sizeof(guest_memory) - kThread);
  std::vector<uint8_t> expected(guest_memory, std::end(guest_memory));
  const Fpu interrupted = MakeFpu(0x3000, kFpscr);
  xe::store_and_swap<uint64_t>(&expected[kThread + 0x980], kFpscr);
  for (size_t i = 0; i < 32; ++i) {
    xe::store_and_swap<uint64_t>(&expected[kThread + 0x988 + i * 8],
                                 interrupted.f[i]);
  }

  SetFpu(interrupted);
  // Neither export takes an argument: this is what the caller had left in r3.
  context.r[3] = kUnrelated;
  Save();
  EXPORT_CHECK(std::equal(expected.begin(), expected.end(), guest_memory));

  // Loading a save state made here brings back this state, not a later one.
  SetFpu(MakeFpu(0x4000, 0));
  Save();
  std::copy(expected.begin(), expected.end(), guest_memory);
  Restore();
  EXPORT_CHECK(CurrentFpu() == interrupted);
  EXPORT_CHECK(std::equal(expected.begin(), expected.end(), guest_memory));
  EXPORT_CHECK(context.r[3] == kUnrelated);
}

static void TestEachThreadHasItsOwn() {
  const Fpu first = MakeFpu(0x5000, kFpscr), second = MakeFpu(0x6000, 3);
  RunOn(kThread);
  SetFpu(first);
  Save();
  RunOn(kOtherThread);
  SetFpu(second);
  Save();

  RunOn(kThread);
  Restore();
  EXPORT_CHECK(CurrentFpu() == first);
  RunOn(kOtherThread);
  Restore();
  EXPORT_CHECK(CurrentFpu() == second);
}

int main() {
  static cpu::Processor processor(nullptr, nullptr);
  auto backend = std::make_unique<TestBackend>();
  test_backend = backend.get();
  processor.Setup(std::move(backend));
  context.processor = &processor;
  context.virtual_membase = guest_memory;
  context.r[13] = kPcr;

  TestSaveDirtyRestore();
  TestWhereItIsSaved();
  TestEachThreadHasItsOwn();

  std::printf("v060_fpu_state_test: PASS\n");
  return 0;
}
