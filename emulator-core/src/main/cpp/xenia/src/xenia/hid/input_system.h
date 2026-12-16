/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_HID_INPUT_SYSTEM_H_
#define XENIA_HID_INPUT_SYSTEM_H_

#include <array>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#if !defined(XENIA_HID_INPUT_SYSTEM_PURE_LATCH_ONLY)
#include "xenia/base/cvar.h"
#include "xenia/base/mutex.h"
#include "xenia/hid/input.h"
#include "xenia/hid/input_driver.h"
#include "xenia/hid/portal/portal.h"
#include "xenia/xbox.h"

DECLARE_bool(input_press_latch);
#endif

namespace xe {
namespace hid {

// Digital button press latch (inspired by ARMSX2 82437fc69):
// Retains rapid digital button presses that occur and release between two
// guest XInputGetState polls (common at 20-30 FPS on touch/gamepad) so quick
// taps are not swallowed. Each latched press is delivered to at most ONE guest
// read and expires automatically after kDefaultMaxTtlNs (100 ms) so taps made
// while paused never stick or fire late when resuming.
class DigitalButtonPressLatch {
 public:
  // All 15 valid Xbox 360 digital gamepad buttons (D-Pad, Start, Back,
  // L/R Thumb, L/R Shoulder, Guide, A/B/X/Y; excludes reserved bit 0x0800).
  static constexpr uint16_t kLatchableButtonMask = 0xF7FFu;
  static constexpr uint64_t kDefaultMaxTtlNs = 100ULL * 1000ULL * 1000ULL;

  void Reset() noexcept {
    live_mask_ = 0;
    latched_mask_ = 0;
    press_timestamp_ns_.fill(0);
  }

  // Records a digital button state transition at monotonic timestamp now_ns.
  // Only rising edges (0 -> 1) arm the latch so OS key-repeat events while a
  // button is already held never re-arm it after the guest has observed it.
  void OnButtonState(uint16_t button_bit, bool pressed,
                     uint64_t now_ns) noexcept {
    const uint16_t masked = static_cast<uint16_t>(button_bit & kLatchableButtonMask);
    if (masked == 0) {
      return;
    }
    if (pressed) {
      const uint16_t rising = static_cast<uint16_t>(masked & ~live_mask_);
      live_mask_ = static_cast<uint16_t>(live_mask_ | masked);
      if (rising != 0) {
        latched_mask_ = static_cast<uint16_t>(latched_mask_ | rising);
        for (size_t i = 0; i < 16; ++i) {
          if (rising & (uint16_t(1u) << i)) {
            press_timestamp_ns_[i] = now_ns;
          }
        }
      }
    } else {
      live_mask_ = static_cast<uint16_t>(live_mask_ & ~masked);
    }
  }

  // Convenience overload accepting a full 16-bit live digital button mask.
  void OnButtonsMask(uint16_t new_live_mask, uint64_t now_ns) noexcept {
    const uint16_t masked =
        static_cast<uint16_t>(new_live_mask & kLatchableButtonMask);
    const uint16_t rising = static_cast<uint16_t>(masked & ~live_mask_);
    live_mask_ = masked;
    if (rising != 0) {
      latched_mask_ = static_cast<uint16_t>(latched_mask_ | rising);
      for (size_t i = 0; i < 16; ++i) {
        if (rising & (uint16_t(1u) << i)) {
          press_timestamp_ns_[i] = now_ns;
        }
      }
    }
  }

  // Consumes latched presses for one guest poll at monotonic time now_ns.
  // Any latched button pressed within max_ttl_ns is OR'd into live_buttons;
  // all latched bits are cleared immediately (1-read window).
  uint16_t ConsumeForPoll(uint16_t live_buttons, uint64_t now_ns,
                          uint64_t max_ttl_ns = kDefaultMaxTtlNs) noexcept {
    uint16_t valid_latched = 0;
    const uint16_t pending = latched_mask_;
    if (pending != 0) {
      for (size_t i = 0; i < 16; ++i) {
        const uint16_t bit = static_cast<uint16_t>(uint16_t(1u) << i);
        if ((pending & bit) == 0) {
          continue;
        }
        const uint64_t press_ns = press_timestamp_ns_[i];
        if (now_ns >= press_ns && (now_ns - press_ns) <= max_ttl_ns) {
          valid_latched = static_cast<uint16_t>(valid_latched | bit);
        }
      }
      latched_mask_ = 0;
    }
    return static_cast<uint16_t>(live_buttons | valid_latched);
  }

