// v0.6.0: gamer pictures read by image ID, and what a title's sizes allow to be
// written in its texture. The header is the one xam_user.cc uses.

#include <cstdio>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "xenia/kernel/xam/gamerpic_tile.h"

namespace {

using namespace xe::kernel;
using namespace xe::kernel::xam;

int failures = 0;
#define CHECK(condition)                                                \
  do {                                                                  \
    if (!(condition)) {                                                 \
      std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition); \
      ++failures;                                                       \
    }                                                                   \
  } while (0)

void TestKeys() {
  CHECK((ParseGamerTileKey(u"415607D10002000100010002") ==
         GamerTileIds{0x415607D1, 0x00020001, 0x00010002}));
  // Short, empty and non-hex keys leave fields at zero, never out of bounds.
  CHECK((ParseGamerTileKey(u"AB") == GamerTileIds{0xAB, 0, 0}));
  CHECK((ParseGamerTileKey(u"") == GamerTileIds{}));
  CHECK((ParseGamerTileKey(u"zzzzzzzz00000005") == GamerTileIds{0, 5, 0}));
  CHECK((ParseGamerTileKey(u"415607D1000200010001000299") ==
         GamerTileIds{0x415607D1, 0x00020001, 0x00010002}));
}

struct Profile {
  std::optional<std::u16string> key;
  std::vector<uint8_t> big, small;
};

std::span<const uint8_t> Find(const std::map<uint32_t, Profile>& profiles,
                              uint32_t title_id, uint64_t image_id) {
  return FindGamerPictureByImageId(
      title_id, image_id, 4,
      [&](uint32_t slot) -> std::optional<std::u16string> {
        const auto it = profiles.find(slot);
        return it == profiles.end() ? std::nullopt : it->second.key;
      },
      [&](uint32_t slot, bool small) -> std::span<const uint8_t> {
        const Profile& profile = profiles.at(slot);
        return small ? profile.small : profile.big;
      });
}

void TestPictureByImageId() {
  const std::u16string key = u"415607D10002000100010002";
  std::map<uint32_t, Profile> profiles;
  CHECK(Find(profiles, 0x415607D1, 0x00020001).empty());

  profiles[0] = {std::nullopt, {9}, {9}};
  profiles[1] = {key, {}, {}};  // Names it, but has no file.
  profiles[2] = {key, {1}, {2}};
  profiles[3] = {key, {3}, {4}};
  CHECK(Find(profiles, 0x415607D1, 0x00020001).front() == 1);
  CHECK(Find(profiles, 0x415607D1, 0x00010002).front() == 2);
  CHECK(Find(profiles, 0x415607D2, 0x00020001).empty());
  CHECK(Find(profiles, 0x415607D1, 0x00020002).empty());
  // The id is 64 bits wide: its low half alone isn't the picture.
  CHECK(Find(profiles, 0x415607D1, 0x100020001ull).empty());
}

void TestTexture() {
  // 2x2, R G B A.
  const std::vector<uint8_t> rgba = {1,  2,  3,  4,  5,  6,  7,  8,
                                     11, 12, 13, 14, 15, 16, 17, 18};
  const auto write = [&](size_t stride, size_t rows) {
    std::vector<uint8_t> texture(stride * rows + 8, 0xCD);
    WriteGamerTileTexture(rgba.data(), 2, 2, texture.data(), stride, rows);
    return texture;
  };
  auto texture = write(12, 3);
  CHECK((std::vector<uint8_t>(texture.begin(), texture.begin() + 12) ==
         std::vector<uint8_t>{4, 1, 2, 3, 8, 5, 6, 7, 0, 0, 0, 0}));
  CHECK(texture[12] == 14 && texture[13] == 11);
  CHECK(texture[24] == 0 && texture[35] == 0 && texture[36] == 0xCD);

  // Fewer rows and a narrower stride than the picture: nothing past them.
  texture = write(12, 1);
  CHECK(texture[4] == 8 && texture[12] == 0xCD);
  texture = write(6, 2);
  CHECK(texture[0] == 4 && texture[4] == 0 && texture[6] == 14);
  CHECK(texture[12] == 0xCD);
  texture = write(0, 2);
  CHECK(texture[0] == 0xCD);
}

}  // namespace

int main() {
  TestKeys();
  TestPictureByImageId();
  TestTexture();
  if (failures) {
    std::fprintf(stderr, "falhas: %d\n", failures);
    return 1;
  }
  std::printf("v060_gamerpic_tile_test: PASS\n");
  return 0;
}
