// SPDX-License-Identifier: BSD-3-Clause
// Runs PM4 streams through the production packet code: the same
// gpu/pm4_command_processor_implement.h the backends include, with a class of
// this test as COMMAND_PROCESSOR. The packets are in a fake guest memory and
// what they do outside the command stream is recorded in order.
// - PM4_XE_SWAP and the frame rate limit (A7 / DC-DOA4): when the wait is taken
//   and which ring buffer position the guest sees meanwhile.
// - PM4_WAIT_REG_MEM and the pause (A8): what the log says of a pause that the
//   packet holds up.
// - The runs of NOPs skipped at once, for the GpuFrame report.
//
// Links xenia/base/ring_buffer.cc and xenia/gpu/register_file.cc.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "xenia/base/logging.h"
#include "xenia/base/ring_buffer.h"
#include "xenia/base/threading.h"
#include "xenia/gpu/command_processor_telemetry.h"
#include "xenia/gpu/packet_disassembler.h"
#include "xenia/gpu/pm4_ib_cache.h"
#include "xenia/gpu/pm4_nop_skipper.h"
#include "xenia/gpu/presentation_throttle.h"
#include "xenia/gpu/register_file.h"
#include "xenia/gpu/registers.h"
#include "xenia/gpu/xenos.h"
#include "xenia/gpu/xenos_zpd_report.h"

namespace cvars {
bool disassemble_pm4 = false;
bool gpu_skip_type2_nop_runs = true;
bool guest_display_refresh_cap = true;
bool memexport_await_fences = false;
int32_t occlusion_query_fake_lower_threshold = -1;
int32_t occlusion_query_fake_upper_threshold = -1;
bool occlusion_query_log = false;
int32_t occlusion_query_querybatch_range = 0;
double occlusion_query_saturation = 1.0;
bool occlusion_query_viz = false;
bool pm4_indirect_buffer_cache = false;
bool wait_reg_mem_backoff = true;
int32_t wait_reg_mem_backoff_max_us = 200;
}  // namespace cvars

namespace xe {

namespace logging {
bool ShouldLog(LogLevel, uint32_t) { return false; }
void IncrementFrameNumber() {}
namespace internal {
std::pair<char*, size_t> GetThreadBuffer() {
  static char buffer[1024];
  return {buffer, sizeof(buffer)};
}
void AppendLogLine(LogLevel, const char, size_t) {}
}  // namespace internal
}  // namespace logging

namespace threading {
void MaybeYield() {}
void Sleep(std::chrono::microseconds) {}
void NanoSleep(int64_t) {}
}  // namespace threading

namespace gpu {

// For disassemble_pm4 only.
namespace xenos {
const char* GetPrimitiveTypeEnglishDescription(PrimitiveType) { return ""; }
const char* GetEndianEnglishDescription(Endian) { return ""; }
}  // namespace xenos
bool PacketDisassembler::DisasmPacket(const uint8_t*, PacketInfo*) {
  return false;
}

#define SCOPE_profile_cpu_f(name)

struct Profiler {
  static void Flip() {}
};
class Shader;
// As in command_processor.h, which would bring the rest of the emulator in.
enum class ZPDMode { kFake, kFast, kFastAlt, kStrict };

#define TEST_CP_NOTHING(name) \
  template <typename... Args> \
  void name(Args&&...) {}

struct TestTraceWriter {
  bool is_open() const { return false; }
  TEST_CP_NOTHING(WritePrimaryBufferStart)
  TEST_CP_NOTHING(WritePrimaryBufferEnd)
  TEST_CP_NOTHING(WriteIndirectBufferStart)
  TEST_CP_NOTHING(WriteIndirectBufferEnd)
  TEST_CP_NOTHING(WritePacketStart)
  TEST_CP_NOTHING(WritePacketEnd)
  TEST_CP_NOTHING(WriteMemoryRead)
  TEST_CP_NOTHING(WriteMemoryWrite)
};

struct TestMemory {
  std::vector<uint8_t> bytes = std::vector<uint8_t>(1 << 20);
  uint8_t* TranslatePhysical(uint32_t address) {
    if (address >= bytes.size()) {
      std::abort();
    }
    return bytes.data() + address;
  }
  template <typename T>
  T TranslatePhysical(uint32_t address) {
    return reinterpret_cast<T>(TranslatePhysical(address));
  }
  uint8_t* TranslateVirtual(uint32_t) { std::abort(); }
  TEST_CP_NOTHING(EnablePhysicalMemoryAccessCallbacks)
};

struct TestGraphicsSystem {
  void RequestVblankPull() {}
  uint32_t ReadPerfCounter(uint32_t) { return 0; }
};

struct Event {
  enum Kind {
    kReadPointer,   // The guest was shown this ring buffer position.
    kFpsLimit,      // ApplyGuestFpsLimitBeforeSwap.
    kVblankProbe,   // VblankProbeSwap.
    kPresent,       // IssueSwap of this front buffer.
    kThrottle,      // ThrottlePresentation, the guest seeing this position.
    kMemory,        // PM4_MEM_WRITE of this value.
    kDrained,       // The end of the primary buffer.
  };
  Kind kind;
  uint32_t value = 0;
  bool operator==(const Event&) const = default;
};

class TestCommandProcessor {
 public:
  static constexpr uint32_t kRing = 0x1000;
  static constexpr uint32_t kRingDwords = 0x100;
  static constexpr uint32_t kReadPointerWriteBack = 0x800;
  static constexpr uint32_t kMemWriteTarget = 0x900;

