// v0.6.0: the exports a title adds actions to gamercards with (XCustom), as it
// calls them. xam_info.cc is the production one, over a kernel of the test.

#include "v060_kernel_export_host.h"

// These bring in the whole kernel. What xam_info.cc uses of them is below.
#define XENIA_EMULATOR_H_
#define XENIA_KERNEL_XAM_XAM_MODULE_H_
#define XENIA_KERNEL_USER_MODULE_H_
#define XENIA_KERNEL_XBOXKRNL_XBOXKRNL_MODULES_H_
#define XENIA_KERNEL_XBOXKRNL_XBOXKRNL_MEMORY_H_
#define XENIA_KERNEL_XBOXKRNL_XBOXKRNL_THREADING_H_
#define XENIA_UI_WINDOWED_APP_CONTEXT_H_

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "v060_test_guest_memory.h"
#include "v060_test_xam_exports.h"
#include "xenia/kernel/util/xex2_info.h"
#include "xenia/kernel/xam/user_profile.h"
#include "xenia/kernel/xam/xam.h"
#include "xenia/kernel/xconfig.h"
#include "xenia/kernel/xthread.h"

namespace xe {

struct GameInfoDatabase {
  std::string GetTitleName() const { return {}; }
  std::string GetLocalizedString(uint32_t) const { return {}; }
};
class Emulator {
 public:
  uint32_t title_id() const { return 0; }
  const GameInfoDatabase* game_info_database() const { return nullptr; }
  std::filesystem::path last_launch_path() const { return {}; }
  std::function<void(std::string, std::string, uint32_t, std::string)>
  on_launch_new_title() const {
    return {};
  }
  void RelaunchTitle(std::string, std::string, uint32_t, std::vector<uint8_t>,
                     uint32_t = 0) {}
};

namespace kernel {

namespace xam {
class XamModule {
 public:
  struct LoaderData {
    bool launch_data_present = false;
    std::string host_path;
    std::string launch_path;
    uint32_t launch_flags = 0;
    std::vector<uint8_t> launch_data;
  };
  LoaderData& loader_data() { return loader_data_; }

 private:
  LoaderData loader_data_;
};
}  // namespace xam

struct TestTitleInfo {
  std::u16string title_name;
};
struct TestUserTracker {
  std::optional<TestTitleInfo> GetUserTitleInfo(uint64_t, uint32_t) {
    return {};
  }
};
struct TestProfile {
  uint64_t xuid() const { return 0; }
  bool IsParentalControlled() const { return false; }
};
struct TestXamState {
  uint32_t GetOnlineSchemaAddress() { return 0; }
  uint32_t GetIptvNameAddress() { return 0; }
  TestProfile* GetUserProfile(uint32_t) { return nullptr; }
  TestUserTracker* user_tracker() { return nullptr; }
  xam::X_DASH_APP_INFO dash_app_info_ = {};
  uint32_t dash_backstack_nodes_count_ = 0;
  xam::X_DASH_BACKSTACK_DATA dash_backstack_data_[2] = {};
};
struct TestXConfig {
  template <typename T>
  T ReadSetting(uint16_t, uint16_t) {
    return {};
  }
  void ReadSetting(uint16_t, uint16_t, void*) {}
};
struct TestModule {
  uint32_t hmodule_ptr() const { return 0; }
  X_STATUS GetOptHeader(uint32_t, uint32_t*) { return X_STATUS_UNSUCCESSFUL; }
};
struct TestVersion {
  xe::be<uint16_t> build = 0;
  uint32_t GetPackedVersion() const { return 0; }
};
constexpr uint16_t kBaseKernelBuildVersion = 1888;
struct X_TIME_STAMP_BUNDLE {
  uint64_t interrupt_time;
  uint64_t system_time;
};
// The kernel's functions hand out references with a get().
template <typename T>
struct TestReference {
  T* pointer;
  T* get() const { return pointer; }
  T* operator->() const { return pointer; }
};

class KernelState {
 public:
  using CompletionCallback = std::function<X_RESULT(uint32_t&, uint32_t&)>;

  Memory* memory() const { return TestMemory(); }
  Emulator* emulator() { return &emulator_; }
  uint32_t title_id() const { return 0; }
  TestXamState* xam_state() { return &xam_state_; }
  TestXConfig* xconfig() { return &xconfig_; }
  TestVersion* GetKernelVersion() { return &version_; }
  TestModule* GetModule(std::string_view, bool) { return nullptr; }
  TestModule* GetExecutableModule() { return nullptr; }
  uint32_t GetKeTimestampBundle() const { return 0; }
  template <typename T>
  TestReference<T> GetKernelModule(std::string_view) {
    return {&xam_module_};
  }
  void CompleteOverlappedDeferredEx(CompletionCallback, uint32_t) {}
  void TerminateTitle() {}
  void ExitToDashboard() {}

