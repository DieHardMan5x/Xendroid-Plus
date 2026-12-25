// SPDX-License-Identifier: WTFPL

// XInputGetKeystroke for one controller, with the rules of Edge's SDL driver
// (hid/sdl/sdl_input_driver.cc). That one compares the buttons at each read, and
// loses a tap between two of them. Here the changes are queued as they come.

#ifndef xendroid_XE_ANDROID_KEYSTROKES_H
#define xendroid_XE_ANDROID_KEYSTROKES_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <iterator>
#include <optional>
#include <utility>

#include "xenia/hid/input.h"
#include "xenia/ui/virtual_key.h"

namespace xe {
namespace hid {
namespace android {

class PadKeystrokes {
 public:
  struct Keystroke {
    ui::VirtualKey virtual_key;
    uint16_t flags;
  };

  // How far a trigger and a stick go to count as pressed (Edge).
  static constexpr uint8_t kTriggerThreshold = 0x1F;
  static constexpr int16_t kThumbThreshold = 0x4E00;
  static constexpr uint64_t kRepeatDelayMs = 400;
  static constexpr uint64_t kRepeatRateMs = 100;
  // A title that hasn't read for this long, as over UI, a pause or a load, gets
  // what has changed since then and not each step of it, as from Edge's driver.
  // It's more than a frame and less than the shortest UI of xam (200 ms).
  static constexpr uint64_t kMaxReadGapMs = 150;
  // The app sends the axes of a stick one by one, so on its way to a diagonal, or
  // back, the stick is in another direction for less than this.
  static constexpr uint64_t kPassingMs = 10;
  static constexpr size_t kMaxChanges = 64;

  // One bit for each key of kKeys.
  static uint64_t Keys(uint16_t buttons, uint8_t left_trigger,
                       uint8_t right_trigger, int16_t thumb_lx,
                       int16_t thumb_ly, int16_t thumb_rx, int16_t thumb_ry) {
    // 0x0800 isn't a button.
    return (buttons & 0xF7FFu) |
           uint64_t(left_trigger > kTriggerThreshold) << kFirstAnalogKey |
           uint64_t(right_trigger > kTriggerThreshold)
               << (kFirstAnalogKey + 1) |
           Thumb(thumb_lx, thumb_ly) << (kFirstAnalogKey + 2) |
           Thumb(thumb_rx, thumb_ry) << (kFirstAnalogKey + 10);
  }

  // The keys that are pressed after each event of the controller.
  void OnKeys(uint64_t keys, uint64_t now_ms) {
    const uint64_t before = std::exchange(live_, keys);
    if (changes_.size() >= kMaxChanges) {
      QueueDifference(now_ms);
      return;
    }
    // Releases first: a stick leaves a direction before it's in the next one.
    Queue(before & ~keys, false, now_ms);
    Queue(keys & ~before, true, now_ms);
  }

  // Everything is let go, as when the controller goes away. The title still gets
  // the release of each key it saw pressed.
  void Release() {
    live_ = 0;
    QueueDifference(0);
  }

  std::optional<Keystroke> Read(uint64_t now_ms) {
    if (now_ms - std::exchange(last_read_ms_, now_ms) > kMaxReadGapMs) {
      QueueDifference(now_ms);
    }
    if (!changes_.empty()) {
      const Change change = changes_.front();
      changes_.pop_front();
      delivered_ ^= uint64_t(1) << change.key;
      // Only the last key pressed repeats, until any key is let go.
      repeat_key_.reset();
      if (change.down) {
        repeat_key_ = change.key;
        repeat_ms_ = now_ms + kRepeatDelayMs;
      }
      return Keystroke{kKeys[change.key],
                       uint16_t(change.down ? X_INPUT_KEYSTROKE_KEYDOWN
                                            : X_INPUT_KEYSTROKE_KEYUP)};
    }
    if (repeat_key_ && now_ms >= repeat_ms_) {
      repeat_ms_ = now_ms + kRepeatRateMs;
      return Keystroke{
          kKeys[*repeat_key_],
          uint16_t(X_INPUT_KEYSTROKE_KEYDOWN | X_INPUT_KEYSTROKE_REPEAT)};
    }
    return std::nullopt;
  }

 private:
  struct Change {
    uint8_t key;
    bool down;
    uint64_t time_ms;
  };