  TestCommandProcessor() {
    primary_buffer_ptr_ = kRing;
    primary_buffer_size_ = kRingDwords * sizeof(uint32_t);
    read_ptr_writeback_ptr_ = kReadPointerWriteBack;
  }

  uint32_t GuestReadPointer() {
    return xe::load_and_swap<uint32_t>(
        memory_->TranslatePhysical(kReadPointerWriteBack));
  }

  // Like WorkerThreadMain with a write pointer ahead of the read one.
  void Drain(uint32_t write_index) {
    write_ptr_index_ = write_index;
    read_ptr_index_ = ExecutePrimaryBuffer(read_ptr_index_, write_index);
    PerformCompletedHeldSignals();
    if (read_ptr_writeback_ptr_) {
      xe::store_and_swap<uint32_t>(
          memory_->TranslatePhysical(read_ptr_writeback_ptr_), read_ptr_index_);
      NotifyGuestGpuProgress();
    }
    swap_throttle_.AfterDrain([this] { ThrottlePresentation(); });
  }

  std::vector<Event> events;
  std::function<bool()> yield_for_mark_pause;
  std::function<void()> on_prepare_for_wait;

#include "xenia/gpu/pm4_command_processor_declare.h"

 public:
  struct IndexBufferInfo {
    xenos::IndexFormat format = xenos::IndexFormat::kInt16;
    xenos::Endian endianness = xenos::Endian::kNone;
    uint32_t count = 0;
    uint32_t guest_base = 0;
    size_t length = 0;
  };
  struct RecentPacket {
    uint32_t address;
    uint32_t header;
    uint32_t depth;
  };

  uint32_t GuestReadPtrOffset(int32_t offset = 0) {
    return uint32_t(reader_.read_ptr() -
                    reinterpret_cast<uintptr_t>(memory_->bytes.data()) +
                    offset);
  }

  // Recorded.
  void ApplyGuestFpsLimitBeforeSwap() { events.push_back({Event::kFpsLimit}); }
  void VblankProbeSwap() { events.push_back({Event::kVblankProbe}); }
  void IssueSwap(uint32_t frontbuffer_ptr, uint32_t, uint32_t) {
    events.push_back({Event::kPresent, frontbuffer_ptr});
  }
  void ThrottlePresentation() {
    events.push_back({Event::kThrottle, GuestReadPointer()});
  }
  void OnPrimaryBufferEnd() { events.push_back({Event::kDrained}); }
  // Called right after everything a guest thread may be waiting to see.
  void NotifyGuestGpuProgress() {
    const uint32_t read_pointer = GuestReadPointer();
    if (read_pointer != last_read_pointer_) {
      last_read_pointer_ = read_pointer;
      events.push_back({Event::kReadPointer, read_pointer});
    }
    const uint32_t memory =
        xe::load<uint32_t>(memory_->TranslatePhysical(kMemWriteTarget));
    if (memory != last_memory_) {
      last_memory_ = memory;
      events.push_back({Event::kMemory, memory});
    }
  }
  bool ShouldYieldForMarkPause() {
    return yield_for_mark_pause && yield_for_mark_pause();
  }
  void PrepareForWait() {
    if (on_prepare_for_wait) {
      on_prepare_for_wait();
    }
  }

