// v0.6.0: exports of xam_net.cc as a title calls them: XHttp's startup and the
// tokens of XAuth. The file is the production one, over a kernel of the test.

#include "v060_kernel_export_host.h"

// These bring in the whole kernel. What xam_net.cc uses of them is below.
#define XENIA_EMULATOR_H_
#define XENIA_KERNEL_XLIVEAPI_H_
#define XENIA_KERNEL_NET_NAT_TRAVERSAL_H_
#define XENIA_KERNEL_XAM_XAM_MODULE_H_
#define XENIA_KERNEL_XBOXKRNL_XBOXKRNL_MODULES_H_
#define XENIA_KERNEL_XBOXKRNL_XBOXKRNL_THREADING_H_
#define XENIA_KERNEL_XEVENT_H_

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "v060_test_guest_memory.h"
#include "v060_test_xam_exports.h"
#include "xenia/kernel/guest_scheduler.h"
#include "xenia/kernel/util/net_utils.h"
#include "xenia/kernel/xam/content_manager.h"
#include "xenia/kernel/xam/user_profile.h"
#include "xenia/kernel/xam/xnet_block_tracker.h"
#include "xenia/kernel/xam/xnet_startup_params.h"
#include "xenia/kernel/xnet.h"
#include "xenia/kernel/xsocket.h"
#include "xenia/kernel/xthread.h"

using namespace std::chrono_literals;

DEFINE_bool(log_mask_ips, true, "", "");
DEFINE_bool(upnp, false, "", "");
DEFINE_int32(network_mode, 0, "", "");

namespace xe::kernel {

// The profiles that are signed in, by the title's index.
struct TestProfile {
  xam::X_USER_SIGNIN_STATE state = xam::X_USER_SIGNIN_STATE::NotSignedIn;
  xam::X_USER_SIGNIN_STATE signin_state() const { return state; }
};
struct TestUserTracker {
  bool logged_in_to_live = false;
  bool LoggedInToLive() const { return logged_in_to_live; }
};
struct TestXamState {
  TestUserTracker tracker;
  std::map<uint32_t, TestProfile> profiles;
  TestUserTracker* user_tracker() { return &tracker; }
  TestProfile* GetUserProfile(uint32_t index) {
    const auto it = profiles.find(index);
    return it == profiles.end() ? nullptr : &it->second;
  }
};

class XEvent : public XObject {
 public:
  static const XObject::Type kObjectType = XObject::Type::Event;
  explicit XEvent(KernelState* kernel_state)
      : XObject(kernel_state, kObjectType) {}
  void Initialize(bool, bool) {}
  int32_t Set(uint32_t, bool) { return 0; }
  uint64_t native_handle() const { return 0; }
};

struct TestPlayer {
  uint64_t SessionID() const { return 0; }
  uint64_t MacAddress() const { return 0; }
};
class XLiveAPI {
 public:
  enum class InitState { Success, Failed, Pending };
  static int32_t GetCurrentNetworkMode() { return NETWORK_MODE::OFFLINE; }
  static std::string GetApiAddress() { return {}; }
  static void IpGetConsoleXnAddr(XNADDR*) {}
  static void CachePeerXnAddr(uint32_t, uint64_t, uint64_t) {}
  InitState GetInitState() const { return InitState::Success; }
  bool IsConnectedToServer() const { return false; }
  uint16_t GetPlayerPort() const { return 0; }
  std::string ResolvePublicIpString() const { return {}; }
  sockaddr_in OnlineIP() const { return {}; }
  std::unique_ptr<TestPlayer> FindPlayer(std::string) {
    return std::make_unique<TestPlayer>();
  }
  bool UpdateQoSCache(uint64_t, const std::vector<uint8_t>) { return false; }
  void QoSPost(uint64_t, uint8_t*, size_t) {}
  response_data QoSGet(uint64_t) { return {}; }
  void SetSystemlinkID(uint64_t) {}
  uint64_t GetSystemlinkID() const { return 0; }
  inline static std::map<uint32_t, uint64_t> sessionIdCache;
  inline static std::map<uint32_t, uint64_t> macAddressCache;
  inline static std::mutex xnaddrCacheMutex;
};

namespace xam {
class XamModule {
 public:
  using XNetBlockKind = xam::XNetBlockKind;
  void StartXNet(bool, std::span<const uint8_t>) {}
  void CleanupXNet(bool) {}
  StartupParams xnet_startup_params() { return {}; }
  void TrackXNetBlock(uint32_t address, XNetBlockKind kind) {
    blocks.Track(address, kind);
  }
  bool UntrackXNetBlock(uint32_t address, XNetBlockKind kind) {
    return blocks.Untrack(address, kind);
  }
  XNetBlockTracker blocks;
};
}  // namespace xam

class TestObjectTable {
 public:
  template <typename T>
  object_ref<T> LookupObject(X_HANDLE) {
    return nullptr;
  }
  template <typename T>
  std::vector<object_ref<T>> GetObjectsByType() {
    return {};
  }
};

class KernelState {
 public:
  using CompletionCallback = std::function<X_RESULT(uint32_t&, uint32_t&)>;

