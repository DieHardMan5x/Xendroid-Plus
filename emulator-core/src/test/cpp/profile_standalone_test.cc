// The profiles as the app lists them without the core running
// (xenia/kernel/xam/profile_standalone.cc): each comes with the online XUID a
// title is given on Xbox Live, the account's own when it has one.
//
// The production file is compiled as it is. The account's encryption is stood
// in for by a plain copy at the real frame's offsets; it is not under test.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

#define FMT_HEADER_ONLY 1
#include "xenia/kernel/xam/profile_standalone.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/memory.h"
#include "xenia/kernel/xam/profile_manager.h"
#include "xenia/kernel/xam/user_signin_util.h"

namespace xe {

namespace logging {
bool ShouldLog(LogLevel, uint32_t) { return false; }
namespace internal {
std::pair<char*, size_t> GetThreadBuffer() { return {nullptr, 0}; }
void AppendLogLine(LogLevel, const char, size_t) {}
}  // namespace internal
}  // namespace logging

namespace filesystem {
FILE* OpenFile(const std::filesystem::path& path, const std::string_view mode) {
  return std::fopen(path.string().c_str(), std::string(mode).c_str());
}
}  // namespace filesystem

void copy_and_swap_16_unaligned(void* dest, const void* src, size_t count) {
  auto* to = static_cast<uint8_t*>(dest);
  auto* from = static_cast<const uint8_t*>(src);
  for (size_t i = 0; i < count * 2; i += 2) {
    const uint8_t high = from[i];
    to[i] = from[i + 1];
    to[i + 1] = high;
  }
}
void copy_and_swap_16_aligned(void* dest, const void* src, size_t count) {
  copy_and_swap_16_unaligned(dest, src, count);
}

namespace kernel {

MacAddress::MacAddress(uint64_t macaddress) {
  std::memcpy(mac_address_, &macaddress, sizeof(mac_address_));
}
MacAddress::~MacAddress() {}
std::vector<uint8_t> MacAddress::to_array() const {
  return {std::begin(mac_address_), std::end(mac_address_)};
}
MacAddress GetConsoleMacAddress() { return MacAddress(uint64_t(0x0200)); }

namespace xam {

bool ProfileManager::DecryptAccountFile(const uint8_t* data,
                                        X_XAMACCOUNTINFO* output, bool devkit) {
  if (devkit) return false;
  std::memcpy(output, data + 0x18, sizeof(X_XAMACCOUNTINFO));
  return true;
}

void ProfileManager::EncryptAccountFile(const X_XAMACCOUNTINFO* input,
                                        uint8_t* output, bool) {
  std::memset(output, 0, 0x18);
  std::memcpy(output + 0x18, input, sizeof(X_XAMACCOUNTINFO));
}

bool ProfileManager::IsGamertagValid(const std::string gamertag) {
  return !gamertag.empty();
}

// user_profile.h builds its table of default settings in every file that
// includes it; user_settings.cc would bring the whole kernel in.
UserSetting::UserSetting(UserSettingId setting_id, UserDataTypes setting_data)
    : setting_id_(setting_id) {}

}  // namespace xam
}  // namespace kernel
}  // namespace xe

namespace {

int failures = 0;

void expect(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "FAILED: %s\n", what);
    ++failures;
  }
}

}  // namespace

int main() {
  using namespace xe::kernel::xam;
  namespace fs = std::filesystem;

  const fs::path root =
      fs::temp_directory_path() / "xendroid_profile_standalone_test";
  std::error_code ec;
  fs::remove_all(root, ec);
  fs::create_directories(root);

  const std::string plain = CreateStandaloneProfile(root, "Plain", 9, 13);
  const std::string stored = CreateStandaloneProfile(root, "Stored", 9, 13);
  expect(plain.size() == 16 && stored.size() == 16 && plain != stored,
         "two profiles are created");

  // An account brought over from a console carries its own online XUID.
  constexpr uint64_t kStoredOnline = 0x0009000012345678ULL;
  const fs::path account_file =
      root / stored / "FFFE07D1" / "00010000" / stored / "Account";
  {
    uint8_t frame[sizeof(X_XAMACCOUNTINFO) + 0x18];
    FILE* f = std::fopen(account_file.string().c_str(), "rb");
    expect(f && std::fread(frame, 1, sizeof(frame), f) == sizeof(frame),
           "the account is where a title looks for it");
    if (f) std::fclose(f);
    X_XAMACCOUNTINFO account;
    ProfileManager::DecryptAccountFile(frame, &account, false);
    account.xuid_online = kStoredOnline;
    ProfileManager::EncryptAccountFile(&account, frame, false);
    f = std::fopen(account_file.string().c_str(), "wb");
    if (f) {
      std::fwrite(frame, 1, sizeof(frame), f);
      std::fclose(f);
    }
  }

  int seen = 0;
  for (const StandaloneProfile& profile : ListStandaloneProfiles(root)) {
    if (profile.gamertag == "Plain") {
      ++seen;
      expect(profile.online_xuid == DeriveOfflineLiveXuid(profile.xuid),
             "an account without an online XUID gets the derived one");
      expect((profile.online_xuid >> 48) == 0x0009, "the derived one is online");
    } else if (profile.gamertag == "Stored") {
      ++seen;
      expect(profile.online_xuid == kStoredOnline,
             "an account's own online XUID is the one shown");
    }
  }
  expect(seen == 2, "both profiles are listed");

  fs::remove_all(root, ec);
  if (failures) return 1;
  std::puts("profile_standalone_test: OK");
  return 0;
}