  // Not what is tested here.
  bool debug_markers_enabled() const { return false; }
  bool has_held_guest_signals() const { return !held_guest_signals_.empty(); }
  bool MemexportReadbacksPending() const { return false; }
  bool AwaitMemexportReadbacks(const char*) { return false; }
  bool VblankPullDue(uint32_t, bool) const { return false; }
  bool PrepareVIZDraw(uint32_t) { return true; }
  bool PrepareTilingBandDraw() { return true; }
  ZPDMode GetZPDMode() const { return ZPDMode::kFake; }
  uint32_t ReadVIZQueryStatus(uint32_t) const { return 0; }
  uint64_t FrameStatsBegin() { return 0; }
  uint64_t FrameStatsNow() { return 0; }
  uint64_t FrameWaitBegin() { return 0; }
  uint64_t VblankProbeNowNs() { return 1; }
  uint64_t frame_stats_reset_epoch() const { return 0; }
  std::string WrmWriterTake() { return {}; }
  bool IssueDraw(xenos::PrimitiveType, uint32_t, IndexBufferInfo*, bool) {
    return true;
  }
  template <typename... Args>
  Shader* LoadShader(Args&&...) {
    return nullptr;
  }
  TEST_CP_NOTHING(InsertDebugMarker)
  TEST_CP_NOTHING(PushDebugMarker)
  TEST_CP_NOTHING(PopDebugMarker)
  TEST_CP_NOTHING(WriteRegister)
  TEST_CP_NOTHING(WriteRegistersHostEndian)
  TEST_CP_NOTHING(WriteRegisterRangeFromRing)
  TEST_CP_NOTHING(WriteOneRegisterFromRing)
  TEST_CP_NOTHING(WriteALURangeFromRing)
  TEST_CP_NOTHING(WriteFetchRangeFromRing)
  TEST_CP_NOTHING(WriteBoolRangeFromRing)
  TEST_CP_NOTHING(WriteLoopRangeFromRing)
  TEST_CP_NOTHING(WriteREGISTERSRangeFromRing)
  TEST_CP_NOTHING(WriteALURangeFromMem)
  TEST_CP_NOTHING(WriteFetchRangeFromMem)
  TEST_CP_NOTHING(WriteBoolRangeFromMem)
  TEST_CP_NOTHING(WriteLoopRangeFromMem)
  TEST_CP_NOTHING(WriteREGISTERSRangeFromMem)
  TEST_CP_NOTHING(WriteGuestFence)
  TEST_CP_NOTHING(DispatchGuestInterrupt)
  TEST_CP_NOTHING(OnBinSelectWritten)
  TEST_CP_NOTHING(OnTilingBandEndFrame)
  TEST_CP_NOTHING(OnPm4IbCacheEndFrame)
  TEST_CP_NOTHING(EnsurePm4IbWatchRegistered)
  TEST_CP_NOTHING(InvalidatePm4IbCache)
  TEST_CP_NOTHING(BinTraceSetBin)
  TEST_CP_NOTHING(BinTraceIndirectBuffer)
  TEST_CP_NOTHING(BinTracePacket)
  TEST_CP_NOTHING(BinTraceDraw)
  TEST_CP_NOTHING(BinTraceOpcode)
  TEST_CP_NOTHING(BinTraceExtents)
  TEST_CP_NOTHING(BinTraceEndFrame)
  TEST_CP_NOTHING(FrameStatsEndDraw)
  TEST_CP_NOTHING(FrameStatsEndSwap)
  TEST_CP_NOTHING(FrameStatsEndWaitRegMem)
  TEST_CP_NOTHING(FrameHintEndFrame)
  TEST_CP_NOTHING(LogUnexecutablePacket)
  TEST_CP_NOTHING(PerformCompletedHeldSignals)
  TEST_CP_NOTHING(SubmitHeldSignals)
  TEST_CP_NOTHING(AwaitHeldSignalsWriting)
  TEST_CP_NOTHING(AwaitHeldSignalsAndMemexport)
  TEST_CP_NOTHING(AwaitMemexportForFence)
  TEST_CP_NOTHING(AwaitMemexportForCoherency)
  TEST_CP_NOTHING(MakeCoherent)
  TEST_CP_NOTHING(ReturnFromWait)
  TEST_CP_NOTHING(ResetStrictZpdIdleTimer)
  TEST_CP_NOTHING(VblankProbeWait)
  TEST_CP_NOTHING(WrmWriterArm)
  TEST_CP_NOTHING(BeginZPDReport)
  TEST_CP_NOTHING(EndZPDReport)
  TEST_CP_NOTHING(WriteZPDReport)
  TEST_CP_NOTHING(PumpQueryResolves)
  TEST_CP_NOTHING(BeginVIZQuery)
  TEST_CP_NOTHING(EndVIZQuery)

