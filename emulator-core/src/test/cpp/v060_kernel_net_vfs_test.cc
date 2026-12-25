// Pure C++20 unit & source-contract tests for Xendroid+ 0.6.0 Wave 1 Kernel /
// VFS / Netplay quick wins using shared production headers:
// - a31f5419e: DelayedDispatchQueue (kernel/delayed_dispatch_queue.h)
// - e3f15839f: SortGdfxEntriesByOrdinal (vfs/gdfx_ordinal_sort.h)
// - b9ef15107: XNetBlockTracker (kernel/xam/xnet_block_tracker.h)
// - dbf239118: WriteStringVerifyResponse (kernel/xam/xstring_verify_layout.h)
// - af2b62c23: SessionHeartbeatScheduler (kernel/net/session_heartbeat_scheduler.h)

#include "xenia/kernel/delayed_dispatch_queue.h"
#include "xenia/kernel/net/session_heartbeat_scheduler.h"
#include "xenia/kernel/xam/xnet_block_tracker.h"
#include "xenia/kernel/xam/xstring_verify_layout.h"
#include "xenia/vfs/gdfx_ordinal_sort.h"

#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <list>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

std::string ReadFileText(const std::string& path) {
  std::ifstream ifs(path);
  assert(ifs.is_open() && "Failed to open source file for contract test");
  std::ostringstream oss;
  oss << ifs.rdbuf();
  return oss.str();
}

// 1. Non-blocking 15 ms DelayedDispatchQueue min-heap & cancellation promotion.
void TestNonBlockingOverlappedMinHeap() {
  using Clock = std::chrono::steady_clock;
  xe::kernel::DelayedDispatchQueue queue;
  std::list<std::function<void()>> immediate;
  std::vector<int> fired;

  const auto t0 = Clock::now();
  queue.Push(t0 + std::chrono::milliseconds(50), 0x1000u, 1u,
             [&]() { fired.push_back(1); });
  queue.Push(t0 + std::chrono::milliseconds(10), 0x2000u, 2u,
             [&]() { fired.push_back(2); });
  queue.Push(t0 + std::chrono::milliseconds(10), 0x3000u, 3u,
             [&]() { fired.push_back(3); });

  assert(queue.size() == 3);
  assert(!queue.empty());

  // Not ready at t0 + 5 ms; ready at t0 + 10 ms in FIFO tie-break order (2, 3).
  std::function<void()> fn;
  assert(!queue.TryPopReady(t0 + std::chrono::milliseconds(5), false, fn));
  assert(queue.TryPopReady(t0 + std::chrono::milliseconds(10), false, fn));
  fn();
  assert(queue.TryPopReady(t0 + std::chrono::milliseconds(10), false, fn));
  fn();
  assert(fired.size() == 2 && fired[0] == 2 && fired[1] == 3);

  // Cancel promotion moves 0x1000 immediately to immediate queue.
  assert(queue.PromoteToImmediate(0x1000u, 1u, immediate));
  assert(queue.empty());
  assert(immediate.size() == 1);
  immediate.front()();
  assert(fired.size() == 3 && fired[2] == 1);

  // Flush pops even future deadlines.
  queue.Push(t0 + std::chrono::hours(1), 0x4000u, 4u,
             [&]() { fired.push_back(4); });
  assert(queue.TryPopReady(t0, true, fn));
  fn();
  assert(fired.size() == 4 && fired[3] == 4);
}

// 2. GDFX directory-table ordinal sorting (e3f15839f).
void TestGdfxDirectoryTableOrder() {
  std::vector<std::pair<uint32_t, std::string>> entries = {
      {10u, "A_game"},
      {15u, "B_game"},
      {0u, "M_game"},
      {5u, "Z_game"},
  };
  xe::vfs::SortGdfxEntriesByOrdinal(entries);
  assert(entries[0].second == "M_game");
  assert(entries[1].second == "Z_game");
  assert(entries[2].second == "A_game");
  assert(entries[3].second == "B_game");
}

// 3. Unified XNetBlockTracker (b9ef15107).
void TestUnifiedXNetBlockTracking() {
  using xe::kernel::xam::XNetBlockKind;
  xe::kernel::xam::XNetBlockTracker tracker;

  tracker.Track(0x1000u, XNetBlockKind::kDns);
  tracker.Track(0x2000u, XNetBlockKind::kQos);
  tracker.Track(0x3000u, XNetBlockKind::kToken);

  assert(tracker.IsTracked(0x1000u, XNetBlockKind::kDns));
  assert(!tracker.IsTracked(0x1000u, XNetBlockKind::kQos));

  // Wrong-kind release rejected.
  assert(!tracker.Untrack(0x1000u, XNetBlockKind::kQos));
  assert(!tracker.Untrack(0x2000u, XNetBlockKind::kDns));
  assert(!tracker.Untrack(0x3000u, XNetBlockKind::kQos));
  // Valid release succeeds once; double-free rejected.
  assert(tracker.Untrack(0x1000u, XNetBlockKind::kDns));
  assert(!tracker.Untrack(0x1000u, XNetBlockKind::kDns));
  assert(tracker.Untrack(0x2000u, XNetBlockKind::kQos));
  assert(!tracker.Untrack(0x2000u, XNetBlockKind::kQos));
  assert(tracker.Untrack(0x3000u, XNetBlockKind::kToken));
  assert(!tracker.Untrack(0x3000u, XNetBlockKind::kToken));
  // Foreign/null pointer rejected.
  assert(!tracker.Untrack(0u, XNetBlockKind::kDns));
  assert(!tracker.Untrack(0xDEADBEEFu, XNetBlockKind::kQos));

  tracker.Track(0x4000u, XNetBlockKind::kDns);
  tracker.Clear();
  assert(!tracker.IsTracked(0x4000u, XNetBlockKind::kDns));
}

