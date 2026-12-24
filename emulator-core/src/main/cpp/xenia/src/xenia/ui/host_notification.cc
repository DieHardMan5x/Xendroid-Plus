// SPDX-License-Identifier: WTFPL

#include "xenia/ui/host_notification.h"

#include <mutex>
#include <utility>

namespace xe {
namespace ui {

namespace {

struct ProviderRegistry {
  std::mutex mutex;
  HostNotificationProvider provider;
};

ProviderRegistry& registry() {
  static ProviderRegistry registry;
  return registry;
}

}  // namespace

void SetHostNotificationProvider(HostNotificationProvider provider) {
  auto& reg = registry();
  std::lock_guard<std::mutex> lock(reg.mutex);
  reg.provider = std::move(provider);
}

bool HasHostNotificationProvider() {
  auto& reg = registry();
  std::lock_guard<std::mutex> lock(reg.mutex);
  return static_cast<bool>(reg.provider);
}

bool PostHostNotification(const HostNotification& notification) {
  HostNotificationProvider provider;
  {
    auto& reg = registry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    provider = reg.provider;
  }
  if (!provider) {
    return false;
  }
  provider(notification);
  return true;
}

}  // namespace ui
}  // namespace xe