  std::unique_ptr<TestMemory> memory_ = std::make_unique<TestMemory>();
  std::unique_ptr<RegisterFile> register_file_ =
      std::make_unique<RegisterFile>();
  TestGraphicsSystem test_graphics_system_;
  TestGraphicsSystem* graphics_system_ = &test_graphics_system_;
  TestTraceWriter trace_writer_;
  RingBuffer reader_{nullptr, 0};
  std::vector<uint32_t> me_bin_;
  std::deque<uint32_t> held_guest_signals_;
  uint32_t primary_buffer_ptr_ = 0;
  uint32_t primary_buffer_size_ = 0;
  uint32_t read_ptr_index_ = 0;
  uint32_t read_ptr_update_freq_ = 0;
  uint32_t read_ptr_writeback_ptr_ = 0;
  std::atomic<uint32_t> write_ptr_index_{0};
  std::atomic<bool> worker_running_{true};
  uint32_t counter_ = 0;
  uint64_t guest_sync_count_ = 0;
  uint32_t wrm_log_left_ = 0;
  uint64_t bin_select_ = 0xFFFFFFFFull;
  uint64_t bin_mask_ = 0xFFFFFFFFull;
  struct {
    uint32_t frames_left = 0;
    uint32_t fake_extents_mode = 0;
  } bin_trace_;
  static constexpr uint32_t kTilingBandMaxCallDepth = 16;
  std::array<uint32_t, kTilingBandMaxCallDepth> ib_call_sites_{};
  uint32_t ib_call_depth_ = 0;
  static constexpr uint32_t kRecentPacketCount = 64;
  std::array<RecentPacket, kRecentPacketCount> recent_packets_{};
  uint32_t recent_packets_read_ = 0;
  int32_t tiling_band_ = -1;
  bool tiling_band_select_dirty_ = false;
  pm4_ib::Pm4IndirectBufferCache pm4_ib_cache_;
  bool pm4_ib_cache_was_enabled_ = false;
  struct {
    Pm4NopSkipStats nop_skips;
  } frame_time_stats_;
  AtomicBlockingPacketTelemetry blocking_packet_telemetry_;
  DeferredSwapThrottle swap_throttle_;
  Shader* active_vertex_shader_ = nullptr;
  Shader* active_pixel_shader_ = nullptr;
  uint32_t active_vertex_shader_ucode_address_ = 0;
  struct {
    bool logical_active = false;
  } zpd_active_segment_;
  bool zpd_force_fake_fallback_ = false;
  uint32_t fake_zpd_sample_count_ = 0;
  uint32_t querybatch_zpd_sample_count_ = UINT32_MAX;
  std::unordered_map<uint32_t, uint32_t> fast_zpd_report_cached_values_;