// 4. XStringVerify response: 6 bytes, without padding, then the results
// (dbf239118).
void TestXStringVerifyResponse() {
  using xe::kernel::xam::GetStringVerifyResultsSize;
  using xe::kernel::xam::WriteStringVerifyResponse;

  assert(GetStringVerifyResultsSize(0) == 6u);
  assert(GetStringVerifyResultsSize(3) == 18u);

  uint8_t results[20];
  std::memset(results, 0xCD, sizeof(results));
  WriteStringVerifyResponse(results, 0x40001000u, 3);
  const uint8_t expected[20] = {0x00, 0x03, 0x40, 0x00, 0x10, 0x06, 0,
                                0,    0,    0,    0,    0,    0,    0,
                                0,    0,    0,    0,    0xCD, 0xCD};
  assert(std::memcmp(results, expected, sizeof(results)) == 0);
}

// 5. Pause-aware SessionHeartbeatScheduler with 5 min cadence & backoff (af2b62c23).
void TestSessionHeartbeatScheduler() {
  using xe::kernel::net::SessionHeartbeatScheduler;
  SessionHeartbeatScheduler sched;

  // First tick with hosted Live session sends immediately.
  assert(sched.ShouldSend(5, false, true, true));
  sched.RecordResult(true);

  // Next 59 ticks (295 s) do not send; tick 60 (300 s = 5 min) sends.
  for (int i = 0; i < 59; ++i) {
    assert(!sched.ShouldSend(5, false, true, true));
  }
  assert(sched.ShouldSend(5, false, true, true));
  // Failure #1 -> backoff 30 s (6 ticks).
  sched.RecordResult(false);
  for (int i = 0; i < 5; ++i) {
    assert(!sched.ShouldSend(5, false, true, true));
  }
  assert(sched.ShouldSend(5, false, true, true));
  // Failure #2..#10 backoff ladder.
  sched.RecordResult(false);
  assert(SessionHeartbeatScheduler::BackoffSecondsForFailures(2) == 60u);
  assert(SessionHeartbeatScheduler::BackoffSecondsForFailures(3) == 120u);
  assert(SessionHeartbeatScheduler::BackoffSecondsForFailures(4) == 240u);
  assert(SessionHeartbeatScheduler::BackoffSecondsForFailures(5) == 300u);
  assert(SessionHeartbeatScheduler::BackoffSecondsForFailures(10) == 300u);

  // Recovery resets back to 300 s.
  sched.RecordResult(true);
  for (int i = 0; i < 59; ++i) {
    assert(!sched.ShouldSend(5, false, true, true));
  }
  assert(sched.ShouldSend(5, false, true, true));
  sched.RecordResult(true);

  // Pause suppresses heartbeats; resume fires IMMEDIATELY!
  assert(!sched.ShouldSend(5, true, true, true));
  assert(!sched.ShouldSend(5, true, true, true));
  assert(sched.ShouldSend(5, false, true, true));
  sched.RecordResult(true);

  // Disconnect resets scheduler cleanly (next connected tick fires immediately).
  assert(!sched.ShouldSend(5, false, false, true));
  assert(sched.ShouldSend(5, false, true, true));
}

