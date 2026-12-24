// The sign-in prompt of Android (#281): who is asked, what each answer does, and
// the prompt with real threads through the message box and text providers that the
// app answers from Kotlin. The test plays the app and the kernel.
//
// A title that asked for a sign-in for the second controller got back the first
// one's again, and asked for ever.

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "xe_android_message_box.h"
#include "xe_android_text_input.h"
#include "xenia/ui/host_signin.h"

namespace {

using namespace std::chrono_literals;
using xe::ui::HostSigninPlan;
using xe::ui::HostSigninPrompt;
using xe::ui::HostSigninRequest;

#define CHECK(cond)                                                     \
  do {                                                                  \
    if (!(cond)) {                                                      \
      std::fprintf(stderr, "v060_host_signin_test failed (%s:%d): %s\n", \
                   __FILE__, __LINE__, #cond);                          \
      std::_Exit(1);                                                    \
    }                                                                   \
  } while (false)

// A deadlock has to fail the test, not hang it.
class Watchdog {
 public:
  explicit Watchdog(const char* what)
      : thread_([this, what] {
          std::unique_lock<std::mutex> lock(mutex_);
          if (!cond_.wait_for(lock, 20s, [this] { return done_; })) {
            std::fprintf(stderr, "v060_host_signin_test: stuck in %s\n", what);
            std::_Exit(1);
          }
        }) {}
  ~Watchdog() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      done_ = true;
    }
    cond_.notify_all();
    thread_.join();
  }

 private:
  std::mutex mutex_;
  std::condition_variable cond_;
  bool done_ = false;
  std::thread thread_;
};

constexpr uint64_t kAna = 0xE0000000000000A1;
constexpr uint64_t kBia = 0xE0000000000000B2;
constexpr uint64_t kCaio = 0xE0000000000000C3;
constexpr uint32_t kNobodyNamed = 0xFF;  // XUserIndexAny

using Users = std::map<uint8_t, uint64_t>;

// Three profiles, the first controller playing as Ana, and the second one,
// connected, being the one that asks.
HostSigninRequest SecondControllerAsks() {
  HostSigninRequest request;
  request.user_index = kNobodyNamed;
  request.users_needed = 1;
  request.last_used_user = 1;
  request.connected = {true, true, false, false};
  request.signed_in = {kAna, 0, 0, 0};
  // By XUID, as the kernel has them, not by name.
  request.profiles = {{kAna, "Ana"}, {kCaio, "caio"}, {kBia, "Bia"}};
  return request;
}

std::vector<std::string> Names(const HostSigninPlan& plan) {
  std::vector<std::string> names;
  for (const auto& option : plan.Options()) {
    names.push_back(option.profile.gamertag +
                    (option.held_by ? "@" + std::to_string(*option.held_by)
                                    : std::string()));
  }
  return names;
}

void TestWhoIsAsked() {
  // The controller that was used last, which has no profile.
  {
    HostSigninPlan plan(SecondControllerAsks());
    CHECK(plan.HasUserToAsk());
    CHECK(plan.NextUser() == 1u);
    CHECK(Names(plan) == (std::vector<std::string>{"Bia", "caio", "Ana@0"}));
    plan.SignIn(1, kBia);
    CHECK(plan.changed());
    CHECK(plan.signed_in() == (Users{{0, kAna}, {1, kBia}}));
    CHECK(!plan.NextUser());
  }
  // The user the title names, before the one used last.
  {
    HostSigninRequest request = SecondControllerAsks();
    request.user_index = 2;
    HostSigninPlan plan(std::move(request));
    CHECK(plan.NextUser() == 2u);
    CHECK(!plan.NextUser());
  }
  // One that has a profile isn't asked: the title only gets its notifications.
  for (uint32_t named : {0u, kNobodyNamed}) {
    HostSigninRequest request = SecondControllerAsks();
    request.user_index = named;
    request.last_used_user = 0;
    HostSigninPlan plan(std::move(request));
    CHECK(!plan.HasUserToAsk());
    CHECK(!plan.NextUser());
    CHECK(!plan.changed());
    CHECK(plan.signed_in() == (Users{{0, kAna}}));
  }
  // A profile in the game comes from the other controller to this one.
  {
    HostSigninPlan plan(SecondControllerAsks());
    CHECK(plan.NextUser() == 1u);
    plan.SignIn(1, kAna);
    CHECK(plan.signed_in() == (Users{{1, kAna}}));
    // One player was asked for, and there's one: the first isn't asked back.
    CHECK(!plan.NextUser());
  }
  // One who cancels isn't asked again.
  {
    HostSigninPlan plan(SecondControllerAsks());
    CHECK(plan.NextUser() == 1u);
    CHECK(!plan.NextUser());
    CHECK(!plan.changed());
  }
}