 private:
  uint32_t last_read_pointer_ = 0;
  uint32_t last_memory_ = 0;
};

#define COMMAND_PROCESSOR TestCommandProcessor
#include "xenia/gpu/pm4_command_processor_implement.h"

}  // namespace gpu
}  // namespace xe

namespace {

using xe::gpu::Event;
using xe::gpu::TestCommandProcessor;

int g_failures = 0;

const char* Name(Event::Kind kind) {
  switch (kind) {
    case Event::kReadPointer:
      return "read pointer";
    case Event::kFpsLimit:
      return "fps limit";
    case Event::kVblankProbe:
      return "vblank probe";
    case Event::kPresent:
      return "present";
    case Event::kThrottle:
      return "throttle";
    case Event::kMemory:
      return "memory";
    case Event::kDrained:
      return "drained";
  }
  return "?";
}

#define CHECK(condition)                                              \
  do {                                                                \
    if (!(condition)) {                                               \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition);     \
      ++g_failures;                                                   \
    }                                                                 \
  } while (0)

void CheckEvents(const char* what, const std::vector<Event>& actual,
                 const std::vector<Event>& expected) {
  if (actual == expected) {
    return;
  }
  ++g_failures;
  std::printf("%s:\n", what);
  for (size_t i = 0; i < std::max(actual.size(), expected.size()); ++i) {
    char texts[2][48] = {"-", "-"};
    if (i < actual.size()) {
      std::snprintf(texts[0], sizeof(texts[0]), "%s 0x%X", Name(actual[i].kind),
                    actual[i].value);
    }
    if (i < expected.size()) {
      std::snprintf(texts[1], sizeof(texts[1]), "%s 0x%X",
                    Name(expected[i].kind), expected[i].value);
    }
    std::printf("  %-24s expected %-24s%s\n", texts[0], texts[1],
                std::strcmp(texts[0], texts[1]) ? " <--" : "");
  }
}

// A command buffer in the guest memory.
class Commands {
 public:
  Commands(TestCommandProcessor& cp, uint32_t address)
      : cp_(cp), address_(address) {}

  uint32_t size() const { return size_; }
  uint32_t address() const { return address_; }

  Commands& Dword(uint32_t value) {
    xe::store_and_swap<uint32_t>(
        cp_.memory_->TranslatePhysical(address_ + size_ * 4), value);
    ++size_;
    return *this;
  }
  Commands& Type3(uint32_t opcode, std::initializer_list<uint32_t> data) {
    Dword(0xC0000000u | (uint32_t(data.size() - 1) << 16) | (opcode << 8));
    for (uint32_t value : data) {
      Dword(value);
    }
    return *this;
  }
  // Like VdSwap (xboxkrnl_video.cc).
  Commands& Swap(uint32_t frontbuffer) {
    return Type3(xe::gpu::xenos::PM4_XE_SWAP,
                 {xe::gpu::xenos::kSwapSignature, frontbuffer, 1280, 720});
  }
  Commands& Call(const Commands& buffer) {
    return Type3(xe::gpu::xenos::PM4_INDIRECT_BUFFER,
                 {buffer.address(), buffer.size()});
  }
  Commands& Write(uint32_t value) {
    return Type3(xe::gpu::xenos::PM4_MEM_WRITE,
                 {TestCommandProcessor::kMemWriteTarget, value});
  }
  // A packet of that many dwords that does nothing.
  Commands& Skip(uint32_t dwords) {
    Dword(0xC0000000u | ((dwords - 2) << 16) | (xe::gpu::xenos::PM4_NOP << 8));
    for (uint32_t i = 1; i < dwords; ++i) {
      Dword(0);
    }
    return *this;
  }

 private:
  TestCommandProcessor& cp_;
  uint32_t address_;
  uint32_t size_ = 0;
};

