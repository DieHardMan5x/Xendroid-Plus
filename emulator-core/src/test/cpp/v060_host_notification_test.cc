// The notifications the core hands to the app (#275): achievements, the game's own and the
// emulator's. Builds ui/host_notification.cc and xe_android_notification.cpp as they ship.

#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "xe_android_notification.h"
#include "xenia/ui/host_notification.h"

using xe::ui::HostNotification;
using xe::ui::HostNotificationKind;
using xe::ui::HostNotificationMessage;
using xe::ui::PostHostNotification;
using xendroid::PendingNotification;
using xendroid::TakeNotification;

static int failures = 0;

#define CHECK(condition)                                              \
  do {                                                                \
    if (!(condition)) {                                               \
      ++failures;                                                     \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
    }                                                                 \
  } while (0)

static HostNotification Achievement(const std::string& text) {
  HostNotification n;
  n.kind = HostNotificationKind::kAchievement;
  n.title = "Achievement unlocked";
  n.text = text;
  n.position = 2;
  return n;
}

static HostNotification Guest(const std::string& text) {
  HostNotification n;
  n.kind = HostNotificationKind::kGuest;
  n.text = text;
  return n;
}

static HostNotification Host(HostNotificationMessage message, const std::string& title) {
  HostNotification n;
  n.kind = HostNotificationKind::kHost;
  n.message = message;
  n.title = title;
  n.text = "Xbox Live";
  return n;
}

static std::vector<std::string> DrainTexts() {
  std::vector<std::string> texts;
  PendingNotification n;
  while (TakeNotification(n)) texts.push_back(n.text);
  return texts;
}

static void WithoutProviderTheCallerDraws() {
  CHECK(!xe::ui::HasHostNotificationProvider());
  CHECK(!PostHostNotification(Achievement("5G - Enemy Dash")));
  PendingNotification n;
  CHECK(!TakeNotification(n));
}

static void KeepsEverythingAndTheOrder() {
  xendroid::InstallNotificationProvider();
  CHECK(xe::ui::HasHostNotificationProvider());
  HostNotification first = Achievement("5G - Enemy Dash");
  first.user_index = 1;
  first.position = 9;
  CHECK(PostHostNotification(first));
  CHECK(PostHostNotification(Achievement("10G - Free to go!")));

  PendingNotification a, b, c;
  CHECK(TakeNotification(a));
  CHECK(TakeNotification(b));
  CHECK(!TakeNotification(c));
  CHECK(a.kind == 0 && a.message == 0);
  CHECK(a.title == "Achievement unlocked");
  CHECK(a.text == "5G - Enemy Dash");
  CHECK(a.user_index == 1 && a.position == 9);
  CHECK(b.text == "10G - Free to go!");
  CHECK(a.id != 0 && b.id > a.id);
}

static void IgnoresTheEmptyOnes() {
  CHECK(PostHostNotification(Guest("")));
  PendingNotification n;
  CHECK(!TakeNotification(n));
}

static void RepeatedGuestTextIsShownOnce() {
  PostHostNotification(Guest("Trainer on"));
  PostHostNotification(Guest("Trainer on"));
  PostHostNotification(Guest("Trainer off"));
  PostHostNotification(Guest("Trainer on"));
  CHECK((DrainTexts() == std::vector<std::string>{"Trainer on", "Trainer off", "Trainer on"}));
  // Two achievements can have the same name and score.
  PostHostNotification(Achievement("5G - Chapter"));
  PostHostNotification(Achievement("5G - Chapter"));
  CHECK(DrainTexts().size() == 2);
}

static void NewestEmulatorMessageReplacesTheWaitingOnes() {
  PostHostNotification(Host(HostNotificationMessage::kLiveDisconnected, "Disconnected"));
  PostHostNotification(Achievement("5G - Enemy Dash"));
  PostHostNotification(Host(HostNotificationMessage::kLiveConnected, "Connected"));
  PendingNotification a, b, c;
  CHECK(TakeNotification(a));
  CHECK(TakeNotification(b));
  CHECK(!TakeNotification(c));
  CHECK(a.text == "5G - Enemy Dash");
  CHECK(b.title == "Connected");
  CHECK(b.kind == 2 && b.message == 1);
}

static void AFloodNeverDropsAnAchievement() {
  PostHostNotification(Achievement("50G - Finished"));
  for (int i = 0; i < 100; ++i) PostHostNotification(Guest("line " + std::to_string(i)));
  const std::vector<std::string> texts = DrainTexts();
  CHECK(texts.size() == xendroid::kMaxPendingNotifications);
  CHECK(!texts.empty() && texts.front() == "50G - Finished");
  CHECK(!texts.empty() && texts.back() == "line 99");

  for (int i = 0; i < 20; ++i) PostHostNotification(Achievement("a" + std::to_string(i)));
  const std::vector<std::string> all = DrainTexts();
  CHECK(all.size() == xendroid::kMaxPendingNotifications);
  CHECK(!all.empty() && all.front() == "a12" && all.back() == "a19");
}

static void ANewSessionStartsEmpty() {
  PostHostNotification(Achievement("5G - Old session"));
  xendroid::InstallNotificationProvider();
  PendingNotification n;
  CHECK(!TakeNotification(n));
}

static void ManyThreadsPostWhileTheAppTakes() {
  constexpr int kThreads = 4, kEach = 500;
  std::vector<std::thread> threads;
  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([t] {
      for (int i = 0; i < kEach; ++i) {
        PostHostNotification(Achievement(std::to_string(t) + ":" + std::to_string(i)));
      }
    });
  }
  uint64_t last_id = 0;
  bool ordered = true;
  auto take_all = [&] {
    PendingNotification n;
    while (TakeNotification(n)) {
      ordered = ordered && n.id > last_id && !n.text.empty();
      last_id = n.id;
    }
  };
  for (int i = 0; i < 2000; ++i) take_all();
  for (auto& thread : threads) thread.join();
  take_all();
  CHECK(ordered);
  CHECK(last_id >= uint64_t(kThreads * kEach));
}

int main() {
  WithoutProviderTheCallerDraws();
  KeepsEverythingAndTheOrder();
  IgnoresTheEmptyOnes();
  RepeatedGuestTextIsShownOnce();
  NewestEmulatorMessageReplacesTheWaitingOnes();
  AFloodNeverDropsAnAchievement();
  ANewSessionStartsEmpty();
  ManyThreadsPostWhileTheAppTakes();
  xe::ui::SetHostNotificationProvider(nullptr);
  CHECK(!PostHostNotification(Achievement("after")));
  if (failures) return 1;
  std::printf("v060 host notification: OK\n");
  return 0;
}