  void ClearLatched(uint16_t mask = 0xFFFFu) noexcept {
    latched_mask_ = static_cast<uint16_t>(latched_mask_ & ~mask);
  }

  uint16_t live_mask() const noexcept { return live_mask_; }
  uint16_t latched_mask() const noexcept { return latched_mask_; }

 private:
  uint16_t live_mask_ = 0;
  uint16_t latched_mask_ = 0;
  std::array<uint64_t, 16> press_timestamp_ns_{};
};

}  // namespace hid
}  // namespace xe

#if !defined(XENIA_HID_INPUT_SYSTEM_PURE_LATCH_ONLY)

namespace xe {
namespace ui {
class Window;
}  // namespace ui
}  // namespace xe

namespace xe {
namespace hid {

class InputSystem {
 public:
  explicit InputSystem(xe::ui::Window* window);
  ~InputSystem();

  xe::ui::Window* window() const { return window_; }

  X_STATUS Setup();

  void AddDriver(std::unique_ptr<InputDriver> driver);
  void ClearDrivers() { drivers_.clear(); }
  size_t driver_count() const { return drivers_.size(); }
#if XE_PLATFORM_xendroid
  // XenDroid: the JNI input bridge (xendroid_emu.cpp) needs the raw driver
  // pointer to forward Android motion/key events. Guarded so edge desktop stays
  // byte-identical (replaces an earlier accidental blanket `public:` that flipped
  // the whole trailing member section public on all platforms).
  InputDriver* driver(size_t index) const { return drivers_[index].get(); }
#endif

  X_RESULT GetCapabilities(uint32_t user_index, uint32_t flags,
                           X_INPUT_CAPABILITIES* out_caps);
  // ui_active here and in GetKeystroke holds the input for UI outside the input
  // blockers, such as xam's.
  X_RESULT GetState(uint32_t user_index, uint32_t flags,
                    X_INPUT_STATE* out_state, bool ui_active = false);
  // GetState variant for UI that bypasses the input blocker
  X_RESULT GetStateForUI(uint32_t user_index, uint32_t flags,
                         X_INPUT_STATE* out_state);
  X_RESULT SetState(uint32_t user_index, X_INPUT_VIBRATION* vibration);
  X_RESULT GetKeystroke(uint32_t user_index, uint32_t flags,
                        X_INPUT_KEYSTROKE* out_keystroke,
                        bool ui_active = false);

  // Block/unblock input to the game (for UI dialogs)
  void AddUIInputBlocker();
  void RemoveUIInputBlocker();
  bool IsUIInputBlocked() const { return ui_input_blockers_.load() > 0; }

  bool GetVibrationCvar();
  void ToggleVibration();

  const std::bitset<XUserMaxUserCount> GetConnectedSlots() const {
    return connected_slots;
  }

  uint32_t GetLastUsedSlot() const { return last_used_slot; }

  Portal* GetPortal() { return portal_.get(); }

  std::unique_lock<xe_unlikely_mutex> lock();

  // Which device currently feeds a guest controller slot.
  struct SlotBinding {
    InputDriver* driver = nullptr;  // null = empty or detached
    uint8_t driver_slot = 0;
    // Retained while detached so the same device reattaches to this slot.
    std::string stable_id;
    // Cached at bind time; UI uses it for the bound state only.
    std::string display_name;
    // 0 = report whatever the driver detected (e.g. SDL's XInput subtype
    // translation); non-zero = force this XINPUT_DEVSUBTYPE_* value when the
    // guest reads capabilities.
    uint8_t subtype_override = 0;
  };

  // One enumerated device + its current binding state.
  struct EnumeratedDevice {
    InputDriver* driver;
    InputDeviceInfo info;
    int bound_slot;  // -1 if not bound
  };