// The usual frame: the packets behind the swap are done and the final read
// pointer is published before the wait.
void TestOneSwap() {
  TestCommandProcessor cp;
  Commands frame(cp, 0x4000), ring(cp, cp.kRing);
  frame.Swap(0xA000).Write(0x11);
  ring.Call(frame).Write(0x22);
  cp.Drain(ring.size());
  CheckEvents("one swap", cp.events,
              {{Event::kFpsLimit},
               {Event::kVblankProbe},
               {Event::kPresent, 0xA000},
               {Event::kMemory, 0x11},
               {Event::kMemory, 0x22},
               {Event::kDrained},
               {Event::kReadPointer, 6},
               {Event::kThrottle, 6}});
  // Nothing is owed any more.
  cp.events.clear();
  ring.Write(0x33);
  cp.Drain(ring.size());
  CheckEvents("a burst without a swap", cp.events,
              {{Event::kMemory, 0x33},
               {Event::kDrained},
               {Event::kReadPointer, 9}});
}

// Two frames queued: the second waits for the first one's interval before
// anything of it is presented or timed. Meanwhile the guest sees the ring done
// up to the call the swap is in, never the offset in the indirect buffer (0x88
// here, in a burst of 9 dwords).
void TestTwoFrames() {
  TestCommandProcessor cp;
  Commands first(cp, 0x4000), second(cp, 0x5000), ring(cp, cp.kRing);
  first.Write(0x11).Swap(0xA000);
  second.Skip(0x80).Write(0x22).Swap(0xB000).Write(0x33);
  ring.Call(first).Call(second).Write(0x44);
  cp.Drain(ring.size());
  CheckEvents("two frames", cp.events,
              {{Event::kMemory, 0x11},
               {Event::kFpsLimit},
               {Event::kVblankProbe},
               {Event::kPresent, 0xA000},
               {Event::kMemory, 0x22},
               {Event::kReadPointer, 3},
               {Event::kThrottle, 3},
               {Event::kFpsLimit},
               {Event::kVblankProbe},
               {Event::kPresent, 0xB000},
               {Event::kMemory, 0x33},
               {Event::kMemory, 0x44},
               {Event::kDrained},
               {Event::kReadPointer, 9},
               {Event::kThrottle, 9}});
}

// The same with both in one nested indirect buffer, and with both in the ring.
void TestTwoSwapsAtOtherDepths() {
  {
    TestCommandProcessor cp;
    Commands frames(cp, 0x4000), outer(cp, 0x5000), ring(cp, cp.kRing);
    frames.Skip(0x60).Swap(0xA000).Swap(0xB000);
    outer.Skip(0x70).Call(frames);
    ring.Skip(4).Call(outer);
    cp.Drain(ring.size());
    CheckEvents("two swaps in a nested indirect buffer", cp.events,
                {{Event::kFpsLimit},
                 {Event::kVblankProbe},
                 {Event::kPresent, 0xA000},
                 {Event::kReadPointer, 4},
                 {Event::kThrottle, 4},
                 {Event::kFpsLimit},
                 {Event::kVblankProbe},
                 {Event::kPresent, 0xB000},
                 {Event::kDrained},
                 {Event::kReadPointer, 7},
                 {Event::kThrottle, 7}});
  }
  {
    // Near the end of the ring, so the second one wraps around.
    TestCommandProcessor cp;
    cp.read_ptr_index_ = cp.kRingDwords - 8;
    Commands end(cp, cp.kRing + cp.read_ptr_index_ * 4), start(cp, cp.kRing);
    end.Swap(0xA000);
    // The packet's header and two dwords of it are the last of the ring.
    end.Dword(0xC0030000u | (xe::gpu::xenos::PM4_XE_SWAP << 8))
        .Dword(xe::gpu::xenos::kSwapSignature)
        .Dword(0xB000);
    start.Dword(1280).Dword(720).Write(0x11);
    cp.Drain(start.size());
    CheckEvents("two swaps in the ring", cp.events,
                {{Event::kFpsLimit},
                 {Event::kVblankProbe},
                 {Event::kPresent, 0xA000},
                 {Event::kReadPointer, cp.kRingDwords - 3},
                 {Event::kThrottle, cp.kRingDwords - 3},
                 {Event::kFpsLimit},
                 {Event::kVblankProbe},
                 {Event::kPresent, 0xB000},
                 {Event::kMemory, 0x11},
                 {Event::kDrained},
                 {Event::kReadPointer, 5},
                 {Event::kThrottle, 5}});
  }
}