void TestSourceContracts(const std::string& cpp_root) {
  const std::string ks_h =
      ReadFileText(cpp_root + "/xenia/src/xenia/kernel/kernel_state.h");
  const std::string ks_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/kernel/kernel_state.cc");
  const std::string disc_cc = ReadFileText(
      cpp_root + "/xenia/src/xenia/vfs/devices/disc_image_device.cc");
  const std::string svod_cc = ReadFileText(
      cpp_root +
      "/xenia/src/xenia/vfs/devices/xcontent_devices/svod_container_device.cc");
  const std::string xam_mod_h =
      ReadFileText(cpp_root + "/xenia/src/xenia/kernel/xam/xam_module.h");
  const std::string xam_net_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/kernel/xam/xam_net.cc");
  const std::string xlb_cc = ReadFileText(
      cpp_root + "/xenia/src/xenia/kernel/xam/apps/xlivebase_app.cc");
  const std::string xam_info_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/kernel/xam/xam_info.cc");
  const std::string xlive_h =
      ReadFileText(cpp_root + "/xenia/src/xenia/kernel/XLiveAPI.h");
  const std::string xlive_cpp =
      ReadFileText(cpp_root + "/xenia/src/xenia/kernel/XLiveAPI.cpp");
  const std::string ut_h =
      ReadFileText(cpp_root + "/xenia/src/xenia/kernel/xam/user_tracker.h");
  const std::string ut_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/kernel/xam/user_tracker.cc");

  // a31f5419e: non-blocking 15 ms DelayedDispatchQueue, no Sleep.
  assert(ks_h.find("DelayedDispatchQueue delayed_dispatch_heap_;") !=
         std::string::npos);
  assert(ks_cc.find("kDeferredOverlappedDelayMillis(15)") != std::string::npos);
  assert(ks_cc.find("xe::threading::Sleep(kDeferredOverlappedDelayMillis)") ==
         std::string::npos);
  assert(ks_cc.find("Clock::ScaleGuestDurationMillis(") != std::string::npos);
  assert(ks_cc.find("delayed_dispatch_heap_.clear();") !=
         std::string::npos);
  // With its thread gone, nothing completes a request: a CancelOverlapped that
  // waits for one has to be let go. Only the calls are checked here, not the race.
  const size_t shutdown_begin =
      ks_cc.find("void KernelState::ShutdownDispatchThread() {");
  assert(shutdown_begin != std::string::npos);
  const std::string shutdown = ks_cc.substr(
      shutdown_begin, ks_cc.find("\n}", shutdown_begin) - shutdown_begin);
  const size_t thread_ended = shutdown.find("dispatch_thread_->Wait(");
  assert(thread_ended != std::string::npos);
  const size_t forgotten =
      shutdown.find("deferred_overlapped_requests_.clear();", thread_ended);
  assert(forgotten != std::string::npos);
  assert(shutdown.find("deferred_overlapped_cond_.notify_all();", forgotten) !=
         std::string::npos);

  // e3f15839f: GDFX directory-table ordinal sort helper in both ISO and SVOD.
  assert(disc_cc.find("SortGdfxEntriesByOrdinal(ordered_entries);") !=
         std::string::npos);
  assert(svod_cc.find("SortGdfxEntriesByOrdinal(ordered_entries);") !=
         std::string::npos);

  // b9ef15107 + c5a98a3db + 033d896b3.
  assert(xam_mod_h.find("XNetBlockTracker xnet_block_tracker_;") !=
         std::string::npos);
  assert(xam_mod_h.find("TrackXNetBlock(") != std::string::npos);
  assert(xam_mod_h.find("UntrackXNetBlock(") != std::string::npos);
  assert(xam_net_cc.find("XamModule::XNetBlockKind::kDns") != std::string::npos);
  assert(xam_net_cc.find("XamModule::XNetBlockKind::kQos") != std::string::npos);
  assert(xam_net_cc.find("XamModule::XNetBlockKind::kToken") !=
         std::string::npos);
  assert(xam_net_cc.find("qos->count = count;") != std::string::npos);
  assert(xam_net_cc.find("if (!settings || settings->SizeOfStruct != kXAuthSettingsSize)") !=
         std::string::npos);

  // dbf239118: XStringVerify packed response.
  assert(xlb_cc.find("xam::GetStringVerifyResultsSize(num_strings)") !=
         std::string::npos);
  assert(xlb_cc.find("xam::WriteStringVerifyResponse(") != std::string::npos);

  // 5eede7b21: XCustom* exports.
  assert(xam_info_cc.find("DECLARE_XAM_EXPORT1(XCustomUnregisterDynamicActions") !=
         std::string::npos);
  assert(xam_info_cc.find("DECLARE_XAM_EXPORT2(XCustomSetDynamicActions") !=
         std::string::npos);
  assert(xam_info_cc.find("DECLARE_XAM_EXPORT1(XCustomGetLastActionPressEx") !=
         std::string::npos);
  assert(xam_info_cc.find("DECLARE_XAM_EXPORT1(XCustomGetCurrentGamercard") !=
         std::string::npos);

  // af2b62c23: SessionHeartbeat 3 s timeout + single-flight + pause-aware scheduler.
  assert(xlive_h.find("kSessionHeartbeatTimeoutSeconds = 3") !=
         std::string::npos);
  assert(xlive_h.find("bool SessionHeartbeat(uint64_t session_id, uint64_t xuid);") !=
         std::string::npos);
  assert(xlive_cpp.find("session_heartbeat_in_flight_") != std::string::npos);
  assert(ut_h.find("SessionHeartbeatScheduler") != std::string::npos);
  assert(ut_cc.find("emulator()->is_paused()") != std::string::npos);
  assert(ut_cc.find("session_heartbeat_scheduler_.ShouldSend(") !=
         std::string::npos);
}

}  // namespace

int main(int argc, char** argv) {
  TestNonBlockingOverlappedMinHeap();
  TestGdfxDirectoryTableOrder();
  TestUnifiedXNetBlockTracking();
  TestXStringVerifyResponse();
  TestSessionHeartbeatScheduler();
  if (argc > 1) {
    TestSourceContracts(argv[1]);
  }
  std::printf("v060_kernel_net_vfs_test: PASS\n");
  return 0;
}