void TestSeveralPlayers() {
  HostSigninRequest request = SecondControllerAsks();
  request.users_needed = 2;
  request.last_used_user = 0;
  request.connected = {true, true, true, false};
  // Whoever is signed in stays, and one more is enough.
  {
    HostSigninPlan plan(request);
    CHECK(plan.NextUser() == 1u);
    plan.SignIn(1, kBia);
    CHECK(!plan.NextUser());
    CHECK(plan.signed_in() == (Users{{0, kAna}, {1, kBia}}));
  }
  // The second doesn't play: the third is asked.
  {
    HostSigninPlan plan(request);
    CHECK(plan.NextUser() == 1u);
    CHECK(plan.NextUser() == 2u);
    CHECK(!plan.NextUser());
  }
  // The one that asks goes first.
  {
    HostSigninRequest third = request;
    third.last_used_user = 2;
    HostSigninPlan plan(std::move(third));
    CHECK(plan.NextUser() == 2u);
    CHECK(plan.NextUser() == 1u);
  }
  // Four: the connected ones, and not the empty fourth slot.
  {
    HostSigninRequest four = request;
    four.users_needed = 4;
    HostSigninPlan plan(std::move(four));
    CHECK(plan.NextUser() == 1u);
    plan.SignIn(1, kBia);
    CHECK(plan.NextUser() == 2u);
    plan.SignIn(2, kCaio);
    CHECK(!plan.NextUser());
  }
  // The second takes the first one's profile: the first is asked for another,
  // once.
  {
    HostSigninPlan plan(request);
    CHECK(plan.NextUser() == 1u);
    plan.SignIn(1, kAna);
    CHECK(plan.NextUser() == 0u);
    plan.SignIn(0, kBia);
    CHECK(!plan.NextUser());
    CHECK(plan.signed_in() == (Users{{0, kBia}, {1, kAna}}));
  }
  // A profile left on a controller that isn't there doesn't count as a player.
  {
    HostSigninRequest gone = request;
    gone.signed_in = {kAna, 0, 0, kCaio};
    HostSigninPlan plan(std::move(gone));
    CHECK(plan.NextUser() == 1u);
  }
}

void TestNobodyToAsk() {
  {
    HostSigninPlan plan(SecondControllerAsks());
    CHECK(plan.SignInFirstFree().empty());
    CHECK(plan.signed_in() == (Users{{0, kAna}, {1, kBia}}));
  }
  // No profile left: nothing changes, and the caller logs who is left out.
  {
    HostSigninRequest request = SecondControllerAsks();
    request.profiles = {{kAna, "Ana"}};
    HostSigninPlan plan(std::move(request));
    CHECK(plan.SignInFirstFree() == std::vector<uint32_t>{1});
    CHECK(!plan.changed());
    CHECK(plan.signed_in() == (Users{{0, kAna}}));
  }
  {
    HostSigninRequest request = SecondControllerAsks();
    request.profiles.clear();
    HostSigninPlan plan(std::move(request));
    CHECK(plan.SignInFirstFree() == std::vector<uint32_t>{1});
  }
}

// The kernel as the prompt sees it: what it does to it, in order.
struct Kernel {
  std::mutex mutex;
  std::condition_variable cond;
  std::vector<std::string> events;
  bool ui_active = false;