 private:
  Emulator emulator_;
  TestXamState xam_state_;
  TestXConfig xconfig_;
  TestVersion version_;
  xam::XamModule xam_module_;
};

namespace xboxkrnl {
uint32_t xeMmAllocatePhysicalMemoryEx(uint32_t, uint32_t, uint32_t, uint32_t,
                                      uint32_t, uint32_t) {
  return 0;
}
uint32_t KeDelayExecutionThread(uint32_t, uint32_t, uint64_t*, void*) {
  return 0;
}
X_STATUS XexGetModuleHandle(std::string_view, xe::be<uint32_t>*) {
  return X_STATUS_UNSUCCESSFUL;
}
uint32_t ExCreateThread(xe::be<uint32_t>*, uint32_t, xe::be<uint32_t>*,
                        uint32_t, uint32_t, uint32_t, uint32_t) {
  return X_STATUS_UNSUCCESSFUL;
}
uint32_t NtClose(uint32_t) { return 0; }
uint32_t NtResumeThread(uint32_t, uint32_t*) { return 0; }
uint32_t ExTerminateThread(uint32_t) { return 0; }
uint32_t NtWaitForSingleObjectEx(uint32_t, uint32_t, uint32_t, uint64_t*) {
  return 0;
}
}  // namespace xboxkrnl

}  // namespace kernel
}  // namespace xe

#include "xenia/kernel/xam/user_data.cc"
#include "xenia/kernel/xam/user_settings.cc"
#include "xenia/kernel/xam/xam_info.cc"

#if defined(__ANDROID__)
JavaVM* g_jvm = nullptr;
#endif

// What xam_info.cc asks of the rest of the emulator, for the exports no case
// calls.
namespace xe {
uint64_t Clock::QueryGuestSystemTime() { return 0; }
uint32_t Clock::QueryGuestUptimeMillis() { return 0; }
uint64_t Clock::guest_tick_frequency() { return 1; }
std::string path_to_utf8(const std::filesystem::path&) { return {}; }
std::filesystem::path to_path(std::string_view) { return {}; }
namespace threading {
void NanoSleep(int64_t) {}
}  // namespace threading
namespace kernel {
KernelState* kernel_state() {
  static KernelState state;
  return &state;
}
XThread* XThread::GetCurrentFiberThread() { return nullptr; }
XThread* XThread::GetCurrentThread() { return nullptr; }
uint32_t XThread::GetCurrentThreadId() { return 0; }
uint32_t XThread::GetLastError() { return 0; }
void XThread::SetLastError(uint32_t) {}
X_STATUS XThread::Suspend(uint32_t*) { return X_STATUS_SUCCESS; }
namespace xam {
std::optional<std::string_view> GetLiveHiveValue(std::string_view) {
  return {};
}
}  // namespace xam
namespace xboxkrnl {
uint32_t xeRtlNtStatusToDosError(uint32_t status) { return status; }
}  // namespace xboxkrnl
}  // namespace kernel
}  // namespace xe

namespace {

using namespace xe;

// Where the test keeps what it hands to the exports.
constexpr uint32_t kUserIndex = 0x1000;
constexpr uint32_t kActionId = 0x1010;
constexpr uint32_t kXuid = 0x1020;
constexpr uint32_t kPayload = 0x1030;
constexpr uint32_t kPayloadSize = 0x1080;
constexpr uint32_t kActions = 0x1100;

constexpr uint32_t kSuccess = 0;
constexpr uint32_t kAccessDenied = 5;
constexpr uint32_t kInvalidParameter = 0x57;
constexpr uint32_t kNoData = 0xE8;
constexpr uint32_t kNobody = 0xFE;
constexpr uint32_t kFill = 0xCDCDCDCD;

int failures = 0;
#define CHECK(condition)                                                   \
  do {                                                                     \
    if (!(condition)) {                                                    \
      std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition);    \
      ++failures;                                                          \
    }                                                                      \
  } while (0)

// The XUID takes a whole register.
uint32_t SetActions(uint32_t user_index, uint32_t xuid, uint32_t actions,
                    uint32_t count) {
  return CallExport("XCustomSetDynamicActions",
                    {user_index, xuid, actions, count});
}

void TestSetNeedsARegistration() {
  ResetTestMemory();
  CHECK(SetActions(0, 0x1234, kActions, 1) == kAccessDenied);
  CallExport("XCustomRegisterDynamicActions", {});
  // Any user, and as many actions as a gamercard has room for.
  for (const uint32_t user : {0u, 1u, 2u, 3u}) {
    for (const uint32_t count : {1u, 2u, 3u}) {
      CHECK(SetActions(user, 0x1234, kActions, count) == kSuccess);
    }
  }
  CallExport("XCustomUnregisterDynamicActions", {});
  CHECK(SetActions(0, 0x1234, kActions, 3) == kAccessDenied);
}

