// SPDX-License-Identifier: WTFPL

// The sign-in prompt for a frontend that draws the message boxes itself
// (host_message_box.h) and has no window for xam's SigninUI, as Android's.
// There's no kernel here, so the host tests run this very code
// (v060_host_signin_test.cc).

#ifndef XENIA_UI_HOST_SIGNIN_H_
#define XENIA_UI_HOST_SIGNIN_H_

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "xenia/ui/host_message_box.h"
#include "xenia/ui/host_text_input.h"

namespace xe {
namespace ui {

constexpr uint32_t kHostSigninUserCount = 4;
constexpr uint32_t kHostSigninGamertagLength = 15;

struct HostSigninProfile {
  uint64_t xuid = 0;
  std::string gamertag;
};

// What xam knows when a title asks for a sign-in.
struct HostSigninRequest {
  // The user the title names, or any other value when it names none.
  uint32_t user_index = UINT32_MAX;
  // More than one for a title that needs that many players.
  uint32_t users_needed = 1;
  uint32_t last_used_user = 0;
  std::array<bool, kHostSigninUserCount> connected = {};
  // The XUID, or 0 for nobody.
  std::array<uint64_t, kHostSigninUserCount> signed_in = {};
  std::vector<HostSigninProfile> profiles;
};

// Who is asked for a profile, what they choose from and what a choice does.
class HostSigninPlan {
 public:
  struct Option {
    HostSigninProfile profile;
    // The user that plays with it now, if any.
    std::optional<uint32_t> held_by;
  };

  explicit HostSigninPlan(HostSigninRequest request)
      : request_(std::move(request)), signed_in_(request_.signed_in) {}

  bool HasUserToAsk() const { return FindUserToAsk().has_value(); }

  // Each user is asked at most once.
  std::optional<uint32_t> NextUser() {
    const std::optional<uint32_t> user = FindUserToAsk();
    if (user) {
      asked_[*user] = true;
    }
    return user;
  }

  // The profiles out of the game first; both parts by name, as the app lists
  // them.
  std::vector<Option> Options() const {
    std::vector<Option> options;
    for (const HostSigninProfile& profile : request_.profiles) {
      Option option{profile, std::nullopt};
      for (uint32_t i = 0; i < kHostSigninUserCount; ++i) {
        if (signed_in_[i] == profile.xuid) {
          option.held_by = i;
        }
      }
      options.push_back(std::move(option));
    }
    const auto order = [](const Option& option) {
      std::string name = option.profile.gamertag;
      for (char& c : name) {
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
      }
      return std::make_pair(option.held_by.has_value(), std::move(name));
    };
    std::stable_sort(options.begin(), options.end(),
                     [&order](const Option& a, const Option& b) {
                       return order(a) < order(b);
                     });
    return options;
  }

  void AddProfile(HostSigninProfile profile) {
    request_.profiles.push_back(std::move(profile));
  }

  // A profile plays on one controller at a time: it leaves the one it's on.
  void SignIn(uint32_t user, uint64_t xuid) {
    std::replace(signed_in_.begin(), signed_in_.end(), xuid, uint64_t(0));
    signed_in_[user] = xuid;
  }

  // For when there's no way to ask: the first profile out of the game for each
  // user. Returns the users there was none for.
  std::vector<uint32_t> SignInFirstFree() {
    std::vector<uint32_t> left_out;
    while (const std::optional<uint32_t> user = NextUser()) {
      const std::vector<Option> options = Options();
      if (options.empty() || options.front().held_by) {
        left_out.push_back(*user);
      } else {
        SignIn(*user, options.front().profile.xuid);
      }
    }
    return left_out;
  }

  bool changed() const { return signed_in_ != request_.signed_in; }

  // Everyone who plays, those that were there already included.
  std::map<uint8_t, uint64_t> signed_in() const {
    std::map<uint8_t, uint64_t> users;
    for (uint32_t i = 0; i < kHostSigninUserCount; ++i) {
      if (signed_in_[i]) {
        users[static_cast<uint8_t>(i)] = signed_in_[i];
      }
    }
    return users;
  }