  // As the core does when it starts a title.
  Kernel() { HostSigninPrompt::Allow(); }

  void Add(std::string event) {
    std::lock_guard<std::mutex> lock(mutex);
    events.push_back(std::move(event));
    cond.notify_all();
  }
  std::vector<std::string> Events() {
    std::lock_guard<std::mutex> lock(mutex);
    return events;
  }
  bool UiActive() {
    std::lock_guard<std::mutex> lock(mutex);
    return ui_active;
  }
  void WaitFor(const std::string& event) {
    std::unique_lock<std::mutex> lock(mutex);
    CHECK(cond.wait_for(lock, 10s, [&] {
      return std::find(events.begin(), events.end(), event) != events.end();
    }));
  }

  bool Open(HostSigninRequest request, std::chrono::milliseconds delay = 20ms) {
    HostSigninPrompt::Kernel calls;
    calls.open_ui = [this]() -> std::shared_ptr<void> {
      {
        std::lock_guard<std::mutex> lock(mutex);
        CHECK(!ui_active);
        ui_active = true;
      }
      Add("ui true");
      return std::shared_ptr<void>(this, [this](void*) {
        std::lock_guard<std::mutex> lock(mutex);
        ui_active = false;
      });
    };
    calls.is_gamertag_valid = [](const std::string& gamertag) {
      return !gamertag.empty() && gamertag.size() <= 15 &&
             gamertag.find('!') == std::string::npos &&
             gamertag.front() != ' ' && gamertag.back() != ' ';
    };
    calls.create_profile = [this](const std::string& gamertag) -> uint64_t {
      Add("create " + gamertag);
      return gamertag == "disk full" ? 0 : kNew;
    };
    calls.sign_in = [this](const Users& users) {
      std::string event = "sign in";
      for (const auto& [user, xuid] : users) {
        char text[32];
        std::snprintf(text, sizeof(text), " %u:%02X", unsigned(user),
                      unsigned(xuid & 0xFF));
        event += text;
      }
      // The title still sees the UI up when it hears of the sign-in.
      CHECK(UiActive());
      Add(event);
    };
    calls.close_ui = [this] {
      // Before: a title that hears it and asks again must not be refused.
      CHECK(!UiActive());
      Add("ui false");
    };
    return HostSigninPrompt::Open(HostSigninPlan(std::move(request)),
                                  std::move(calls), delay);
  }

  static constexpr uint64_t kNew = 0xE0000000000000D4;
};

// The app's polling loop, until the core asks something.
xendroid::PendingMessageBox NextBox() {
  xendroid::PendingMessageBox box;
  for (int i = 0; i < 5000; ++i) {
    if (xendroid::PeekMessageBoxRequest(box)) {
      return box;
    }
    std::this_thread::sleep_for(1ms);
  }
  CHECK(!"no message box");
  return box;
}
xendroid::PendingTextInput NextText() {
  xendroid::PendingTextInput text;
  for (int i = 0; i < 5000; ++i) {
    if (xendroid::PeekTextInputRequest(text)) {
      return text;
    }
    std::this_thread::sleep_for(1ms);
  }
  CHECK(!"no text request");
  return text;
}

