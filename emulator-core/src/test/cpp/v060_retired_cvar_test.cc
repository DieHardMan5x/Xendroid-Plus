// v0.6.0: settings files keep the keys of CVars that are gone, such as xhttp,
// which old versions wrote. They are read by the production loader (config.cc,
// cvar.cc), which has to leave them alone and take the keys next to them.

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>

#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/base/system.h"

// The parts of the emulator that config.cc names but this test never reaches.
#define XENIA_EMULATOR_H_
namespace xe {
class Emulator {
 public:
  bool is_title_open() const { return false; }
  uint32_t title_id() const { return 0; }
};
}  // namespace xe

#include "xenia/base/cvar.cc"
#include "xenia/base/string_buffer.cc"
#include "xenia/base/utf8.cc"
#include "xenia/config.cc"
#include "xenia/game_quirks.cc"

// Two that remain in the section xhttp was in.
DEFINE_bool(upnp, false, "", "Live");
DEFINE_int32(network_mode, 0, "", "Live");
// The ones of game_quirks.cc.
#if XE_PLATFORM_xendroid
DEFINE_string(vulkan_lib_path, "", "", "Vulkan");
#endif
DEFINE_bool(memexport_enable, false, "", "GPU");
DEFINE_bool(force_depth_clamp, false, "", "GPU");
DEFINE_bool(vulkan_depth_clamp_without_depth, false, "", "Vulkan");

constexpr uint32_t kTitle = 0x454108CE;
static int g_message_boxes = 0;

namespace xe {
[[noreturn]] void FatalError(const std::string_view message) {
  std::printf("%.*s\n", int(message.size()), message.data());
  std::exit(1);
}
void ShowSimpleMessageBox(SimpleMessageBoxType, std::string_view) {
  ++g_message_boxes;
}
bool has_console_attached() { return true; }
void AttachConsole() {}
std::string path_to_utf8(const std::filesystem::path& path) {
  return path.string();
}
std::filesystem::path to_path(const std::string_view path) {
  return std::string(path);
}
namespace logging {
bool ShouldLog(LogLevel, uint32_t) { return false; }
namespace internal {
std::pair<char*, size_t> GetThreadBuffer() { return {nullptr, 0}; }
void AppendLogLine(LogLevel, const char, size_t) {}
}  // namespace internal
}  // namespace logging
namespace filesystem {
std::filesystem::path GetExecutablePath() { return {}; }
bool CreateParentFolder(const std::filesystem::path&) { return false; }
FILE* OpenFile(const std::filesystem::path&, const std::string_view) {
  return nullptr;
}
}  // namespace filesystem
namespace vfs {
std::optional<XexMetadata> ExtractIsoMetadata(const std::filesystem::path&) {
  XexMetadata metadata = {};
  metadata.title_id = kTitle;
  return metadata;
}
std::optional<XexMetadata> ExtractZarMetadata(const std::filesystem::path&) {
  return std::nullopt;
}
std::optional<XexMetadata> ExtractXexMetadata(const std::filesystem::path&) {
  return std::nullopt;
}
std::optional<StfsMetadata> ExtractStfsMetadata(const std::filesystem::path&,
                                                XLanguage) {
  return std::nullopt;
}
}  // namespace vfs
}  // namespace xe

namespace {

int g_failures = 0;
#define CHECK(condition)                                 \
  do {                                                   \
    if (!(condition)) {                                  \
      std::printf("line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                      \
    }                                                    \
  } while (0)

// The emulator starts with |settings| in its file and |game_settings| in the
// title's.
void Launch(const std::string& settings, const std::string& game_settings) {
  const std::filesystem::path folder =
      std::filesystem::temp_directory_path() /
      ("v060_retired_cvar_test_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directories(folder / "config");
  std::ofstream(folder / "game.iso") << "game";
  char title_file[32];
  std::snprintf(title_file, sizeof(title_file), "%08X.config.toml", kTitle);
  std::ofstream(folder / "config" / title_file) << game_settings;

  std::ofstream(folder / config::config_name) << settings;
  config::SetupConfig(folder);
  CHECK(config::LoadGameConfigForFile(folder / "game.iso") == kTitle);

  std::error_code ec;
  std::filesystem::remove_all(folder, ec);
}

}  // namespace

int main() {
  for (const std::string value : {"true", "false", "\"yes\"", "[1, 2]"}) {
    cvars::upnp = false;
    cvars::network_mode = 0;
    Launch("[Live]\nnetwork_mode = 1\nxhttp = " + value + "\nupnp = false\n",
           "[Live]\nxhttp = " + value + "\nupnp = true\n");
    // The title's own file is over the emulator's.
    CHECK(cvars::network_mode == 1);
    CHECK(cvars::upnp == true);
    // Nothing to tell the user about.
    CHECK(g_message_boxes == 0);
  }

  if (g_failures) {
    std::printf("v060_retired_cvar_test: %d failed\n", g_failures);
    return 1;
  }
  std::printf("v060_retired_cvar_test: PASS\n");
  return 0;
}