  std::vector<EnumeratedDevice> EnumerateDevices();
  void BindSlot(uint32_t guest_slot, InputDriver* driver, uint8_t driver_slot,
                std::string stable_id, std::string display_name);
  void UnbindSlot(uint32_t guest_slot);
  // Pass subtype = 0 to clear the override and use the device's detected type.
  void SetSlotSubtypeOverride(uint32_t guest_slot, uint8_t subtype);
  const SlotBinding& GetSlotBinding(uint32_t guest_slot) const {
    return slot_bindings_[guest_slot];
  }

  // Serializes slot bindings for --slot_bindings_passthrough=; empty when
  // nothing to forward. Format documented at the definition.
  std::string SerializeSlotBindingsForPassthrough() const;

  // Invoked whenever the binding table changes — explicit bind/unbind, or
  // ReconcileBindings demoting/auto-binding due to hotplug. Fires on the
  // calling thread with lock_ held, so subscribers must defer any work that
  // re-enters InputSystem (CallInUIThreadDeferred — never sync, since lock_
  // is a non-recursive spinlock).
  using BindingsChangedCallback = std::function<void()>;
  void SetBindingsChangedCallback(BindingsChangedCallback cb) {
    bindings_changed_cb_ = std::move(cb);
  }

  // Drivers call this after a hotplug add/remove; schedules ReconcileBindings
  // to run on the UI thread (which takes lock_) so the SDL event thread can
  // post the notification without holding any of our locks.
  void NotifyDevicesChanged();

 private:
  typedef std::pair<uint16_t, uint16_t> joystick_value;

  const std::string controller_slot_state_change_message[2] = {
      "Controller disconnected from slot {}.",
      "New controller connected to slot {}."};

  void UpdateUsedSlot(InputDriver* driver, uint8_t slot, bool connected);
  void AdjustDeadzoneLevels(const uint8_t slot, X_INPUT_GAMEPAD* gamepad);
  X_INPUT_VIBRATION ModifyVibrationLevel(X_INPUT_VIBRATION* vibration);

  // Detach gone devices, reattach by stable_id, auto-bind new devices to the
  // first empty guest slot. Cheap; safe to call from the polling path.
  void ReconcileBindings();

  // Seeds slot_bindings_ as detached entries from the passthrough cvar;
  // ReconcileBindings reattaches them by stable_id as devices appear.
  void LoadSlotBindingsFromPassthrough();

  xe::ui::Window* window_ = nullptr;

  std::vector<std::unique_ptr<InputDriver>> drivers_;

  std::unique_ptr<Portal> portal_;

  std::bitset<XUserMaxUserCount> connected_slots = {};
  std::array<SlotBinding, XUserMaxUserCount> slot_bindings_{};
  // True while a NotifyDevicesChanged() reconcile is pending on the UI
  // thread; coalesces bursts of hotplug events into a single reconcile.
  std::atomic<bool> reconcile_pending_{false};
  // Devices the user has explicitly unbound this session; suppresses
  // re-auto-binding by ReconcileBindings until BindSlot or app restart.
  std::set<std::string> dismissed_ids_;

  BindingsChangedCallback bindings_changed_cb_;
  std::array<std::pair<joystick_value, joystick_value>, XUserMaxUserCount>
      controllers_max_joystick_value = {};
  uint32_t last_used_slot = 0;

  xe_unlikely_mutex lock_;

  // Reference count for UI elements blocking game input
  std::atomic<int> ui_input_blockers_{0};
  // Times blocking started or ended, added to packet numbers so a game sees a
  // new state at both edges. Bumped after the count changes so the last read
  // of each phase has a new number.
  std::atomic<uint32_t> ui_input_blocking_edges_{0};

  // Buttons that should be masked from game input until released (per slot).
  // This prevents button presses used to close UI dialogs from being
  // seen by the game immediately after the dialog closes.
  std::array<uint16_t, XUserMaxUserCount> consumed_buttons_{};
};

}  // namespace hid
}  // namespace xe

#endif  // !defined(XENIA_HID_INPUT_SYSTEM_PURE_LATCH_ONLY)

#endif  // XENIA_HID_INPUT_SYSTEM_H_