// With the read pointer also published every few dwords, a swap never moves it
// back.
void TestReadPointerOnlyAdvances() {
  TestCommandProcessor cp;
  cp.read_ptr_update_freq_ = 4;
  Commands frame(cp, 0x4000), ring(cp, cp.kRing);
  frame.Skip(0x50).Swap(0xA000);
  for (uint32_t i = 0; i < 8; ++i) {
    ring.Skip(2).Call(frame).Skip(3);
  }
  cp.Drain(ring.size());
  uint32_t last = 0, throttles = 0;
  for (const Event& event : cp.events) {
    if (event.kind == Event::kReadPointer) {
      CHECK(event.value > last && event.value <= ring.size());
      last = event.value;
    }
    throttles += event.kind == Event::kThrottle;
  }
  CHECK(last == ring.size());
  CHECK(throttles == 8);
}

// Without a write-back nothing is written for the guest.
void TestNoWriteBack() {
  TestCommandProcessor cp;
  cp.read_ptr_writeback_ptr_ = 0;
  Commands frame(cp, 0x4000), ring(cp, cp.kRing);
  frame.Swap(0xA000);
  ring.Call(frame).Call(frame);
  cp.Drain(ring.size());
  CheckEvents("no write-back", cp.events,
              {{Event::kFpsLimit},
               {Event::kVblankProbe},
               {Event::kPresent, 0xA000},
               {Event::kThrottle, 0},
               {Event::kFpsLimit},
               {Event::kVblankProbe},
               {Event::kPresent, 0xA000},
               {Event::kDrained},
               {Event::kThrottle, 0}});
}

// A drain cut short to save the state goes on later where it stopped. The wait
// goes with the part that had the swap (the real ThrottlePresentation returns
// at once then), so the next frame doesn't take it again.
void TestDrainCutShort() {
  TestCommandProcessor cp;
  Commands frame(cp, 0x4000), ring(cp, cp.kRing);
  frame.Swap(0xA000);
  ring.Call(frame).Call(frame);
  cp.yield_for_mark_pause = [] { return true; };
  cp.Drain(ring.size());
  CHECK(cp.read_ptr_index_ == 3);
  CheckEvents("cut short", cp.events,
              {{Event::kFpsLimit},
               {Event::kVblankProbe},
               {Event::kPresent, 0xA000},
               {Event::kDrained},
               {Event::kReadPointer, 3},
               {Event::kThrottle, 3}});
  cp.events.clear();
  cp.yield_for_mark_pause = nullptr;
  cp.Drain(ring.size());
  CheckEvents("the rest", cp.events,
              {{Event::kFpsLimit},
               {Event::kVblankProbe},
               {Event::kPresent, 0xA000},
               {Event::kDrained},
               {Event::kReadPointer, 6},
               {Event::kThrottle, 6}});
}

// A restored state owes nothing for the frame presented before it.
void TestReset() {
  TestCommandProcessor cp;
  Commands frame(cp, 0x4000), ring(cp, cp.kRing);
  frame.Swap(0xA000);
  ring.Call(frame);
  cp.read_ptr_index_ = cp.ExecutePrimaryBuffer(0, ring.size());
  cp.swap_throttle_.Reset();
  cp.events.clear();
  ring.Call(frame);
  cp.Drain(ring.size());
  CheckEvents("after a reset", cp.events,
              {{Event::kFpsLimit},
               {Event::kVblankProbe},
               {Event::kPresent, 0xA000},
               {Event::kDrained},
               {Event::kReadPointer, 6},
               {Event::kThrottle, 6}});
}

// Trace playback hands packets over without a ring buffer.
void TestTracePlayback() {
  TestCommandProcessor cp;
  Commands frames(cp, 0x4000);
  frames.Skip(0x40).Swap(0xA000).Swap(0xB000);
  cp.ExecutePacket(frames.address(), frames.size());
  CheckEvents("trace playback", cp.events,
              {{Event::kFpsLimit},
               {Event::kVblankProbe},
               {Event::kPresent, 0xA000},
               {Event::kThrottle, 0},
               {Event::kFpsLimit},
               {Event::kVblankProbe},
               {Event::kPresent, 0xB000}});
}

