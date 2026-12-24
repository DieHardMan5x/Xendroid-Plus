// SPDX-License-Identifier: WTFPL

#ifndef XENIA_UI_HOST_NOTIFICATION_H_
#define XENIA_UI_HOST_NOTIFICATION_H_

#include <cstdint>
#include <functional>
#include <string>

namespace xe {
namespace ui {

// Mirrored in the app: Emulator.GuestNotification.
enum class HostNotificationKind : uint32_t {
  // text is "<gamerscore>G - <name>".
  kAchievement = 0,
  // The game's own words (XNotifyQueueUI).
  kGuest = 1,
  // The emulator's words.
  kHost = 2,
};

// Emulator messages that a front end can translate: the core writes only
// English. Mirrored in the app, so the numbers never change.
enum class HostNotificationMessage : uint32_t {
  kNone = 0,
  kLiveConnected = 1,
  kLiveAvailable = 2,
  kLiveDisconnected = 3,
  kLiveUnavailable = 4,
  kInviteUnsupported = 5,
  kSessionSlotWarning = 6,
  kTitleUpdateMismatch = 7,
  kMigrationFinished = 8,
};

struct HostNotification {
  HostNotificationKind kind = HostNotificationKind::kHost;
  HostNotificationMessage message = HostNotificationMessage::kNone;
  std::string title;
  std::string text;
  uint32_t user_index = 0;
  // Index into notification_position_id_screen_offset.
  uint32_t position = 2;
};

// A front end that draws the notifications itself. On Android the window the
// ImGui drawer measures never gets a size, so nothing it lays out is visible,
// and registering a drawer moves presentation to the UI thread for as long as
// the notification lives.
//
// Must not block: it is called from guest and maintenance threads.
using HostNotificationProvider = std::function<void(const HostNotification&)>;

void SetHostNotificationProvider(HostNotificationProvider provider);
bool HasHostNotificationProvider();

// False = there's no provider, and the caller draws the notification itself.
bool PostHostNotification(const HostNotification& notification);

}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_HOST_NOTIFICATION_H_
