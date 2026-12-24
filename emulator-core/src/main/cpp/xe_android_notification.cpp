// SPDX-License-Identifier: WTFPL

#include "xe_android_notification.h"

#include <algorithm>
#include <deque>
#include <mutex>
#include <utility>

#include "xenia/ui/host_notification.h"

namespace xendroid {

namespace {

constexpr uint32_t kAchievement =
    static_cast<uint32_t>(xe::ui::HostNotificationKind::kAchievement);
constexpr uint32_t kHost =
    static_cast<uint32_t>(xe::ui::HostNotificationKind::kHost);

std::mutex g_mutex;
uint64_t g_next_id = 1;
std::deque<PendingNotification> g_pending;

void Enqueue(const xe::ui::HostNotification& notification) {
  // Some system notifications carry only a number, and there's nothing to show.
  if (notification.title.empty() && notification.text.empty()) {
    return;
  }

  PendingNotification entry;
  entry.kind = static_cast<uint32_t>(notification.kind);
  entry.message = static_cast<uint32_t>(notification.message);
  entry.title = notification.title;
  entry.text = notification.text;
  entry.user_index = notification.user_index;
  entry.position = notification.position;

  std::lock_guard<std::mutex> lock(g_mutex);
  if (entry.kind == kHost) {
    // The emulator's messages describe the present: a newer one makes those
    // still waiting outdated.
    std::erase_if(g_pending, [](const PendingNotification& pending) {
      return pending.kind == kHost;
    });
  } else if (!g_pending.empty() && entry.kind != kAchievement &&
             g_pending.back().kind == entry.kind &&
             g_pending.back().title == entry.title &&
             g_pending.back().text == entry.text) {
    return;
  }
  if (g_pending.size() >= kMaxPendingNotifications) {
    // An achievement is announced only once, so the others go first.
    auto dropped = std::find_if(g_pending.begin(), g_pending.end(),
                                [](const PendingNotification& pending) {
                                  return pending.kind != kAchievement;
                                });
    g_pending.erase(dropped != g_pending.end() ? dropped : g_pending.begin());
  }
  entry.id = g_next_id++;
  g_pending.push_back(std::move(entry));
}

}  // namespace

void InstallNotificationProvider() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_pending.clear();
  }
  xe::ui::SetHostNotificationProvider(&Enqueue);
}

bool TakeNotification(PendingNotification& out_notification) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_pending.empty()) {
    return false;
  }
  out_notification = std::move(g_pending.front());
  g_pending.pop_front();
  return true;
}

}  // namespace xendroid