// The padding between packets, in runs of type 2 packets and zeros.
void TestSkippedNops() {
  TestCommandProcessor cp;
  Commands frame(cp, 0x4000), ring(cp, cp.kRing);
  // Three, a single one, which there is nothing to skip after, and two.
  frame.Dword(0x80000000).Dword(0).Dword(0x80000000).Write(0x11);
  frame.Dword(0x80000000).Write(0x22).Dword(0).Dword(0);
  ring.Call(frame);
  cp.Drain(ring.size());
  CheckEvents("around the NOPs", cp.events,
              {{Event::kMemory, 0x11},
               {Event::kMemory, 0x22},
               {Event::kDrained},
               {Event::kReadPointer, 3}});
  CHECK(cp.frame_time_stats_.nop_skips.skipped_runs == 2);
  CHECK(cp.frame_time_stats_.nop_skips.skipped_words == 5);
}

// Pause waits for a function that the command processor's thread runs between
// packets. Here the packet does not end until the guest writes what it waits
// for.
void TestPauseHeldUpByWaitRegMem() {
  constexpr uint32_t kFlag = 0x2000;
  const std::string packet =
      "blocking_opcode=0x3C wrm_addr=0x00002000 wrm_ref=0x00000001 "
      "wrm_mask=0x000000FF wrm_last_val=0x00000000";
  TestCommandProcessor cp;
  Commands frame(cp, 0x4000), ring(cp, cp.kRing);
  // Memory, equal, asked again every guest millisecond.
  frame.Type3(xe::gpu::xenos::PM4_WAIT_REG_MEM, {0x13, kFlag, 1, 0xFF, 0x100});
  ring.Call(frame);
  // What the Vulkan backend does there: it may have to wait for the GPU.
  std::atomic<bool> gpu_hung{false};
  cp.on_prepare_for_wait = [&] {
    if (gpu_hung) {
      xe::gpu::HostWaitScope wait(cp.blocking_packet_telemetry_.host_wait,
                                  xe::gpu::HostWait::kGpu, 7);
      while (gpu_hung) {
        std::this_thread::yield();
      }
    }
  };

  xe::threading::Fence paused;
  std::thread worker([&] {
    cp.Drain(ring.size());
    paused.Signal();
  });
  auto check_report = [&](const std::string& expected) {
    std::string report;
    for (uint32_t i = 0; i < 500 && report != expected; ++i) {
      if (paused.WaitFor(std::chrono::milliseconds(10))) {
        report = "the pause";
        break;
      }
      report = xe::gpu::DescribeBlockedWorker(
          cp.blocking_packet_telemetry_.Snapshot(), {});
    }
    if (report != expected) {
      std::printf("held up by:\n  %s\nexpected\n  %s\n", report.c_str(),
                  expected.c_str());
      ++g_failures;
    }
  };
  check_report("blocked_on=packet " + packet);
  gpu_hung = true;
  check_report("blocked_on=gpu submission=7 " + packet);
  gpu_hung = false;
  check_report("blocked_on=packet " + packet);

  std::atomic_ref<uint32_t>(*reinterpret_cast<uint32_t*>(
                                cp.memory_->TranslatePhysical(kFlag)))
      .store(1);
  CHECK(paused.WaitFor(std::chrono::milliseconds(10000)));
  worker.join();
  CHECK(xe::gpu::DescribeBlockedWorker(
            cp.blocking_packet_telemetry_.Snapshot(), {}) == "blocked_on=none");
}

}  // namespace

int main() {
  TestOneSwap();
  TestTwoFrames();
  TestTwoSwapsAtOtherDepths();
  TestReadPointerOnlyAdvances();
  TestNoWriteBack();
  TestDrainCutShort();
  TestReset();
  TestTracePlayback();
  TestSkippedNops();
  TestPauseHeldUpByWaitRegMem();
  if (g_failures) {
    std::printf("v060_pm4_drain_test: %d failed\n", g_failures);
    return 1;
  }
  std::printf("v060_pm4_drain_test: PASS\n");
  return 0;
}