void TestPrompt() {
  Watchdog watchdog("the prompt");
  Kernel kernel;
  // The title's thread doesn't wait for the player.
  CHECK(kernel.Open(SecondControllerAsks()));
  const auto box = NextBox();
  CHECK(box.title == "Who plays on controller 2?");
  CHECK(box.buttons ==
        (std::vector<std::string>{"Bia", "caio", "Ana", "New profile",
                                  "Cancel"}));
  CHECK(box.active_button == 0);
  // What the app reads the prompt from (SigninPromptTest.kt has the same number):
  // asked user 1, one profile on another controller, that of user 0, and "New
  // profile".
  CHECK(box.flags == 0x0C000005u);
  CHECK(kernel.Events() == std::vector<std::string>{"ui true"});
  CHECK(kernel.UiActive());
  // One at a time.
  CHECK(!kernel.Open(SecondControllerAsks()));

  xendroid::SubmitMessageBox(box.id, 1);
  kernel.WaitFor("ui false");
  CHECK(kernel.Events() == (std::vector<std::string>{
                               "ui true", "sign in 0:A1 1:C3", "ui false"}));
  // And another one after it.
  CHECK(kernel.Open(SecondControllerAsks()));
  // "Cancel" signs nobody in, and the title hears that the UI closed.
  xendroid::SubmitMessageBox(NextBox().id, 4);
  while (kernel.Events().size() < 5) {
    std::this_thread::sleep_for(1ms);
  }
  CHECK(kernel.Events() ==
        (std::vector<std::string>{"ui true", "sign in 0:A1 1:C3", "ui false",
                                  "ui true", "ui false"}));
  HostSigninPrompt::End();
}

void TestNewProfile() {
  Watchdog watchdog("a new profile");
  Kernel kernel;
  CHECK(kernel.Open(SecondControllerAsks()));
  xendroid::SubmitMessageBox(NextBox().id, 3);
  // Back from the keyboard: the list again.
  xendroid::SubmitTextInput(NextText().id, false, "");
  xendroid::SubmitMessageBox(NextBox().id, 3);
  auto text = NextText();
  CHECK(text.max_length == 15);
  CHECK((text.flags & xe::ui::kHostSigninFlag) != 0);
  CHECK(text.default_text.empty());
  // A name xam wouldn't take: asked again, with it there to correct.
  xendroid::SubmitTextInput(text.id, true, "Dani!");
  text = NextText();
  CHECK(text.default_text == "Dani!");
  // The phone's keyboards leave a space after a word.
  xendroid::SubmitTextInput(text.id, true, " Dani ");
  kernel.WaitFor("ui false");
  CHECK(kernel.Events() ==
        (std::vector<std::string>{"ui true", "create Dani",
                                  "sign in 0:A1 1:D4", "ui false"}));

  // It couldn't be written: the list again, and nobody signs in on its own.
  Kernel full;
  CHECK(full.Open(SecondControllerAsks()));
  xendroid::SubmitMessageBox(NextBox().id, 3);
  xendroid::SubmitTextInput(NextText().id, true, "disk full");
  xendroid::SubmitMessageBox(NextBox().id, 4);
  full.WaitFor("ui false");
  CHECK(full.Events() == (std::vector<std::string>{
                             "ui true", "create disk full", "ui false"}));
  HostSigninPrompt::End();
}

void TestSeveralPrompts() {
  Watchdog watchdog("several players");
  Kernel kernel;
  HostSigninRequest request = SecondControllerAsks();
  request.users_needed = 4;
  request.connected = {true, true, true, false};
  CHECK(kernel.Open(std::move(request)));
  auto box = NextBox();
  CHECK(box.title == "Who plays on controller 2?");
  xendroid::SubmitMessageBox(box.id, 0);
  box = NextBox();
  CHECK(box.title == "Who plays on controller 3?");
  CHECK(box.buttons ==
        (std::vector<std::string>{"caio", "Ana", "Bia", "New profile",
                                  "Cancel"}));
  // User 2 is asked, and users 0 and 1 have the last two.
  CHECK(box.flags == 0x0C00004Au);
  xendroid::SubmitMessageBox(box.id, 0);
  kernel.WaitFor("ui false");
  // The title hears of all of them at once.
  CHECK(kernel.Events() ==
        (std::vector<std::string>{"ui true", "sign in 0:A1 1:B2 2:C3",
                                  "ui false"}));
  HostSigninPrompt::End();
}