  static constexpr uint32_t kFirstAnalogKey = 16;
  // In the order of the title's keystrokes when several change at once (Edge).
  static constexpr std::array<ui::VirtualKey, 34> kKeys = {
      // The bits of X_INPUT_GAMEPAD::buttons.
      ui::VirtualKey::kXInputPadDpadUp,
      ui::VirtualKey::kXInputPadDpadDown,
      ui::VirtualKey::kXInputPadDpadLeft,
      ui::VirtualKey::kXInputPadDpadRight,
      ui::VirtualKey::kXInputPadStart,
      ui::VirtualKey::kXInputPadBack,
      ui::VirtualKey::kXInputPadLThumbPress,
      ui::VirtualKey::kXInputPadRThumbPress,
      ui::VirtualKey::kXInputPadLShoulder,
      ui::VirtualKey::kXInputPadRShoulder,
      ui::VirtualKey::kXInputPadGuide,
      ui::VirtualKey::kNone,
      ui::VirtualKey::kXInputPadA,
      ui::VirtualKey::kXInputPadB,
      ui::VirtualKey::kXInputPadX,
      ui::VirtualKey::kXInputPadY,
      // kFirstAnalogKey
      ui::VirtualKey::kXInputPadLTrigger,
      ui::VirtualKey::kXInputPadRTrigger,
      // The order of Thumb.
      ui::VirtualKey::kXInputPadLThumbUp,
      ui::VirtualKey::kXInputPadLThumbDown,
      ui::VirtualKey::kXInputPadLThumbRight,
      ui::VirtualKey::kXInputPadLThumbLeft,
      ui::VirtualKey::kXInputPadLThumbUpLeft,
      ui::VirtualKey::kXInputPadLThumbUpRight,
      ui::VirtualKey::kXInputPadLThumbDownRight,
      ui::VirtualKey::kXInputPadLThumbDownLeft,
      ui::VirtualKey::kXInputPadRThumbUp,
      ui::VirtualKey::kXInputPadRThumbDown,
      ui::VirtualKey::kXInputPadRThumbRight,
      ui::VirtualKey::kXInputPadRThumbLeft,
      ui::VirtualKey::kXInputPadRThumbUpLeft,
      ui::VirtualKey::kXInputPadRThumbUpRight,
      ui::VirtualKey::kXInputPadRThumbDownRight,
      ui::VirtualKey::kXInputPadRThumbDownLeft,
  };

  // One of the eight directions, or none.
  static uint64_t Thumb(int16_t x, int16_t y) {
    const bool up = y > kThumbThreshold;
    const bool down = y < ~kThumbThreshold;
    const bool right = x > kThumbThreshold;
    const bool left = x < ~kThumbThreshold;
    if (up || down) {
      return uint64_t(1) << (left    ? (up ? 4 : 7)
                             : right ? (up ? 5 : 6)
                                     : (up ? 0 : 1));
    }
    return uint64_t(right) << 2 | uint64_t(left) << 3;
  }

  void Queue(uint64_t keys, bool down, uint64_t now_ms) {
    for (uint8_t key = 0; key < kKeys.size(); ++key) {
      if (!(keys >> key & 1)) {
        continue;
      }
      if (key >= kFirstAnalogKey) {
        const auto last = std::find_if(
            changes_.rbegin(), changes_.rend(),
            [key](const Change& change) { return change.key == key; });
        if (last != changes_.rend() && now_ms - last->time_ms < kPassingMs) {
          // Only passing: neither of the two changes happened.
          changes_.erase(std::next(last).base());
          continue;
        }
      }
      changes_.push_back({key, down, now_ms});
    }
  }

  // From what the title knows to what is pressed now.
  void QueueDifference(uint64_t now_ms) {
    changes_.clear();
    Queue(delivered_ & ~live_, false, now_ms);
    Queue(live_ & ~delivered_, true, now_ms);
  }

  // With |changes_| applied, |delivered_| is |live_|.
  uint64_t live_ = 0;
  // The keys whose KEYDOWN the title got, and not yet their KEYUP.
  uint64_t delivered_ = 0;
  std::deque<Change> changes_;
  uint64_t last_read_ms_ = 0;
  std::optional<uint8_t> repeat_key_;
  uint64_t repeat_ms_ = 0;
};

}  // namespace android
}  // namespace hid
}  // namespace xe

#endif  // xendroid_XE_ANDROID_KEYSTROKES_H
