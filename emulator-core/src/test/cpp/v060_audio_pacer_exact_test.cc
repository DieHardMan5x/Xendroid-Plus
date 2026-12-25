// SPDX-License-Identifier: BSD-3-Clause
// Native C++20 unit & source-contract tests for Xendroid+ 0.6.0 exact rational
// nanosecond audio pacer (16,000,000 / 3 ns = 5,333,333 + 1/3 ns per tick).

#define XENIA_APU_AUDIO_SYSTEM_PURE_PAUSE_STATE_ONLY 1
#include "xenia/apu/audio_system.h"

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

#define V060_AUDIO_CHECK(cond)                                            \
  do {                                                                    \
    if (!(cond)) {                                                        \
      std::fprintf(stderr,                                                \
                   "v060_audio_pacer_exact_test failed (%s:%d): %s\n",    \
                   __FILE__, __LINE__, #cond);                            \
      std::abort();                                                       \
    }                                                                     \
  } while (false)

std::string ReadText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  V060_AUDIO_CHECK(in.is_open());
  std::ostringstream ss;
  ss << in.rdbuf();
  std::string s = ss.str();
  s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
  return s;
}

void TestExactRationalTicksAndZeroDrift() {
  xe::apu::AudioPumpPacer pacer;
  // ADPF target constant must be exact 5,333,333 ns.
  V060_AUDIO_CHECK(xe::apu::AudioPumpPacer::kIntervalBaseNs == 5333333);
  V060_AUDIO_CHECK(xe::apu::AudioPumpPacer::kIntervalNumNs == 16000000);
  V060_AUDIO_CHECK(xe::apu::AudioPumpPacer::kIntervalDen == 3);

  // First 6 ticks follow exact 5333333, 5333333, 5333334 cycle.
  const uint64_t expected_steps[6] = {5333333u, 5333333u, 5333334u,
                                      5333333u, 5333333u, 5333334u};
  for (int i = 0; i < 6; ++i) {
    V060_AUDIO_CHECK(pacer.StepIntervalNs(1.0) == expected_steps[i]);
  }
  V060_AUDIO_CHECK(pacer.rem_thirds == 0u);

  // Simulate 1,000,000 ticks starting after 100 days of steady_clock uptime
  // (~8.64e15 ns, where double precision would degrade).
  pacer.Reset();
  const uint64_t start_ns = 100ULL * 86400ULL * 1000000000ULL;
  uint64_t simulated_now = start_ns;
  // Initial tick (due == 0 -> anchors at start_ns).
  const uint64_t first_due = pacer.Advance(simulated_now, 1.0);
  V060_AUDIO_CHECK(first_due == 0u);
  V060_AUDIO_CHECK(pacer.next_pump_ns == start_ns + 5333333ULL);
  V060_AUDIO_CHECK(pacer.rem_thirds == 1u);

  // Advance remaining 999,999 ticks waking up ahead of each deadline
  // (steady-state worker pacing).
  constexpr uint64_t kTotalTicks = 1000000ULL;
  for (uint64_t tick = 1; tick < kTotalTicks; ++tick) {
    const uint64_t wake_ns = xe::apu::AudioPumpPacer::WakeTargetNs(pacer.next_pump_ns);
    const uint64_t prev_due = pacer.Advance(wake_ns, 1.0);
    V060_AUDIO_CHECK(prev_due > wake_ns);
  }
  const uint64_t elapsed_ns = pacer.next_pump_ns - start_ns;
  // Exact 1,000,000 * 16,000,000 / 3 = 5,333,333,333,333 + 1/3 ns.
  V060_AUDIO_CHECK(elapsed_ns == 5333333333333ULL);
  V060_AUDIO_CHECK(pacer.rem_thirds == 1u);

  // Two more ticks complete 1,000,002 ticks (multiple of 3) -> EXACTLY 0 ns drift!
  for (int k = 0; k < 2; ++k) {
    pacer.Advance(xe::apu::AudioPumpPacer::WakeTargetNs(pacer.next_pump_ns), 1.0);
  }
  const uint64_t elapsed_mult3 = pacer.next_pump_ns - start_ns;
  const uint64_t exact_mult3 = (1000002ULL / 3ULL) * 16000000ULL;
  V060_AUDIO_CHECK(elapsed_mult3 == exact_mult3);
  V060_AUDIO_CHECK(pacer.rem_thirds == 0u);
}

void TestTimeScalingAndStallRecovery() {
  xe::apu::AudioPumpPacer pacer;
  const uint64_t start_ns = 1000000000ULL;

  // 2x guest speed -> 300,000 ticks == 800,000,000,000 ns (0 ns drift).
  pacer.Advance(start_ns, 2.0);
  for (uint64_t i = 1; i < 300000ULL; ++i) {
    pacer.Advance(xe::apu::AudioPumpPacer::WakeTargetNs(pacer.next_pump_ns), 2.0);
  }
  V060_AUDIO_CHECK(pacer.next_pump_ns - start_ns == 800000000000ULL);
  V060_AUDIO_CHECK(pacer.rem_thirds == 0u);

  // 0.5x guest speed -> 300,000 ticks == 3,200,000,000,000 ns (0 ns drift).
  pacer.Reset();
  pacer.Advance(start_ns, 0.5);
  for (uint64_t i = 1; i < 300000ULL; ++i) {
    pacer.Advance(xe::apu::AudioPumpPacer::WakeTargetNs(pacer.next_pump_ns), 0.5);
  }
  V060_AUDIO_CHECK(pacer.next_pump_ns - start_ns == 3200000000000ULL);
  V060_AUDIO_CHECK(pacer.rem_thirds == 0u);

  // Stall recovery: if now_ns jumps past next_pump_ns, re-anchor at now_ns and
  // reset fractional remainder so pacing doesn't burst infinitely.
  pacer.Reset();
  pacer.Advance(1000000000ULL, 1.0);
  const uint64_t late_now = 2000000000ULL;
  pacer.Advance(late_now, 1.0);
  V060_AUDIO_CHECK(pacer.next_pump_ns == late_now + 5333333ULL);
  V060_AUDIO_CHECK(pacer.rem_thirds == 1u);

  // WakeTargetNs underflow protection.
  V060_AUDIO_CHECK(xe::apu::AudioPumpPacer::WakeTargetNs(0) == 0);
  V060_AUDIO_CHECK(xe::apu::AudioPumpPacer::WakeTargetNs(100000) == 0);
  V060_AUDIO_CHECK(xe::apu::AudioPumpPacer::WakeTargetNs(500000) == 100000);
}

void TestSourceContracts(const fs::path& cpp_dir) {
  const std::string audio_cc =
      ReadText(cpp_dir / "xenia/src/xenia/apu/audio_system.cc");
  V060_AUDIO_CHECK(audio_cc.find("AudioSystem::kAudioPumpIntervalNs") !=
                   std::string::npos);
  V060_AUDIO_CHECK(audio_cc.find("pump_pacer.Advance(") != std::string::npos);
  V060_AUDIO_CHECK(audio_cc.find("AudioPumpPacer::WakeTargetNs(") !=
                   std::string::npos);
}

}  // namespace

int main(int argc, char** argv) {
  TestExactRationalTicksAndZeroDrift();
  TestTimeScalingAndStallRecovery();
  if (argc >= 2 && argv[1] && argv[1][0] != '\0') {
    TestSourceContracts(fs::path(argv[1]));
  }
  std::printf("v060_audio_pacer_exact_test: PASS\n");
  return 0;
}
