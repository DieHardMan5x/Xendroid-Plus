// v0.6.0: the per-title settings of game_quirks.cc as a launch applies them,
// through the production loader (config.cc) and settings (cvar.cc): over the
// defaults and under the title's own config file.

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

// As in command_processor.cc, gpu_flags.cc, render_target_cache.cc,
// spirv_shader_translator.cc and vulkan_pipeline_cache.cc, which need the rest
// of the emulator (TestDefaults compares them).
#if XE_PLATFORM_xendroid
DEFINE_string(vulkan_lib_path, "", "", "Vulkan");
#endif
DEFINE_bool(memexport_enable, false, "", "GPU");
DEFINE_bool(force_depth_clamp, false, "", "GPU");
DEFINE_bool(vulkan_depth_clamp_without_depth, false, "", "Vulkan");
DEFINE_bool(depth_float24_convert_in_pixel_shader, false, "", "GPU");
DEFINE_bool(vulkan_float24_ps_sample_shading, true, "", "Vulkan");
DEFINE_bool(vulkan_float24_substitute_sample_shading, true, "", "Vulkan");

// The title that the next game file is of.
static uint32_t g_title_id = 0;

namespace xe {
[[noreturn]] void FatalError(const std::string_view message) {
  std::printf("%.*s\n", int(message.size()), message.data());
  std::exit(1);
}
void ShowSimpleMessageBox(SimpleMessageBoxType, std::string_view) {}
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
  metadata.title_id = g_title_id;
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
#define CHECK_EQ(actual, expected)                                         \
  do {                                                                     \
    const auto a = (actual);                                               \
    const auto e = (expected);                                             \
    if (!(a == e)) {                                                       \
      std::printf("line %d: %s is %d, expected %d\n", __LINE__, #actual,   \
                  int(a), int(e));                                         \
      ++g_failures;                                                        \
    }                                                                      \
  } while (0)

constexpr uint32_t kBattlefield3 = 0x45410950;
constexpr uint32_t kBattlefield4 = 0x454109BA;
constexpr uint32_t kBattlefield2ModernCombat = 0x454107DB;
constexpr uint32_t kFable2 = 0x4D5307F1;
constexpr uint32_t kCallOfDutyWorldAtWar = 0x4156081C;
constexpr uint32_t kSpiderManWebOfShadows = 0x41560815;
constexpr uint32_t kSpiderManShatteredDimensions = 0x41560881;
constexpr uint32_t kSpiderManEdgeOfTime = 0x415608B2;
constexpr uint32_t kRiddickAssaultOnDarkAthena = 0x494707EE;
constexpr uint32_t kNoQuirks = 0x415607E2;

class Launcher {
 public:
  Launcher()
      : folder_(std::filesystem::temp_directory_path() /
                ("v060_game_quirks_test_" +
                 std::to_string(std::chrono::steady_clock::now()
                                    .time_since_epoch()
                                    .count()))) {
    std::filesystem::create_directories(folder_ / "config");
    std::ofstream(folder_ / "game.iso") << "game";
    config::config_folder = folder_;
  }
  ~Launcher() {
    std::error_code ec;
    std::filesystem::remove_all(folder_, ec);
  }

  // What the settings screen of a game writes.
  void SaveForTitle(uint32_t title_id, const char* text) {
    std::ofstream(TitleFile(title_id)) << text;
  }
  void Launch(uint32_t title_id) {
    g_title_id = title_id;
    CHECK_EQ(config::LoadGameConfigForFile(folder_ / "game.iso"), title_id);
  }

