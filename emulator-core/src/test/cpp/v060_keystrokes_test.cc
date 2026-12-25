// XInputGetKeystroke on Android, through the production driver and InputSystem: a
// tap between two reads used to give the title only its KEYUP, and nothing
// repeated. The rules are the ones of Edge's SDL driver.

#include "v060_test_cvars.h"

#define DEFINE_double(name, value, description, category) \
  TEST_CVAR(double, name, value)
#define DEFINE_transient_string(name, value, description, category) \
  TEST_CVAR(std::string, name, value)
#define OVERRIDE_PERSIST_bool(name, value) cvars::name = value
#define UPDATE_from_int32(...)

#include <chrono>
#include <cstdio>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

// The real ones bring in the whole kernel and libusb.
#define XENIA_KERNEL_UTIL_SHIM_UTILS_H_
#define XENIA_HID_PORTAL_HARDWARE_PORTAL_H_
#include "xenia/hid/portal/portal.h"
namespace xe {
namespace hid {
Portal::Portal() = default;
Portal::~Portal() = default;
X_STATUS Portal::Read(std::span<uint8_t>, uint32_t&, uint16_t&) { return 0; }
X_STATUS Portal::Write(std::span<uint8_t>) { return 0; }
class HardwarePortal final : public Portal {
  void OnDeviceArrival() override {}
  void OnDeviceRemoval() override {}
  void OpenDevice() override {}
  void CloseDevice() override {}
  X_STATUS ReadInternal(std::span<uint8_t>, int32_t&) override { return 0; }
  X_STATUS WriteInternal(std::span<uint8_t>) override { return 0; }
};
}  // namespace hid
namespace kernel {
struct KernelState {
  void BroadcastNotification(uint32_t, uint32_t) {}
};
KernelState* kernel_state() { return nullptr; }
}  // namespace kernel
}  // namespace xe

#include "xe_android_input_driver.cpp"
#include "xenia/hid/input_system.cc"

// Only for a change of controllers, which these tests don't wait for.
bool xe::ui::WindowedAppContext::CallInUIThreadDeferred(std::function<void()>) {
  return true;
}
namespace xe::logging {
bool ShouldLog(LogLevel, uint32_t) { return false; }
namespace internal {
std::pair<char*, size_t> GetThreadBuffer() {
  static char buffer[1024];
  return {buffer, sizeof(buffer)};
}
void AppendLogLine(LogLevel, char, size_t) {}
}  // namespace internal
}  // namespace xe::logging
namespace cvars {
std::string zerofg_mode;
bool zerofg_frame_generation = false;
}  // namespace cvars
namespace xendroid {
void PadRecordObserve(uint16_t, int16_t, int16_t, int16_t, int16_t, uint8_t,
                      uint8_t) {}
void PadScriptSnapshot(bool& active, uint16_t&, float*) { active = false; }
}  // namespace xendroid