// The next title starts in the same process, over a new kernel.
void TestTheNextTitleInheritsNothing() {
  CallExport("XCustomRegisterDynamicActions", {});
  CHECK(SetActions(0, 0x1234, kActions, 1) == kSuccess);
  kernel::xam::RegisterInfoExports(nullptr, nullptr);
  CHECK(SetActions(0, 0x1234, kActions, 1) == kAccessDenied);
}

void TestSetRefusesTooManyActions() {
  // Before it looks at anything else.
  for (const bool registered : {false, true}) {
    CallExport(registered ? "XCustomRegisterDynamicActions"
                          : "XCustomUnregisterDynamicActions",
               {});
    for (const uint32_t count : {4u, 0xFFFFu}) {
      CHECK(SetActions(0, 0x1234, kActions, count) == kInvalidParameter);
      CHECK(SetActions(kNobody, 0, 0, count) == kInvalidParameter);
    }
  }
  CallExport("XCustomUnregisterDynamicActions", {});
}

void TestClearingNeedsNoRegistration() {
  CallExport("XCustomUnregisterDynamicActions", {});
  CHECK(SetActions(kNobody, 0x1234, kActions, 1) == kSuccess);
  CHECK(SetActions(0, 0, kActions, 1) == kSuccess);
  CHECK(SetActions(0, 0x1234, 0, 1) == kSuccess);
  CHECK(SetActions(0, 0x1234, kActions, 0) == kSuccess);
}

void TestNoActionIsEverPressed() {
  for (const bool registered : {false, true}) {
    CallExport(registered ? "XCustomRegisterDynamicActions"
                          : "XCustomUnregisterDynamicActions",
               {});
    ResetTestMemory();
    CHECK(CallExport("XCustomGetLastActionPressEx",
                     {kUserIndex, kActionId, kXuid, kPayload, kPayloadSize}) ==
          kNoData);
    CHECK(ReadGuest32(kUserIndex) == 0);
    CHECK(ReadGuest32(kActionId) == 0);
    CHECK(ReadGuest32(kXuid) == 0 && ReadGuest32(kXuid + 4) == 0);
    CHECK(*Guest<xe::be<uint16_t>>(kPayloadSize) == 0);
    // The size is a word, and nothing goes to the payload.
    CHECK(*Guest<uint16_t>(kPayloadSize + 2) == 0xCDCD);
    CHECK(ReadGuest32(kPayload) == kFill);
  }
  CallExport("XCustomUnregisterDynamicActions", {});

  // All of them may be left out, and a size without a payload stays.
  ResetTestMemory();
  CHECK(CallExport("XCustomGetLastActionPressEx", {0, 0, 0, 0, 0}) == kNoData);
  CHECK(CallExport("XCustomGetLastActionPressEx", {0, 0, 0, 0, kPayloadSize}) ==
        kNoData);
  CHECK(ReadGuest32(kPayloadSize) == kFill);
}

void TestNoGamercardIsShown() {
  CallExport("XCustomUnregisterDynamicActions", {});
  ResetTestMemory();
  CHECK(CallExport("XCustomGetCurrentGamercard", {kUserIndex, kXuid}) == 0);
  CHECK(ReadGuest32(kUserIndex) == kFill);
  CHECK(ReadGuest32(kXuid) == 0 && ReadGuest32(kXuid + 4) == 0);

  CallExport("XCustomRegisterDynamicActions", {});
  ResetTestMemory();
  CHECK(CallExport("XCustomGetCurrentGamercard", {kUserIndex, kXuid}) == 0);
  CHECK(ReadGuest32(kUserIndex) == 0);
  CHECK(ReadGuest32(kXuid) == 0 && ReadGuest32(kXuid + 4) == 0);

  // Without one of them it writes to neither.
  ResetTestMemory();
  CHECK(CallExport("XCustomGetCurrentGamercard", {kUserIndex, 0}) == 0);
  CHECK(CallExport("XCustomGetCurrentGamercard", {0, kXuid}) == 0);
  CHECK(ReadGuest32(kUserIndex) == kFill && ReadGuest32(kXuid) == kFill);
  CallExport("XCustomUnregisterDynamicActions", {});
}

}  // namespace

int main() {
  TestSetNeedsARegistration();
  TestTheNextTitleInheritsNothing();
  TestSetRefusesTooManyActions();
  TestClearingNeedsNoRegistration();
  TestNoActionIsEverPressed();
  TestNoGamercardIsShown();
  if (failures) {
    std::fprintf(stderr, "falhas: %d\n", failures);
    return 1;
  }
  std::printf("v060_xam_info_exports_test: PASS\n");
  return 0;
}