  Memory* memory() const { return TestMemory(); }
  uint32_t title_id() const { return 0; }
  TestObjectTable* object_table() { return &object_table_; }
  TestXamState* xam_state() { return &xam_state_; }
  XLiveAPI* GetXboxLiveAPI() { return &xbox_live_api_; }
  GuestScheduler* guest_scheduler() { return nullptr; }
  template <typename T>
  T* GetKernelModule(const std::string_view) {
    return &xam_module;
  }

  // The real one runs it on another thread, after the export returned.
  void CompleteOverlappedDeferredEx(CompletionCallback completion,
                                    uint32_t overlapped) {
    deferred.push_back({std::move(completion), overlapped});
  }
  void RunDeferred() {
    for (auto& [completion, address] : std::exchange(deferred, {})) {
      auto* const overlapped = memory()->TranslateVirtual<XAM_OVERLAPPED*>(address);
      uint32_t extended_error = 0, length = 0;
      overlapped->result = completion(extended_error, length);
      overlapped->extended_error = extended_error;
      overlapped->length = length;
    }
  }

  std::vector<std::pair<CompletionCallback, uint32_t>> deferred;
  xam::XamModule xam_module;

 private:
  TestObjectTable object_table_;
  TestXamState xam_state_;
  XLiveAPI xbox_live_api_;
};

namespace xboxkrnl {
uint32_t xeNtWaitForMultipleObjectsEx(uint32_t, xe::be<uint32_t>*, uint32_t,
                                      uint32_t, uint32_t, uint64_t*) {
  return 0;
}
uint32_t NtClose(uint32_t) { return 0; }
uint32_t xeNtSetEvent(uint32_t, xe::be<uint32_t>*) { return 0; }
uint32_t xeNtClearEvent(uint32_t) { return 0; }
uint32_t XexCheckExecutablePrivilege(uint32_t) { return 0; }
}  // namespace xboxkrnl

}  // namespace xe::kernel

#include "xenia/kernel/xam/user_data.cc"
#include "xenia/kernel/xam/user_settings.cc"
#include "xenia/kernel/xam/xam_net.cc"