namespace {

using namespace std::chrono_literals;
using xe::X_RESULT;
using xe::hid::InputSystem;
using xe::hid::android::AndroidInputDriver;
using xe::hid::android::PadKeystrokes;
using Strokes = std::vector<std::string>;

#define CHECK(cond)                                                          \
  do {                                                                       \
    if (!(cond)) {                                                           \
      std::fprintf(stderr, "v060_keystrokes_test failed (%s:%d): %s\n",      \
                   __FILE__, __LINE__, #cond);                               \
      std::exit(1);                                                          \
    }                                                                        \
  } while (false)
#define CHECK_STROKES(actual, ...)                                           \
  do {                                                                       \
    const Strokes got = (actual);                                            \
    if (got != Strokes __VA_ARGS__) {                                        \
      std::fprintf(stderr, "v060_keystrokes_test failed (%s:%d): got",       \
                   __FILE__, __LINE__);                                      \
      for (const auto& stroke : got) std::fprintf(stderr, " %s", stroke.c_str()); \
      std::fprintf(stderr, "\n");                                            \
      std::exit(1);                                                          \
    }                                                                        \
  } while (false)

// The keys as the app numbers them (ControllerSlots.kt).
enum Key {
  kDpadDown = 3,
  kA = 4,
  kB = 5,
  kLeftTrigger = 14,
  kLeftStickLeft = 16,
  kLeftStickUp = 17,
  kLeftStickRight = 18,
};
constexpr short kDigital = -1;

std::string Name(uint16_t virtual_key) {
  using Vk = xe::ui::VirtualKey;
  switch (Vk(virtual_key)) {
    case Vk::kXInputPadA:
      return "A";
    case Vk::kXInputPadB:
      return "B";
    case Vk::kXInputPadDpadDown:
      return "Down";
    case Vk::kXInputPadLTrigger:
      return "LT";
    case Vk::kXInputPadLThumbLeft:
      return "LSLeft";
    case Vk::kXInputPadLThumbUp:
      return "LSUp";
    case Vk::kXInputPadLThumbRight:
      return "LSRight";
    case Vk::kXInputPadLThumbUpLeft:
      return "LSUpLeft";
    case Vk::kXInputPadLThumbUpRight:
      return "LSUpRight";
    default:
      return "?" + std::to_string(virtual_key);
  }
}

std::string Text(uint16_t virtual_key, uint16_t flags) {
  return Name(virtual_key) + (flags == 1   ? "+"
                              : flags == 2 ? "-"
                              : flags == 5 ? "*"
                                           : "!");
}

// A title in a menu: each frame it reads the keystrokes until there's none.
struct Title {
  InputSystem input{nullptr};
  AndroidInputDriver* pad = nullptr;

  Title() {
    auto driver = std::make_unique<AndroidInputDriver>(nullptr, 0);
    pad = driver.get();
    pad->SetSlotConnected(1, true, "Second pad");
    input.AddDriver(std::move(driver));
    input.Setup();
    CHECK_STROKES(Read(0), {});
    CHECK_STROKES(Read(1), {});
  }

  uint32_t Read(uint32_t user, Strokes& strokes) {
    for (int i = 0; i < 1000; ++i) {
      xe::hid::X_INPUT_KEYSTROKE stroke = {};
      const uint32_t result = input.GetKeystroke(user, 1, &stroke);
      if (result != X_ERROR_SUCCESS) {
        return result;
      }
      CHECK(stroke.user_index == user);
      strokes.push_back(Text(stroke.virtual_key, stroke.flags));
    }
    CHECK(!"the title never sees the end of the keystrokes");
    return 0;
  }
  Strokes Read(uint32_t user) {
    Strokes strokes;
    CHECK(Read(user, strokes) == X_ERROR_EMPTY);
    return strokes;
  }

  void Tap(size_t slot, int key) {
    pad->OnKey(slot, key, true, kDigital);
    pad->OnKey(slot, key, false, kDigital);
  }
};

void Sleep(int ms) {
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

void TestTaps() {
  Title title;
  // Between two frames.
  title.Tap(0, kA);
  CHECK_STROKES(title.Read(0), {"A+", "A-"});
  title.Tap(0, kA);
  title.Tap(0, kA);
  CHECK_STROKES(title.Read(0), {"A+", "A-", "A+", "A-"});
  // In the order of the fingers, not in the one of the keys.
  title.pad->OnKey(0, kB, true, kDigital);
  title.pad->OnKey(0, kA, true, kDigital);
  title.pad->OnKey(0, kB, false, kDigital);
  CHECK_STROKES(title.Read(0), {"B+", "A+", "B-"});
  title.pad->OnKey(0, kA, false, kDigital);
  CHECK_STROKES(title.Read(0), {"A-"});
}

void TestPlayers() {
  Title title;
  title.Tap(1, kB);
  title.Tap(0, kA);
  CHECK_STROKES(title.Read(1), {"B+", "B-"});
  CHECK_STROKES(title.Read(0), {"A+", "A-"});
  CHECK_STROKES(title.Read(1), {});
  Strokes none;
  CHECK(title.Read(2, none) == X_ERROR_DEVICE_NOT_CONNECTED);
}

void TestHeld() {
  Title title;
  title.pad->OnKey(0, kDpadDown, true, kDigital);
  const auto start = std::chrono::steady_clock::now();
  CHECK_STROKES(title.Read(0), {"Down+"});
  // With the driver's own clock, which is in whole milliseconds. TestRepeat has the
  // pace of the ones that follow.
  Strokes repeats;
  while (repeats.empty()) {
    CHECK(std::chrono::steady_clock::now() - start < 10s);
    Sleep(5);
    title.Read(0, repeats);
  }
  CHECK(std::chrono::steady_clock::now() - start >= 399ms);
  CHECK_STROKES(repeats, {"Down*"});
  title.pad->OnKey(0, kDpadDown, false, kDigital);
  CHECK_STROKES(title.Read(0), {"Down-"});
}

void TestAnalog() {
  Title title;
  title.pad->OnKey(0, kLeftTrigger, true, 0x1F);
  CHECK_STROKES(title.Read(0), {});
  title.pad->OnKey(0, kLeftTrigger, true, 0x20);
  title.pad->OnKey(0, kLeftTrigger, true, 0xFF);
  CHECK_STROKES(title.Read(0), {"LT+"});
  title.pad->OnKey(0, kLeftTrigger, true, 0x10);
  title.pad->OnKey(0, kLeftTrigger, false, 0);
  CHECK_STROKES(title.Read(0), {"LT-"});

  // A stick counts from 61% of its way, and a diagonal is a key of its own.
  title.pad->OnKey(0, kLeftStickLeft, true, -19000);
  CHECK_STROKES(title.Read(0), {});
  title.pad->OnKey(0, kLeftStickLeft, true, -30000);
  CHECK_STROKES(title.Read(0), {"LSLeft+"});
  title.pad->OnKey(0, kLeftStickUp, true, 25000);
  CHECK_STROKES(title.Read(0), {"LSLeft-", "LSUpLeft+"});
  // The app sends one direction after the other: from up and left to up and
  // right there's no "up", and neither is there on the way to rest.
  title.pad->OnKey(0, kLeftStickLeft, false, 0);
  title.pad->OnKey(0, kLeftStickRight, true, 25000);
  CHECK_STROKES(title.Read(0), {"LSUpLeft-", "LSUpRight+"});
  title.pad->OnKey(0, kLeftStickRight, false, 0);
  title.pad->OnKey(0, kLeftStickUp, false, 0);
  CHECK_STROKES(title.Read(0), {"LSUpRight-"});
}

void TestDisconnection() {
  Title title;
  title.pad->OnKey(1, kA, true, kDigital);
  CHECK_STROKES(title.Read(1), {"A+"});
  title.pad->OnKey(1, kB, true, kDigital);
  title.pad->SetSlotConnected(1, false, "");
  Strokes none;
  CHECK(title.Read(1, none) == X_ERROR_DEVICE_NOT_CONNECTED);
  CHECK(none.empty());
  // The title knows of A, and not of B.
  title.pad->SetSlotConnected(1, true, "");
  CHECK_STROKES(title.Read(1), {"A-"});
}

void TestInterface() {
  Title title;
  title.pad->OnKey(0, kA, true, kDigital);
  CHECK_STROKES(title.Read(0), {"A+"});
  title.input.AddUIInputBlocker();
  title.pad->OnKey(0, kA, false, kDigital);
  title.Tap(0, kB);
  CHECK_STROKES(title.Read(0), {});
  // The shortest UI of xam.
  Sleep(200);
  title.input.RemoveUIInputBlocker();
  // The release of what the title knows is held, and nothing of what was for
  // the UI.
  CHECK_STROKES(title.Read(0), {"A-"});
}

// The queue on its own, with a clock of the test.
constexpr uint64_t kBitDown = 0x0002;
constexpr uint64_t kBitA = 0x1000;
constexpr uint64_t kBitB = 0x2000;

Strokes Drain(PadKeystrokes& pad, uint64_t now) {
  Strokes strokes;
  while (const auto stroke = pad.Read(now)) {
    strokes.push_back(Text(uint16_t(stroke->virtual_key), stroke->flags));
    CHECK(strokes.size() < 1000);
  }
  return strokes;
}

void TestRepeat() {
  PadKeystrokes pad;
  uint64_t now = 5000;
  // Reads each 10 ms until |end|, and says when each keystroke came.
  const auto read_until = [&](uint64_t end) {
    Strokes strokes;
    for (; now <= end; now += 10) {
      for (const std::string& stroke : Drain(pad, now)) {
        strokes.push_back(stroke + std::to_string(now));
      }
    }
    return strokes;
  };
  CHECK_STROKES(read_until(5000), {});
  pad.OnKeys(kBitDown, now);
  CHECK_STROKES(read_until(5700),
                {"Down+5010", "Down*5410", "Down*5510", "Down*5610"});
  // The last one pressed takes the repeat, and gives it back to nobody.
  pad.OnKeys(kBitDown | kBitB, now);
  CHECK_STROKES(read_until(6200), {"B+5710", "B*6110"});
  pad.OnKeys(kBitDown, now);
  CHECK_STROKES(read_until(7500), {"B-6210"});
  pad.OnKeys(0, now);
  CHECK_STROKES(read_until(8000), {"Down-7510"});
}

void TestLimit() {
  PadKeystrokes pad;
  uint64_t now = 5000;
  CHECK_STROKES(Drain(pad, now), {});
  // In a title that doesn't read, taps don't pile up for a menu that does.
  for (int i = 0; i < 100000; ++i) {
    pad.OnKeys(kBitA, now += 30);
    pad.OnKeys(0, now += 30);
  }
  pad.OnKeys(kBitB, now += 30);
  CHECK_STROKES(Drain(pad, now), {"B+"});
  pad.OnKeys(0, now += 30);
  CHECK_STROKES(Drain(pad, now), {"B-"});
  // And no title gets more than what is kept, whatever comes between two reads.
  for (int i = 0; i < 10000; ++i) {
    pad.OnKeys(kBitA, now);
    pad.OnKeys(0, now);
  }
  const Strokes strokes = Drain(pad, now);
  CHECK(strokes.size() <= PadKeystrokes::kMaxChanges);
  for (size_t i = 0; i < strokes.size(); ++i) {
    CHECK(strokes[i] == (i % 2 ? "A-" : "A+"));
  }
}

void TestWhatTheTitleKnows() {
  // Any keys, reads and pauses: each key goes down and up by turns, only one that
  // is down repeats, and after the last keystroke the title knows them all.
  std::mt19937 random(281);
  PadKeystrokes pad;
  uint64_t now = 5000;
  uint64_t live = 0;
  std::vector<uint16_t> down;
  for (int step = 0; step < 200000; ++step) {
    now += random() % 40;
    if (random() % 500 == 0) {
      now += 5000;
    }
    if (random() % 2000 == 0) {
      live = 0;
      pad.Release();
    }
    const uint16_t button = uint16_t(1) << (random() % 16);
    live ^= button & 0xF7FF;
    // A stick in a random place, in some of the steps.
    const int16_t x = random() % 3 ? 0 : int16_t(random());
    const int16_t y = random() % 3 ? 0 : int16_t(random());
    live = (live & 0xFFFF) | PadKeystrokes::Keys(0, 0, uint8_t(random()), x, y,
                                                 0, 0);
    pad.OnKeys(live, now);
    if (random() % 4) {
      continue;
    }
    while (const auto stroke = pad.Read(now)) {
      const uint16_t key = uint16_t(stroke->virtual_key);
      const auto at = std::find(down.begin(), down.end(), key);
      switch (stroke->flags) {
        case 1:
          CHECK(at == down.end());
          down.push_back(key);
          break;
        case 2:
          CHECK(at != down.end());
          down.erase(at);
          break;
        default:
          CHECK(stroke->flags == 5 && at != down.end());
      }
    }
    CHECK(down.size() == size_t(__builtin_popcountll(live)));
  }
}

}  // namespace

int main() {
  TestRepeat();
  TestLimit();
  TestWhatTheTitleKnows();
  TestTaps();
  TestPlayers();
  TestHeld();
  TestAnalog();
  TestDisconnection();
  TestInterface();
  std::printf("v060_keystrokes_test: OK\n");
  return 0;
}