void TestTitleGone() {
  // The prompt is open when the title relaunches: the kernel cancels the message
  // boxes, and ends the prompt before it goes away itself.
  {
    Watchdog watchdog("a title that goes away with the prompt open");
    Kernel kernel;
    CHECK(kernel.Open(SecondControllerAsks()));
    NextBox();
    xe::ui::CancelHostMessageBox();
    HostSigninPrompt::End();
    CHECK(!kernel.UiActive());
    CHECK(kernel.Events() == std::vector<std::string>{"ui true"});
    xendroid::PendingMessageBox box;
    CHECK(!xendroid::PeekMessageBoxRequest(box));
  }
  // It ends on its own too, whatever it's waiting for.
  for (int step = 0; step < 2; ++step) {
    Watchdog watchdog("the end of a prompt that waits");
    Kernel kernel;
    CHECK(kernel.Open(SecondControllerAsks()));
    const auto box = NextBox();
    if (step) {
      xendroid::SubmitMessageBox(box.id, 3);
      NextText();
    }
    HostSigninPrompt::End();
    CHECK(!kernel.UiActive());
    CHECK(kernel.Events() == std::vector<std::string>{"ui true"});
  }
  // At any point between two questions, when there's nothing to cancel yet.
  for (int round = 0; round < 200; ++round) {
    Watchdog watchdog("the end of a prompt between two questions");
    Kernel kernel;
    CHECK(kernel.Open(SecondControllerAsks()));
    xendroid::SubmitMessageBox(NextBox().id, 3);
    if (round % 2) {
      std::this_thread::sleep_for(std::chrono::microseconds(round));
    }
    HostSigninPrompt::End();
    CHECK(!kernel.UiActive());
    CHECK(kernel.Events() == std::vector<std::string>{"ui true"});
    xendroid::PendingTextInput text;
    CHECK(!xendroid::PeekTextInputRequest(text));
  }
  // The player has answered, and the title goes before it hears that the UI
  // closed: a kernel that isn't there gets no notification.
  {
    Watchdog watchdog("the end of a prompt that closes");
    Kernel kernel;
    CHECK(kernel.Open(SecondControllerAsks(), 1h));
    xendroid::SubmitMessageBox(NextBox().id, 0);
    kernel.WaitFor("sign in 0:A1 1:B2");
    HostSigninPrompt::End();
    CHECK(!kernel.UiActive());
    CHECK(kernel.Events() ==
          (std::vector<std::string>{"ui true", "sign in 0:A1 1:B2"}));
  }
  // Its threads still run for a while, and can't open another one.
  {
    Kernel kernel;
    HostSigninPrompt::End();
    CHECK(!kernel.Open(SecondControllerAsks()));
    CHECK(kernel.Events().empty());
  }
  // The next title has its prompt.
  {
    Watchdog watchdog("the next title");
    Kernel kernel;
    CHECK(kernel.Open(SecondControllerAsks()));
    xendroid::SubmitMessageBox(NextBox().id, 0);
    kernel.WaitFor("ui false");
    HostSigninPrompt::End();
  }
}

void TestNoKeyboard() {
  Watchdog watchdog("no keyboard");
  xe::ui::SetHostTextInputProvider(nullptr, nullptr);
  Kernel kernel;
  CHECK(kernel.Open(SecondControllerAsks()));
  // Nothing to type the name with.
  const auto box = NextBox();
  CHECK(box.buttons ==
        (std::vector<std::string>{"Bia", "caio", "Ana", "Cancel"}));
  CHECK(box.flags == 0x08000005u);
  xendroid::SubmitMessageBox(box.id, 3);
  kernel.WaitFor("ui false");
  CHECK(kernel.Events() == (std::vector<std::string>{"ui true", "ui false"}));
  HostSigninPrompt::End();
  xendroid::InstallTextInputProvider();
}

}  // namespace

int main() {
  TestWhoIsAsked();
  TestSeveralPlayers();
  TestNobodyToAsk();
  xendroid::InstallMessageBoxProvider();
  xendroid::InstallTextInputProvider();
  TestPrompt();
  TestNewProfile();
  TestSeveralPrompts();
  TestTitleGone();
  TestNoKeyboard();
  std::printf("v060_host_signin_test: OK\n");
  return 0;
}