 private:
  std::optional<uint32_t> FindUserToAsk() const {
    // As xam's own dialog: without a name, whoever used a controller last.
    const uint32_t asking = request_.user_index < kHostSigninUserCount
                                ? request_.user_index
                                : request_.last_used_user;
    if (request_.users_needed <= 1) {
      return NeedsProfile(asking) ? std::optional<uint32_t>(asking)
                                  : std::nullopt;
    }
    uint32_t players = 0;
    for (uint32_t i = 0; i < kHostSigninUserCount; ++i) {
      players += request_.connected[i] && signed_in_[i];
    }
    if (players >= request_.users_needed) {
      return std::nullopt;
    }
    for (uint32_t user : {asking, 0u, 1u, 2u, 3u}) {
      if (NeedsProfile(user) && request_.connected[user]) {
        return user;
      }
    }
    return std::nullopt;
  }

  bool NeedsProfile(uint32_t user) const {
    return user < kHostSigninUserCount && !signed_in_[user] && !asked_[user];
  }

  HostSigninRequest request_;
  std::array<uint64_t, kHostSigninUserCount> signed_in_;
  std::array<bool, kHostSigninUserCount> asked_ = {};
};

// In HostMessageBoxRequest::flags and HostTextInputRequest::flags, for the
// frontend to write the prompt in the player's language: the texts below are
// only English. The flags of the titles never have it (xam_ui.cc).
constexpr uint32_t kHostSigninFlag = 1u << 27;
// The rest is of the message box only. "New profile" comes before "Cancel", which
// is always the last button.
constexpr uint32_t kHostSigninNewProfileFlag = 1u << 26;
// The user asked, in the lowest bits, how many of the profiles play on another
// controller (the last ones), and then the user of each of those. SigninPrompt.kt
// reads the same.
constexpr uint32_t kHostSigninHeldCountShift = 2;
constexpr uint32_t kHostSigninHeldByShift = 4;

inline HostMessageBoxRequest MakeHostSigninMessageBox(
    uint32_t user, const std::vector<HostSigninPlan::Option>& options,
    bool can_create) {
  HostMessageBoxRequest request;
  request.title = "Who plays on controller " + std::to_string(user + 1) + "?";
  request.text = "The title asks for a profile here.";
  request.flags = kHostSigninFlag | user;
  uint32_t held = 0;
  for (const HostSigninPlan::Option& option : options) {
    request.buttons.push_back(option.profile.gamertag);
    if (option.held_by) {
      request.flags |= *option.held_by << (kHostSigninHeldByShift + 2 * held++);
    }
  }
  request.flags |= held << kHostSigninHeldCountShift;
  if (can_create) {
    request.flags |= kHostSigninNewProfileFlag;
    request.buttons.push_back("New profile");
  }
  request.buttons.push_back("Cancel");
  return request;
}

// The prompt has a thread of its own: the title's one goes on, as on the
// console, where XamShowSigninUI doesn't wait either, the UI thread keeps
// drawing, and the kernel's dispatch thread keeps completing what the title asks.
class HostSigninPrompt {
 public:
  // What the prompt does to the kernel, never after End() has returned.
  struct Kernel {
    // The title sees xam's UI active, and gets no input, while this is held.
    std::function<std::shared_ptr<void>()> open_ui;
    std::function<bool(const std::string& gamertag)> is_gamertag_valid;
    // Returns the XUID, or 0.
    std::function<uint64_t(const std::string& gamertag)> create_profile;
    // With everyone who plays from now on, not only the new ones.
    std::function<void(const std::map<uint8_t, uint64_t>& users)> sign_in;
    // Called after the UI is released.
    std::function<void()> close_ui;
  };

  // False when there's one already, or after End(). |close_delay| goes from the
  // answer to the end of the UI, which titles wait for.
  static bool Open(HostSigninPlan plan, Kernel kernel,
                   std::chrono::milliseconds close_delay) {
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (state.open || state.ending) {
      return false;
    }
    state.ui = kernel.open_ui();
    state.open = true;
    std::thread(&HostSigninPrompt::Run, std::move(plan), std::move(kernel),
                close_delay)
        .detach();
    return true;
  }

