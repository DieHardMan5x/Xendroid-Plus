// SPDX-License-Identifier: BSD-3-Clause
// Native C++20 unit & source-contract tests for Xendroid+ 0.6.0 Input Press
// Latch (ARMSX2 82437fc69 inspired, 100 ms max TTL, 1 guest read window).

#define XENIA_HID_INPUT_SYSTEM_PURE_LATCH_ONLY 1
#include "xenia/hid/input_system.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {

namespace fs = std::filesystem;

#define V060_INP_CHECK(cond)                                            \
  do {                                                                  \
    if (!(cond)) {                                                      \
      std::fprintf(stderr,                                              \
                   "v060_input_press_latch_test failed (%s:%d): %s\n",  \
                   __FILE__, __LINE__, #cond);                          \
      std::abort();                                                     \
    }                                                                   \
  } while (false)

constexpr uint64_t Ms(uint64_t ms) { return ms * 1000000ULL; }
constexpr uint16_t kBtnA = 0x1000u;
constexpr uint16_t kBtnB = 0x2000u;
constexpr uint16_t kBtnDpadUp = 0x0001u;
constexpr uint16_t kBtnReserved = 0x0800u;

std::string ReadText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  V060_INP_CHECK(in.is_open());
  std::ostringstream ss;
  ss << in.rdbuf();
  std::string s = ss.str();
  s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
  return s;
}

void TestFastTapBetweenPollsCapturedOnce() {
  xe::hid::DigitalButtonPressLatch latch;

  // Game runs at 25 FPS (40 ms frame). User taps A for 20 ms between polls.
  latch.OnButtonState(kBtnA, true, Ms(10));
  latch.OnButtonState(kBtnA, false, Ms(30));
  V060_INP_CHECK(latch.live_mask() == 0u);
  V060_INP_CHECK(latch.latched_mask() == kBtnA);

  // First guest poll at 40 ms sees A even though physical state is now 0.
  const uint16_t poll1 = latch.ConsumeForPoll(/*live_buttons=*/0u, Ms(40));
  V060_INP_CHECK(poll1 == kBtnA);
  V060_INP_CHECK(latch.latched_mask() == 0u);

  // Next guest poll at 80 ms sees 0 (1-read window — never sticks).
  const uint16_t poll2 = latch.ConsumeForPoll(/*live_buttons=*/0u, Ms(80));
  V060_INP_CHECK(poll2 == 0u);
}

void TestTtlExpiryPreventsStaleMenuPress() {
  xe::hid::DigitalButtonPressLatch latch;

  // Tap occurred while paused at t=10 ms; guest resumes at t=111 ms (101 ms >
  // 100 ms TTL).
  latch.OnButtonState(kBtnA, true, Ms(10));
  latch.OnButtonState(kBtnA, false, Ms(25));
  const uint16_t expired = latch.ConsumeForPoll(0u, Ms(111));
  V060_INP_CHECK(expired == 0u);
  V060_INP_CHECK(latch.latched_mask() == 0u);

  // Exact boundary: delta == 100 ms is still valid; 100 ms + 1 ns expires.
  latch.OnButtonState(kBtnB, true, Ms(200));
  latch.OnButtonState(kBtnB, false, Ms(210));
  V060_INP_CHECK(latch.ConsumeForPoll(0u, Ms(300)) == kBtnB);

  latch.OnButtonState(kBtnB, true, Ms(400));
  latch.OnButtonState(kBtnB, false, Ms(410));
  V060_INP_CHECK(latch.ConsumeForPoll(0u, Ms(500) + 1ULL) == 0u);

  // Non-monotonic timestamp (now < press_ts) expires safely without underflow.
  latch.OnButtonState(kBtnA, true, Ms(1000));
  latch.OnButtonState(kBtnA, false, Ms(1005));
  V060_INP_CHECK(latch.ConsumeForPoll(0u, Ms(999)) == 0u);
}

void TestHeldButtonAndKeyRepeatZeroReleaseLatency() {
  xe::hid::DigitalButtonPressLatch latch;

  // Hold A across 2 polls, receive Android key-repeat event while held, then
  // release before poll 3. Poll 3 MUST return 0 immediately (no sticky release).
  latch.OnButtonState(kBtnA, true, Ms(10));
  V060_INP_CHECK(latch.ConsumeForPoll(kBtnA, Ms(20)) == kBtnA);
  V060_INP_CHECK(latch.latched_mask() == 0u);

  // OS key repeat while already held must NOT re-arm the latch.
  latch.OnButtonState(kBtnA, true, Ms(30));
  V060_INP_CHECK(latch.latched_mask() == 0u);
  V060_INP_CHECK(latch.ConsumeForPoll(kBtnA, Ms(40)) == kBtnA);

  latch.OnButtonState(kBtnA, false, Ms(50));
  V060_INP_CHECK(latch.ConsumeForPoll(0u, Ms(60)) == 0u);
}

void TestIndependentPerButtonTtlAndReservedMask() {
  xe::hid::DigitalButtonPressLatch latch;

  // Reserved bit 0x0800 is never latched.
  latch.OnButtonState(kBtnReserved, true, Ms(10));
  V060_INP_CHECK(latch.latched_mask() == 0u);

  // Button A tapped at 0 ms (will expire at 105 ms), Button B + DpadUp tapped
  // at 60 ms (still valid at 105 ms).
  latch.OnButtonState(kBtnA, true, Ms(0));
  latch.OnButtonState(kBtnA, false, Ms(15));
  latch.OnButtonsMask(kBtnB | kBtnDpadUp, Ms(60));
  latch.OnButtonsMask(0u, Ms(75));

  const uint16_t polled = latch.ConsumeForPoll(0u, Ms(105));
  V060_INP_CHECK(polled == (kBtnB | kBtnDpadUp));
  V060_INP_CHECK(latch.latched_mask() == 0u);

  // ClearLatched / Reset drop pending latches cleanly.
  latch.OnButtonState(kBtnA, true, Ms(200));
  latch.ClearLatched(kBtnA);
  V060_INP_CHECK(latch.ConsumeForPoll(0u, Ms(210)) == 0u);
}

void TestSourceContracts(const fs::path& cpp_dir) {
  const std::string input_cc =
      ReadText(cpp_dir / "xenia/src/xenia/hid/input_system.cc");
  // Outside of the namespaces, as the declaration the driver uses: inside
  // xe::hid it defines xe::hid::cvars::input_press_latch, and libe.so doesn't
  // link.
  const size_t definition = input_cc.find("\n    input_press_latch, true,");
  V060_INP_CHECK(definition != std::string::npos);
  V060_INP_CHECK(definition < input_cc.find("\nnamespace xe {"));

  const std::string android_drv =
      ReadText(cpp_dir / "xe_android_input_driver.cpp");
  V060_INP_CHECK(android_drv.find("press_latch.OnButtonState(") !=
                 std::string::npos);
  V060_INP_CHECK(android_drv.find("press_latch.ConsumeForPoll(") !=
                 std::string::npos);
  V060_INP_CHECK(android_drv.find("cvars::input_press_latch") !=
                 std::string::npos);
}

}  // namespace

int main(int argc, char** argv) {
  TestFastTapBetweenPollsCapturedOnce();
  TestTtlExpiryPreventsStaleMenuPress();
  TestHeldButtonAndKeyRepeatZeroReleaseLatency();
  TestIndependentPerButtonTtlAndReservedMask();
  if (argc >= 2 && argv[1] && argv[1][0] != '\0') {
    TestSourceContracts(fs::path(argv[1]));
  }
  std::printf("v060_input_press_latch_test: PASS\n");
  return 0;
}
