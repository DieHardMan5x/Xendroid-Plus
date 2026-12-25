// SPDX-License-Identifier: WTFPL

#ifndef xendroid_XE_ANDROID_NOTIFICATION_H
#define xendroid_XE_ANDROID_NOTIFICATION_H

#include <cstddef>
#include <cstdint>
#include <string>

namespace xendroid {

struct PendingNotification {
  uint64_t id = 0;
  // xe::ui::HostNotificationKind.
  uint32_t kind = 0;
  // xe::ui::HostNotificationMessage.
  uint32_t message = 0;
  std::string title;
  std::string text;
  uint32_t user_index = 0;
  uint32_t position = 0;
};

// More than this many waiting means that something is flooding the screen.
constexpr size_t kMaxPendingNotifications = 8;

// Forgets what the previous session left waiting.
void InstallNotificationProvider();

// Takes the oldest one waiting. Never blocks for longer than a copy.
bool TakeNotification(PendingNotification& out_notification);

}  // namespace xendroid

#endif  // xendroid_XE_ANDROID_NOTIFICATION_H