  // A title may ask again after an End().
  static void Allow() {
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.ending = false;
  }

  // The title is going away: closes the prompt without an answer, and waits for
  // it to be done with the kernel. The threads of the title still run, so there's
  // no other prompt until Allow().
  static void End() {
    State& state = GetState();
    std::unique_lock<std::mutex> lock(state.mutex);
    state.ending = true;
    if (!state.open) {
      return;
    }
    state.cond.notify_all();
    // More than once: between two questions there's nothing to cancel yet.
    do {
      lock.unlock();
      CancelHostMessageBox();
      CancelHostTextInput();
      lock.lock();
    } while (!state.cond.wait_for(lock, std::chrono::milliseconds(5),
                                  [&state] { return !state.open; }));
  }

 private:
  struct State {
    std::mutex mutex;
    std::condition_variable cond;
    bool open = false;
    bool ending = false;
    std::shared_ptr<void> ui;
  };

  // Never destroyed: the thread may outlive the static destructors.
  static State& GetState() {
    static State* state = new State;
    return *state;
  }

  static void Run(HostSigninPlan plan, Kernel kernel,
                  std::chrono::milliseconds close_delay) {
    const bool answered = Ask(plan, kernel);
    State& state = GetState();
    {
      std::unique_lock<std::mutex> lock(state.mutex);
      if (answered && !state.ending) {
        if (plan.changed()) {
          kernel.sign_in(plan.signed_in());
        }
        state.cond.wait_for(lock, close_delay,
                            [&state] { return state.ending; });
      }
      state.ui.reset();
      if (answered && !state.ending) {
        kernel.close_ui();
      }
      state.open = false;
    }
    state.cond.notify_all();
  }

  // False when the questions were cancelled, as the title goes away.
  static bool Ask(HostSigninPlan& plan, const Kernel& kernel) {
    while (const std::optional<uint32_t> user = plan.NextUser()) {
      for (bool decided = false; !decided;) {
        const std::vector<HostSigninPlan::Option> options = plan.Options();
        const bool can_create = HasHostTextInputProvider();
        HostMessageBoxResult answer;
        if (!RequestHostMessageBox(
                MakeHostSigninMessageBox(*user, options, can_create), answer)) {
          return false;
        }
        decided = true;
        if (answer.chosen_button < options.size()) {
          plan.SignIn(*user, options[answer.chosen_button].profile.xuid);
        } else if (can_create && answer.chosen_button == options.size()) {
          HostSigninProfile profile;
          if (!CreateProfile(kernel, profile)) {
            return false;
          }
          // Back to the list without one.
          decided = profile.xuid != 0;
          if (decided) {
            plan.SignIn(*user, profile.xuid);
            plan.AddProfile(std::move(profile));
          }
        }
      }
    }
    return true;
  }

  // Leaves the XUID at 0 when the player goes back. False as in Ask.
  static bool CreateProfile(const Kernel& kernel, HostSigninProfile& profile) {
    HostTextInputRequest request;
    request.title = "New profile";
    request.description = "1-15 letters or digits, starting with a letter";
    request.max_length = kHostSigninGamertagLength;
    request.flags = kHostSigninFlag;
    while (true) {
      HostTextInputResult answer;
      if (!RequestHostTextInput(request, answer)) {
        return false;
      }
      if (!answer.accepted) {
        return true;
      }
      // Phone keyboards add a space after a word.
      const size_t begin = answer.text.find_first_not_of(' ');
      profile.gamertag =
          begin == std::string::npos
              ? std::string()
              : answer.text.substr(
                    begin, answer.text.find_last_not_of(' ') - begin + 1);
      if (kernel.is_gamertag_valid(profile.gamertag)) {
        break;
      }
      request.default_text = std::move(answer.text);
    }
    State& state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (state.ending) {
      return false;
    }
    profile.xuid = kernel.create_profile(profile.gamertag);
    return true;
  }
};

}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_HOST_SIGNIN_H_
