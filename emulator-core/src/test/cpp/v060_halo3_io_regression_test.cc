// Pure C++20 regression & source-contract tests for Xendroid+ 0.6.0 C1 P0 (#236):
// Halo 3 save load / autosave temp rename & delete-on-close / multi-profile
// XamContentGetCreator & ContentManager header normalization + XCTD read-access guard.

#include "xenia/kernel/xam/content_creator_util.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_io_helpers.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

namespace {

using namespace xe::kernel::xboxkrnl::io_helpers;
using namespace xe::kernel::xam;

std::string ReadFileText(const std::string& path) {
  std::ifstream ifs(path);
  assert(ifs.is_open() && "Failed to open source file for contract test");
  std::ostringstream oss;
  oss << ifs.rdbuf();
  return oss.str();
}

void TestHalo3RenameAndDispositionSemantics() {
  // Exercise production SplitRenameRelativeGuestPath + FindGuestPathLeaf.
  const auto p1 = SplitRenameRelativeGuestPath("\\autosave\\asq_001.sav");
  assert(p1.from_device_root && p1.base == "autosave" &&
         p1.leaf == "asq_001.sav");

  const auto p2 = SplitRenameRelativeGuestPath("asq_001.sav");
  assert(!p2.from_device_root && p2.base.empty() && p2.leaf == "asq_001.sav");

  const auto p3 = SplitRenameRelativeGuestPath("///autosave/asq_002.sav");
  assert(p3.from_device_root && p3.base == "autosave" &&
         p3.leaf == "asq_002.sav");

  assert(FindGuestPathLeaf("\\autosave\\").empty());
  assert(SplitRenameRelativeGuestPath("\\autosave\\").leaf.empty());

  // Mass Effect renames its save temp files by full path with 0xFFFFFFFD
  // (ObDosDevices) as the root directory, which is not a handle to look up.
  assert(!IsRootDirectoryHandle(0));
  assert(!IsRootDirectoryHandle(0xFFFFFFFDu));
  assert(IsRootDirectoryHandle(0xF8000010u));

  // Disposition semantics exercised directly via shared production helper.
  assert(ValidateDeleteOnCloseDisposition(true, false, false, false) ==
         kIoStatusSuccess);
  assert(ValidateDeleteOnCloseDisposition(true, true, false, false) ==
         kIoStatusAccessDenied);
  assert(ValidateDeleteOnCloseDisposition(true, false, true, true) ==
         kIoStatusDirectoryNotEmpty);
  assert(ValidateDeleteOnCloseDisposition(true, false, true, false) ==
         kIoStatusSuccess);
  assert(ValidateDeleteOnCloseDisposition(false, true, false, false) ==
         kIoStatusSuccess);

  // XCTD cache readability gate (P2 #2): handles without read permission must
  // NOT query or poison the XCTD cache with false.
  assert(!ShouldQueryAndCacheXctdHeader(false, false, 4096));
  assert(!ShouldQueryAndCacheXctdHeader(true, true, 4096));
  assert(!ShouldQueryAndCacheXctdHeader(true, false, 3));
  assert(ShouldQueryAndCacheXctdHeader(true, false, 4096));
  assert(IsXctdCompressionHeader(kXctdMagic, sizeof(kXctdMagic)));
  const uint8_t non_xctd[4] = {'T', 'E', 'S', 'T'};
  assert(!IsXctdCompressionHeader(non_xctd, sizeof(non_xctd)));
}

void TestMultiProfileContentCreatorSemantics() {
  constexpr uint32_t kSavedGame = 1u;
  constexpr uint32_t kMarketPlace = 2u;
  constexpr uint8_t kSharedBit = 0x80u;
  constexpr uint64_t kUser0 = 0xE0000001u;
  constexpr uint64_t kUser1 = 0xE0000002u;

  // User save without shared bit belongs to caller_xuid -> is_creator = 1.
  const uint64_t c0 = ResolveContentCreatorXuid(kSavedGame, kSavedGame, 'a',
                                                kSharedBit, kUser0);
  assert(c0 == kUser0);
  assert(EvaluateIsCreatorFlag(c0, kUser0) == 1u);
  assert(EvaluateIsCreatorFlag(c0, kUser1) == 0u);

  // Shared bit set or non-savedgame -> creator is 0, is_creator = 0.
  const uint64_t c_shared = ResolveContentCreatorXuid(
      kSavedGame, kSavedGame, uint8_t('a' | kSharedBit), kSharedBit, kUser0);
  assert(c_shared == 0u && EvaluateIsCreatorFlag(c_shared, kUser0) == 0u);
  const uint64_t c_dlc = ResolveContentCreatorXuid(kMarketPlace, kSavedGame, 'a',
                                                   kSharedBit, kUser0);
  assert(c_dlc == 0u && EvaluateIsCreatorFlag(c_dlc, kUser0) == 0u);
}

void TestSourceContracts(const std::string& cpp_root) {
  const std::string io_info_cc = ReadFileText(
      cpp_root + "/xenia/src/xenia/kernel/xboxkrnl/xboxkrnl_io_info.cc");
  const std::string xam_content_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/kernel/xam/xam_content.cc");
  const std::string content_mgr_cc =
      ReadFileText(cpp_root + "/xenia/src/xenia/kernel/xam/content_manager.cc");

  // xboxkrnl_io_info.cc: portable guest path leaf check, shared rename splitter,
  // XCTD read-access gate, read-only & non-empty dir checks, and zero
  // entry()-> / device()-> calls (xsav_content_xfile_guard).
  assert(io_info_cc.find("FindGuestPathLeaf(target_name)") !=
         std::string::npos);
  assert(io_info_cc.find("SplitRenameRelativeGuestPath(target_name)") !=
         std::string::npos);
  assert(io_info_cc.find("IsRootDirectoryHandle(info->root_dir_handle)") !=
         std::string::npos);
  assert(io_info_cc.find("ShouldQueryAndCacheXctdHeader(") !=
         std::string::npos);
  assert(io_info_cc.find("ValidateDeleteOnCloseDisposition(") !=
         std::string::npos);
  assert(io_info_cc.find("entry()->") == std::string::npos);
  assert(io_info_cc.find("device()->") == std::string::npos);

  // xam_content.cc: null check + shared content creator helper.
  assert(xam_content_cc.find("if (!is_creator_ptr || !content_data_ptr)") !=
         std::string::npos);
  assert(xam_content_cc.find("ResolveContentCreatorXuid(") !=
         std::string::npos);
  assert(xam_content_cc.find("EvaluateIsCreatorFlag(") != std::string::npos);
  assert(xam_content_cc.find("XamContentOpenFile stub called:") !=
         std::string::npos);

  // content_manager.cc: raw-header XUID/title_id/content_type normalization
  // and ListContent device_id + empty-filename fallback.
  assert(content_mgr_cc.find("data.xuid = xuid;") != std::string::npos);
  assert(content_mgr_cc.find("content_data.device_id = device_id;") !=
         std::string::npos);
  assert(content_mgr_cc.find("if (content_data.file_name().empty())") !=
         std::string::npos);
}

}  // namespace

int main(int argc, char** argv) {
  TestHalo3RenameAndDispositionSemantics();
  TestMultiProfileContentCreatorSemantics();
  if (argc > 1) {
    TestSourceContracts(argv[1]);
  }
  std::printf("v060_halo3_io_regression_test: PASS\n");
  return 0;
}