// The rest of what xam_net.cc uses, which the exports under test don't reach.
namespace xe {

uint64_t Clock::QueryHostUptimeMillis() { return 0; }
void Clock::ScaleGuestDurationTimeval(int32_t*, int32_t*) {}
void Memory::Zero(uint32_t address, uint32_t size) {
  std::memset(TranslateVirtual(address), 0, size);
}
namespace threading {
void Sleep(std::chrono::microseconds) {}
}  // namespace threading

namespace kernel {

KernelState* kernel_state() {
  static KernelState state;
  return &state;
}

std::optional<in_addr> GetBoundInterfaceAddress() { return std::nullopt; }
MacAddress GetConsoleMacAddress() { return MacAddress(uint64_t(0)); }
uint64_t GetLocalMachineId(const MacAddress) { return 0; }
uint64_t GetMachineId(const uint64_t) { return 0; }
std::string ip_to_string(in_addr) { return {}; }
MacAddress::MacAddress(const uint8_t*) {}
MacAddress::MacAddress(uint64_t) {}
MacAddress::~MacAddress() = default;
const uint8_t* MacAddress::raw() const { return mac_address_; }
uint64_t MacAddress::to_uint64() const { return 0; }

void GuestScheduler::BlockCurrentThread(uint64_t, uint32_t, bool, bool) {}
bool GuestScheduler::CurrentThreadOffloadsBlockingCalls() { return false; }

XObject::XObject(KernelState* kernel_state, Type type, bool)
    : kernel_state_(kernel_state), pointer_ref_count_(1), type_(type) {}
XObject::~XObject() = default;
void XObject::Retain() {}
void XObject::Release() {}
bool XObject::ReleaseHandle() { return true; }
XSocket::XSocket(KernelState* kernel_state)
    : XObject(kernel_state, kObjectType) {}
XSocket::~XSocket() = default;
bool XSocket::Save(ByteStream*) { return false; }
bool XSocket::PostRestore() { return false; }
int XSocket::Initialize(AddressFamily, Type, Protocol) { return -1; }
uint32_t XSocket::XWSAGetLastError() { return 0; }
void XSocket::EventReset(uint32_t) {}

uint32_t test_last_error = 0;
uint32_t XThread::GetLastError() { return test_last_error; }
void XThread::SetLastError(uint32_t error_code) {
  test_last_error = error_code;
}
XThread* XThread::GetCurrentFiberThread() { return nullptr; }

namespace systemlink {
bool Enabled() { return false; }
uint32_t LocalAddress() { return 0; }
void MacAddress(uint8_t*) {}
std::string Describe(uint32_t) { return {}; }
QosResult QosProbe(uint32_t, const uint8_t*, unsigned) { return {}; }
void QosRelease(const uint8_t*) {}
void QosSetData(const uint8_t*, const uint8_t*, size_t) {}
void QosSetEnabled(const uint8_t*, bool) {}
}  // namespace systemlink

namespace util {
ParsedUrl UrlCrack(std::string_view) { return {}; }
std::string UrlDecode(std::string_view) { return {}; }
bool UrlHasScheme(std::string_view) { return false; }
}  // namespace util

}  // namespace kernel
}  // namespace xe

using namespace xe;
using namespace xe::kernel;
using xam::X_USER_SIGNIN_STATE;

static int failures = 0;
#define CHECK(condition)                                               \
  do {                                                                 \
    if (!(condition)) {                                                \
      ++failures;                                                      \
      std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition); \
    }                                                                  \
  } while (0)

// Where the title keeps things.
constexpr uint32_t kUrl = 0x1000, kToken = 0x2000, kOverlapped = 0x2100;
constexpr uint32_t kSettings = 0x2200, kCount = 0x2300, kTitleBuffer = 0x3000;

constexpr uint32_t kNotReady = 0x15;
constexpr uint32_t kBufferOverflow = 0x6F;
constexpr uint32_t kAnyUser = XUserIndexAny;

static const std::string kService = "https://service.example.com/";

static void Reset() {
  ResetTestMemory();
  *kernel_state()->xam_state() = {};
  kernel_state()->deferred.clear();
  WriteGuestText(kUrl, kService);
}

// XHttp starts and stops with or without a network, and leaves no error of
// before behind: a title may treat a failure as fatal (#242).
static void TestXHttpStartup() {
  for (const bool network : {true, false}) {
    cvars::network_enabled = network;
    for (const char* name : {"NetDll_XHttpStartup", "NetDll_XHttpShutdown",
                             "NetDll_XHttpStartup"}) {
      XThread::SetLastError(X_WSAENOTSOCK);
      CHECK(CallExport(name, {2, 0, 0}) == 1);
      CHECK(XThread::GetLastError() == X_ERROR_SUCCESS);
    }
  }
  cvars::network_enabled = true;
}