 private:
  std::filesystem::path TitleFile(uint32_t title_id) const {
    char name[32];
    std::snprintf(name, sizeof(name), "%08X.config.toml", title_id);
    return folder_ / "config" / name;
  }
  std::filesystem::path folder_;
};

// The definitions above are what production has: the same defaults, and read
// from these sections of a config file.
void TestDefaults(const std::string& cpp_root) {
  const struct {
    const char* file;
    const char* definition;
    const char* category;
  } kDefinitions[] = {
      {"gpu/command_processor.cc", "memexport_enable, false,", "\"GPU\");"},
      {"gpu/gpu_flags.cc", "force_depth_clamp, false,", "\"GPU\");"},
      {"gpu/vulkan/vulkan_pipeline_cache.cc",
       "vulkan_depth_clamp_without_depth, false,", "\"Vulkan\");"},
      {"gpu/render_target_cache.cc",
       "depth_float24_convert_in_pixel_shader, false,", "\"GPU\");"},
      {"gpu/spirv_shader_translator.cc",
       "vulkan_float24_ps_sample_shading, true,", "\"Vulkan\");"},
      {"gpu/spirv_shader_translator.cc",
       "vulkan_float24_substitute_sample_shading, true,", "\"Vulkan\");"},
  };
  for (const auto& definition : kDefinitions) {
    std::ifstream file(cpp_root + "/xenia/src/xenia/" + definition.file,
                       std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    const size_t start = text.find(definition.definition);
    CHECK_EQ(start != std::string::npos, true);
    const size_t end = text.find("\");", start);
    CHECK_EQ(end != std::string::npos &&
                 text.rfind(definition.category, end) ==
                     end + 3 - std::strlen(definition.category),
             true);
  }
}

// Its loading ends only with what the GPU exports in guest memory (#268).
void TestBattlefield3(Launcher& launcher) {
  launcher.Launch(kBattlefield3);
  CHECK_EQ(cvars::memexport_enable, true);

  // For the others it costs frames for nothing.
  launcher.Launch(kNoQuirks);
  CHECK_EQ(cvars::memexport_enable, false);

  // The choice of the user for this game wins, in either direction.
  launcher.SaveForTitle(kBattlefield3, "[GPU]\nmemexport_enable = false\n");
  launcher.Launch(kBattlefield3);
  CHECK_EQ(cvars::memexport_enable, false);
  launcher.SaveForTitle(kNoQuirks, "[GPU]\nmemexport_enable = true\n");
  launcher.Launch(kNoQuirks);
  CHECK_EQ(cvars::memexport_enable, true);

  // A file that says nothing of it leaves the quirk in place.
  launcher.SaveForTitle(kBattlefield3, "[GPU]\nforce_depth_clamp = true\n");
  launcher.Launch(kBattlefield3);
  CHECK_EQ(cvars::memexport_enable, true);
  CHECK_EQ(cvars::force_depth_clamp, true);
}

void TestBattlefield4(Launcher& launcher) {
  launcher.Launch(kBattlefield4);
  CHECK_EQ(cvars::memexport_enable, true);

  launcher.SaveForTitle(kBattlefield4, "[GPU]\nmemexport_enable = false\n");
  launcher.Launch(kBattlefield4);
  CHECK_EQ(cvars::memexport_enable, false);
}

// Near and far clipping were off in World at War, by the ID of another game.
void TestDepthClamp(Launcher& launcher) {
  for (uint32_t spider_man : {kSpiderManWebOfShadows,
                              kSpiderManShatteredDimensions,
                              kSpiderManEdgeOfTime}) {
    launcher.Launch(spider_man);
    CHECK_EQ(cvars::force_depth_clamp, true);
    CHECK_EQ(cvars::vulkan_depth_clamp_without_depth, true);
  }
  launcher.Launch(kRiddickAssaultOnDarkAthena);
  CHECK_EQ(cvars::force_depth_clamp, true);
  launcher.Launch(kCallOfDutyWorldAtWar);
  CHECK_EQ(cvars::force_depth_clamp, false);
  CHECK_EQ(cvars::vulkan_depth_clamp_without_depth, false);
}

// Only Fable II gives up the float24 depth of each sample, and it still
// converts the depth.
void TestFable2(Launcher& launcher) {
  launcher.Launch(kFable2);
  CHECK_EQ(cvars::depth_float24_convert_in_pixel_shader, true);
  CHECK_EQ(cvars::vulkan_float24_ps_sample_shading, false);
  CHECK_EQ(cvars::vulkan_float24_substitute_sample_shading, false);

  launcher.Launch(kBattlefield2ModernCombat);
  CHECK_EQ(cvars::depth_float24_convert_in_pixel_shader, true);
  CHECK_EQ(cvars::vulkan_float24_ps_sample_shading, true);
  CHECK_EQ(cvars::vulkan_float24_substitute_sample_shading, true);

  // The game's own file can ask for the exact depth again.
  launcher.SaveForTitle(
      kFable2,
      "[Vulkan]\nvulkan_float24_ps_sample_shading = true\n"
      "vulkan_float24_substitute_sample_shading = true\n");
  launcher.Launch(kFable2);
  CHECK_EQ(cvars::vulkan_float24_ps_sample_shading, true);
  CHECK_EQ(cvars::vulkan_float24_substitute_sample_shading, true);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1) {
    TestDefaults(argv[1]);
  }
  {
    Launcher launcher;
    TestDepthClamp(launcher);
    TestBattlefield3(launcher);
    TestBattlefield4(launcher);
    TestFable2(launcher);
  }
  if (g_failures) {
    std::printf("v060_game_quirks_test: %d failed\n", g_failures);
    return 1;
  }
  std::printf("v060_game_quirks_test: PASS\n");
  return 0;
}