static uint32_t StartXAuth() {
  WriteGuest32(kSettings, 8);
  WriteGuest32(kSettings + 4, 0);
  WriteGuest32(kSettings + 8, kTitleBuffer);
  return CallExport("XampXAuthStartup", {kSettings});
}
static uint32_t StopXAuth() {
  CallExport("XampXAuthShutdown", {kCount});
  return ReadGuest32(kCount);
}

static uint32_t GetToken(uint32_t user, uint32_t overlapped = 0) {
  return CallExport("XamGetToken", {user, kUrl, uint32_t(kService.size()),
                                    kToken, overlapped});
}

// What the title does with a token: its length and data come from the header.
static std::string TokenData() {
  const uint32_t token = ReadGuest32(kToken);
  CHECK(token != 0);
  return std::string(Guest<char>(ReadGuest32(token + 8)),
                     ReadGuest32(token + 4));
}

static void SignIn(uint32_t user, X_USER_SIGNIN_STATE state) {
  kernel_state()->xam_state()->profiles[user] = {state};
  if (state == X_USER_SIGNIN_STATE::SignedInToLive) {
    kernel_state()->xam_state()->tracker.logged_in_to_live = true;
  }
}

// No token before XAuth runs, or after the last one that started it stops it.
// The overlapped stays as it was: the title doesn't wait for it.
static void TestTokenNeedsXAuth() {
  Reset();
  SignIn(0, X_USER_SIGNIN_STATE::SignedInToLive);
  for (const uint32_t user : {uint32_t(0), kAnyUser}) {
    WriteGuest32(kToken, 0x12345678);
    CHECK(GetToken(user) == kNotReady);
    CHECK(ReadGuest32(kToken) == 0);
    CHECK(GetToken(user, kOverlapped) == kNotReady);
  }
  CHECK(kernel_state()->deferred.empty());
  CHECK(ReadGuest32(kOverlapped) == 0xCDCDCDCD);

  CHECK(StartXAuth() == X_ERROR_SUCCESS);
  CHECK(StartXAuth() == 0x00158401);  // Already started.
  CHECK(GetToken(0) == X_ERROR_SUCCESS);
  CHECK(StopXAuth() == 1);
  CHECK(GetToken(0) == X_ERROR_SUCCESS);
  CHECK(StopXAuth() == 0);
  CHECK(GetToken(0) == kNotReady);
}

// A user of Live, or no one in particular.
static void TestTokenUsers() {
  Reset();
  SignIn(0, X_USER_SIGNIN_STATE::SignedInToLive);
  SignIn(1, X_USER_SIGNIN_STATE::SignedInLocally);
  CHECK(StartXAuth() == X_ERROR_SUCCESS);

  CHECK(GetToken(0) == X_ERROR_SUCCESS);
  CHECK(TokenData() == "MOCK_XBOX_STS_TOKEN");
  CHECK(GetToken(kAnyUser) == X_ERROR_SUCCESS);
  CHECK(TokenData() == "MOCK_XBOX_STS_TOKEN");

  for (const uint32_t user : {1, 2, 3}) {
    WriteGuest32(kToken, 0x12345678);
    CHECK(GetToken(user) == X_ERROR_NO_SUCH_USER);
    CHECK(ReadGuest32(kToken) == 0);
    CHECK(GetToken(user, kOverlapped) == X_ERROR_NO_SUCH_USER);
  }
  for (const uint32_t user : {uint32_t(4), uint32_t(5),
                              uint32_t(XUserIndexNone), uint32_t(0x100),
                              0xFFFFFFFF}) {
    CHECK(GetToken(user) == X_ERROR_INVALID_PARAMETER);
  }
  CHECK(kernel_state()->deferred.empty());

  CHECK(CallExport("XamGetToken", {0, 0, 4, kToken, 0}) ==
               X_ERROR_INVALID_PARAMETER);
  CHECK(CallExport("XamGetToken", {0, kUrl, 4, 0, 0}) ==
               X_ERROR_INVALID_PARAMETER);
  CHECK(CallExport("XamGetToken", {0, kUrl, 0x400, kToken, 0}) ==
               X_ERROR_SUCCESS);
  CHECK(CallExport("XamGetToken", {0, kUrl, 0x401, kToken, 0}) ==
               kBufferOverflow);
  CHECK(StopXAuth() == 0);
}

// Overlapped, the token is there once the overlapped completes, with its size.
static void TestOverlappedToken() {
  Reset();
  SignIn(0, X_USER_SIGNIN_STATE::SignedInToLive);
  CHECK(StartXAuth() == X_ERROR_SUCCESS);
  CHECK(GetToken(0, kOverlapped) == X_ERROR_IO_PENDING);
  CHECK(ReadGuest32(kToken) == 0);
  // What the title passed may be gone by then.
  WriteGuestText(kUrl, "gone");
  kernel_state()->RunDeferred();
  CHECK(TokenData() == "MOCK_XBOX_STS_TOKEN");
  const auto* const overlapped = Guest<XAM_OVERLAPPED>(kOverlapped);
  CHECK(overlapped->result == X_ERROR_SUCCESS);
  CHECK(overlapped->extended_error == 0);
  CHECK(overlapped->length == 19);
  CHECK(StopXAuth() == 0);
}

// The title frees a token once, and only what it got from XamGetToken.
static void TestFreeToken() {
  Reset();
  SignIn(0, X_USER_SIGNIN_STATE::SignedInToLive);
  CHECK(StartXAuth() == X_ERROR_SUCCESS);
  CHECK(GetToken(0) == X_ERROR_SUCCESS);
  const uint32_t token = ReadGuest32(kToken);
  test_system_heap_freed.clear();
  CallExport("XamFreeToken", {0});
  CallExport("XamFreeToken", {kUrl});
  CHECK(test_system_heap_freed.empty());
  CallExport("XamFreeToken", {token});
  CallExport("XamFreeToken", {token});
  // Header and data are one allocation.
  CHECK(test_system_heap_freed == std::vector<uint32_t>{token});
  CHECK(StopXAuth() == 0);
}

// The relying party a URL belongs to. None is known.
static void TestAppliesTo() {
  Reset();
  SignIn(0, X_USER_SIGNIN_STATE::SignedInToLive);
  const auto applies_to = [](const std::string& url) {
    WriteGuestText(kUrl, url);
    WriteGuest32(kToken, 0x12345678);
    return CallExport("XamGetAppliesTo",
                      {kUrl, uint32_t(url.size()), kToken});
  };
  CHECK(CallExport("XamGetAppliesTo", {0, 8, kToken}) ==
               X_ERROR_INVALID_PARAMETER);
  CHECK(CallExport("XamGetAppliesTo", {kUrl, 8, 0}) ==
               X_ERROR_INVALID_PARAMETER);
  for (const std::string& url :
       {std::string(), std::string("a//"), std::string("service.example.com"),
        std::string("/service"), std::string("//service"),
        std::string("https:/service"), std::string("https/service"),
        "https://" + std::string(0x400, 'a')}) {
    CHECK(applies_to(url) == kBufferOverflow);
  }
  CHECK(applies_to(kService) == kNotReady);
  CHECK(StartXAuth() == X_ERROR_SUCCESS);
  CHECK(applies_to(kService) == X_ERROR_FUNCTION_FAILED);
  CHECK(ReadGuest32(kToken) == 0);
  CHECK(StopXAuth() == 0);
}

int main() {
  TestXHttpStartup();
  TestTokenNeedsXAuth();
  TestTokenUsers();
  TestOverlappedToken();
  TestFreeToken();
  TestAppliesTo();
  if (failures) {
    std::fprintf(stderr, "v060_xam_net_exports_test: %d failures\n", failures);
    return 1;
  }
  std::puts("v060_xam_net_exports_test: PASS");
  return 0;
}
