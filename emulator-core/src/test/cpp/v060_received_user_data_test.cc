// v0.6.0: the properties and settings other players wrote, as the server hands
// them over. Their size and their type are whatever the sender put there. The
// sources are the production ones, from the JSON to the title's memory.

#include "v060_kernel_export_host.h"

#define XENIA_EMULATOR_H_
#define XENIA_KERNEL_UTIL_GAME_INFO_DATABASE_H_

#include <algorithm>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "v060_test_guest_memory.h"
#include "xenia/kernel/xam/user_profile.h"

namespace xe {

// What the leaderboards ask it is only for the ones a title writes.
struct GameInfoDatabase {
  struct Column {
    uint16_t attribute_id;
    uint16_t aggregation_type;
  };
  std::optional<Column> GetStatsViewColumn(uint32_t, uint32_t) const {
    return {};
  }
  std::optional<uint32_t> GetStatsView(uint32_t) const { return {}; }
  std::string GetStatsViewResetType(uint32_t) const { return {}; }
};

class Emulator {
 public:
  const GameInfoDatabase* game_info_database() const { return nullptr; }
};

namespace kernel {

class KernelState {
 public:
  Memory* memory() const { return TestMemory(); }
  Emulator* emulator() const { return nullptr; }
  uint32_t title_id() const { return 0x4D5307E6; }
};
KernelState* kernel_state() {
  static KernelState state;
  return &state;
}

}  // namespace kernel
}  // namespace xe

#include "xenia/kernel/json/base_object_json.cc"
#include "xenia/kernel/json/friend_presence_object_json.cc"
#include "xenia/kernel/json/getusersettings_object_json.cc"
#include "xenia/kernel/json/leaderboard_object_json.cc"
#include "xenia/kernel/json/properties_object_json.cc"
#include "xenia/kernel/xam/user_data.cc"
#include "xenia/kernel/xam/user_property.cc"
#include "xenia/kernel/xam/user_settings.cc"

using namespace xe;
using namespace xe::kernel;
using xam::X_USER_DATA_TYPE;

// 16 characters of the sender, then what the receiver had next to them.
constexpr uint32_t kNameId = 0x40008109;  // XPROPERTY_GAMER_HOSTNAME
constexpr uint32_t kBlobId = 0x60000007;
constexpr uint32_t kScoreId = 0x10000042;

using Bytes = std::vector<uint8_t>;

static Bytes Utf16(const std::u16string& text, bool terminated = true) {
  Bytes bytes;
  for (const char16_t c : text) {
    bytes.push_back(uint8_t(c >> 8));
    bytes.push_back(uint8_t(c));
  }
  if (terminated) {
    bytes.insert(bytes.end(), 2, 0);
  }
  return bytes;
}

// The bytes a sender serializes a property into, with any type and size.
static Bytes SerializedProperty(uint32_t id, X_USER_DATA_TYPE type,
                                uint32_t declared_size, uint32_t address,
                                const Bytes& data) {
  Bytes bytes(4 + 16);
  std::memcpy(bytes.data(), &id, 4);
  bytes[4] = uint8_t(type);
  xe::store_and_swap<uint32_t>(&bytes[12], declared_size);
  xe::store_and_swap<uint32_t>(&bytes[16], address);
  bytes.insert(bytes.end(), data.begin(), data.end());
  return bytes;
}

static Bytes SerializedSetting(xam::UserSettingId id, X_USER_DATA_TYPE type,
                               uint32_t declared_size, uint32_t address,
                               const Bytes& data) {
  Bytes bytes(sizeof(xam::X_XDBF_GPD_SETTING_HEADER));
  auto* header =
      reinterpret_cast<xam::X_XDBF_GPD_SETTING_HEADER*>(bytes.data());
  header->setting_id = uint32_t(id);
  header->setting_type = type;
  header->base_data.binary.size = declared_size;
  header->base_data.binary.ptr = address;
  bytes.insert(bytes.end(), data.begin(), data.end());
  return bytes;
}

static std::string Base64(const Bytes& bytes) {
  return util::Base64Encode(bytes.data(), bytes.size());
}

// The answer of GET /title/<id>/sessions/<id>/properties.
static std::vector<xam::Property> ReceiveProperties(
    const std::vector<Bytes>& properties) {
  std::string json = "{\"properties\":[";
  for (size_t i = 0; i < properties.size(); ++i) {
    json += (i ? ",\"" : "\"") + Base64(properties[i]) + "\"";
  }
  PropertiesObjectJSON object;
  EXPORT_CHECK(object.Deserialize(json + "]}"));
  return object.Properties();
}

static std::optional<xam::Property> ReceiveProperty(const Bytes& property) {
  const auto received = ReceiveProperties({property});
  EXPORT_CHECK(received.size() <= 1);
  return received.empty() ? std::nullopt : std::make_optional(received[0]);
}

// The answer of POST /players/getsettings, for a setting of the dashboard.
static std::vector<xam::UserSetting> ReceiveSettings(const Bytes& setting) {
  GetUserSettingsObjectJSON object;
  object.Deserialize("{\"settings\":[{\"0009000000000001\":[{\"FFFE07D1\":[\"" +
                     Base64(setting) + "\"]}]}]}");
  const auto users = object.Settings();
  const auto user = users.find(0x0009000000000001);
  if (user == users.end() || !user->second.contains(kDashboardID)) {
    return {};
  }
  return user->second.at(kDashboardID);
}

static Bytes ToBytes(std::span<const uint8_t> data) {
  return Bytes(data.begin(), data.end());
}

static void TestWellFormedProperties() {
  const Bytes name = Utf16(u"Player One");
  const auto received = ReceiveProperties(
      {SerializedProperty(kNameId, X_USER_DATA_TYPE::WSTRING,
                          uint32_t(name.size()), 0, name),
       SerializedProperty(kScoreId, X_USER_DATA_TYPE::INT32, 1234, 0, {}),
       SerializedProperty(0x8001, X_USER_DATA_TYPE::CONTEXT, 7, 0, {}),
       SerializedProperty(kBlobId, X_USER_DATA_TYPE::BINARY, 3, 0, {1, 2, 3})});
  EXPORT_CHECK(received.size() == 4);
  EXPORT_CHECK(received[0].GetPropertyId().value == kNameId);
  EXPORT_CHECK(ToBytes(received[0].get_extended_data()) == name);
  EXPORT_CHECK(received[1].get_data()->data.s32 == 1234);
  EXPORT_CHECK(received[2].IsContext());
  EXPORT_CHECK(received[2].get_data()->data.u32 == 7u);
  EXPORT_CHECK(ToBytes(received[3].get_extended_data()) == Bytes({1, 2, 3}));

  // What this player publishes is what another one receives.
  const xam::Property own(kNameId, std::u16string(u"Player One"));
  const auto echoed = ReceiveProperty(own.Serialize());
  EXPORT_CHECK(echoed && *echoed == own);
}

static void TestDeclaredSizes() {
  const Bytes blob = {1, 2, 3, 4};
  const auto Receive = [&](uint32_t declared_size) {
    return ReceiveProperty(SerializedProperty(
        kBlobId, X_USER_DATA_TYPE::BINARY, declared_size, 0x40001000, blob));
  };

  // More than what came, by one byte and by everything a field can say.
  for (const uint32_t size :
       {5u, 6u, 999u, 1000u, 1001u, 0x10000u, 0x7FFFFFFFu, 0xFFFFFFFFu}) {
    EXPORT_CHECK(!Receive(size));
  }
  // Less than what came: only that much.
  auto received = Receive(3);
  EXPORT_CHECK(received);
  EXPORT_CHECK(ToBytes(received->get_extended_data()) == Bytes({1, 2, 3}));
  EXPORT_CHECK(received->get_data()->data.binary.size == 3u);
  // Nothing, and then no address of the sender's either.
  received = Receive(0);
  EXPORT_CHECK(received && received->get_extended_data().empty());
  EXPORT_CHECK(!received->get_data()->data.binary.size);
  EXPORT_CHECK(!received->get_data()->data.binary.ptr);

  // As much as it says, but more than an attribute may have.
  const Bytes largest(xam::kMaxUserDataSize, 7), larger(1001, 7);
  EXPORT_CHECK(ReceiveProperty(SerializedProperty(
      kBlobId, X_USER_DATA_TYPE::BINARY, uint32_t(largest.size()), 0,
      largest)));
  EXPORT_CHECK(!ReceiveProperty(SerializedProperty(
      kBlobId, X_USER_DATA_TYPE::BINARY, uint32_t(larger.size()), 0, larger)));

  // One that does not hold does not take the others with it.
  EXPORT_CHECK(ReceiveProperties(
                   {SerializedProperty(kBlobId, X_USER_DATA_TYPE::BINARY, 5, 0,
                                       blob),
                    SerializedProperty(kScoreId, X_USER_DATA_TYPE::INT32, 9, 0,
                                       {})})
                   .size() == 1);
  // Cut in the middle of the header.
  const Bytes whole =
      SerializedProperty(kScoreId, X_USER_DATA_TYPE::INT32, 9, 0, {});
  for (const size_t length : {0, 1, 3, 4, 5, 19}) {
    EXPORT_CHECK(!ReceiveProperty(Bytes(whole.begin(), whole.begin() + length)));
  }
}

static void TestTypes() {
  // Of no kind the console has.
  for (const uint8_t type : {8, 9, 0x7F, 0xFE}) {
    EXPORT_CHECK(!ReceiveProperty(
        SerializedProperty(kScoreId, X_USER_DATA_TYPE(type), 4, 0, {})));
    EXPORT_CHECK(!ReceiveProperty(SerializedProperty(
        uint32_t(type) << 28 | 1, X_USER_DATA_TYPE(type), 4, 0, {})));
  }
  // Another than the id says: the title goes by either of them.
  EXPORT_CHECK(!ReceiveProperty(SerializedProperty(
      kBlobId, X_USER_DATA_TYPE::INT64, 0x100, 0x82000000, {})));
  EXPORT_CHECK(!ReceiveProperty(SerializedProperty(
      kScoreId, X_USER_DATA_TYPE::BINARY, 2, 0, {1, 2})));
  // No value. The server sends it for a column without one, with no id.
  EXPORT_CHECK(ReceiveProperty(
      SerializedProperty(0, X_USER_DATA_TYPE::UNSET, 0, 0, {})));
  EXPORT_CHECK(!ReceiveProperty(SerializedProperty(
      kBlobId, X_USER_DATA_TYPE::UNSET, 0x100, 0x82000000, {})));
}

static void TestStringsWithoutATerminator() {
  const Bytes text = Utf16(u"AB", false);
  auto received = ReceiveProperty(SerializedProperty(
      kNameId, X_USER_DATA_TYPE::WSTRING, uint32_t(text.size()), 0, text));
  EXPORT_CHECK(received);
  EXPORT_CHECK(ToBytes(received->get_extended_data()) == Utf16(u"AB"));
  EXPORT_CHECK(received->get_data()->data.unicode.size == 6u);

  // Half a character at the end.
  received = ReceiveProperty(SerializedProperty(
      kNameId, X_USER_DATA_TYPE::WSTRING, 3, 0, text));
  EXPORT_CHECK(received);
  EXPORT_CHECK(ToBytes(received->get_extended_data()) == Utf16(u"A"));

  // No room for one more character.
  const Bytes longest = Utf16(std::u16string(500, u'x'), false);
  received = ReceiveProperty(
      SerializedProperty(kNameId, X_USER_DATA_TYPE::WSTRING,
                         uint32_t(longest.size()), 0, longest));
  EXPORT_CHECK(received);
  EXPORT_CHECK(ToBytes(received->get_extended_data()) ==
               Utf16(std::u16string(499, u'x')));

  received = ReceiveProperty(
      SerializedProperty(kNameId, X_USER_DATA_TYPE::WSTRING, 0, 0, {}));
  EXPORT_CHECK(received && received->get_extended_data().empty());
}

// The constructors themselves, on a part of a larger buffer: what comes after
// that part is not the sender's, and it is published again with the property.
static void TestNothingPastTheReceivedBytes() {
  Bytes buffer = SerializedProperty(kBlobId, X_USER_DATA_TYPE::BINARY, 64, 0,
                                    {1, 2, 3, 4});
  const size_t received_size = buffer.size();
  buffer.insert(buffer.end(), 256, 0x5E);

  const std::span<const uint8_t> received(buffer.data(), received_size);
  EXPORT_CHECK(ToBytes(xam::Property(received).get_extended_data()) ==
               Bytes({1, 2, 3, 4}));
  EXPORT_CHECK(xam::Property(received).get_data()->data.binary.size == 4u);
  EXPORT_CHECK(ToBytes(xam::Property(buffer.data(), received_size)
                           .get_extended_data()) == Bytes({1, 2, 3, 4}));
  for (const size_t length : {0, 3, 4, 19}) {
    EXPORT_CHECK(!xam::Property(received.first(length)).IsValid());
    EXPORT_CHECK(!xam::Property(buffer.data(), length).IsValid());
  }
}

static void TestJsonThatIsNotTheExpected() {
  for (const char* json :
       {"[]", "7", "null", "\"properties\"", "{\"properties\":{}}",
        "{\"properties\":7}", "{\"properties\":null}"}) {
    PropertiesObjectJSON properties;
    properties.Deserialize(std::string(json));
    EXPORT_CHECK(properties.Properties().empty());
  }
  PropertiesObjectJSON properties;
  EXPORT_CHECK(properties.Deserialize(
      "{\"properties\":[7,null,{},[],\"\",\"*\",\"" +
      Base64(SerializedProperty(kScoreId, X_USER_DATA_TYPE::INT32, 9, 0, {})) +
      "\"]}"));
  EXPORT_CHECK(properties.Properties().size() == 1);

  for (const char* json :
       {"[]", "7", "{\"settings\":{}}", "{\"settings\":[7,null,[]]}",
        "{\"settings\":[{\"9\":7}]}", "{\"settings\":[{\"9\":{}}]}",
        "{\"settings\":[{\"9\":[7,null,[]]}]}",
        "{\"settings\":[{\"9\":[{\"FFFE07D1\":7}]}]}",
        "{\"settings\":[{\"9\":[{\"FFFE07D1\":[7,null,{},\"\",\"*\"]}]}]}"}) {
    GetUserSettingsObjectJSON settings;
    settings.Deserialize(std::string(json));
    EXPORT_CHECK(settings.Settings().empty());
  }
}

// XamUserReadProfileSettings of another player: the title gets the bytes that
// came and an address of its own memory, or neither.
static void TestSettingsGivenToTheTitle() {
  constexpr auto kMotto = xam::UserSettingId::XPROFILE_GAMERCARD_MOTTO;
  constexpr auto kSpecific = xam::UserSettingId::XPROFILE_TITLE_SPECIFIC1;
  const uint32_t motto_size = xam::UserData::get_max_size(uint32_t(kMotto));

  const auto Read = [](const xam::UserSetting& setting) {
    ResetTestMemory();
    uint32_t address = 0x1000;
    auto* const guest =
        kernel_memory()->TranslateVirtual<xam::X_USER_PROFILE_SETTING*>(0x100);
    std::memset(guest, 0, sizeof(*guest));
    setting.WriteToGuest(guest, address);
    return std::pair(guest, address);
  };

  const Bytes blob = {1, 2, 3, 4};
  auto settings = ReceiveSettings(SerializedSetting(
      kSpecific, X_USER_DATA_TYPE::BINARY, 4, 0x82000000, blob));
  EXPORT_CHECK(settings.size() == 1);
  auto [guest, next_address] = Read(settings[0]);
  EXPORT_CHECK(guest->data.data.binary.size == 4u);
  EXPORT_CHECK(guest->data.data.binary.ptr == 0x1000u);
  EXPORT_CHECK(next_address == 0x1000 + xam::kMaxUserDataSize);
  EXPORT_CHECK(!std::memcmp(test_guest_memory + 0x1000, blob.data(), 4));
  EXPORT_CHECK(test_guest_memory[0x1004] == 0xCD);

  // Without data, the size and the address were still those of the sender.
  settings = ReceiveSettings(SerializedSetting(
      kSpecific, X_USER_DATA_TYPE::BINARY, 0, 0x82000000, {}));
  EXPORT_CHECK(settings.size() == 1);
  std::tie(guest, next_address) = Read(settings[0]);
  EXPORT_CHECK(!guest->data.data.binary.size && !guest->data.data.binary.ptr);

  for (const uint32_t size : {5u, 1001u, 0xFFFFFFFFu}) {
    EXPORT_CHECK(ReceiveSettings(SerializedSetting(kSpecific,
                                                   X_USER_DATA_TYPE::BINARY,
                                                   size, 0x82000000, blob))
                     .empty());
  }
  for (const auto type : {X_USER_DATA_TYPE::INT32, X_USER_DATA_TYPE::UNSET,
                          X_USER_DATA_TYPE(9)}) {
    EXPORT_CHECK(ReceiveSettings(
                     SerializedSetting(kSpecific, type, 0x100, 0x82000000, {}))
                     .empty());
  }

  // Longer than the slot the title gave: cut, with its terminator.
  const Bytes text = Utf16(std::u16string(100, u'm'));
  settings = ReceiveSettings(SerializedSetting(
      kMotto, X_USER_DATA_TYPE::WSTRING, uint32_t(text.size()), 0, text));
  EXPORT_CHECK(settings.size() == 1);
  std::tie(guest, next_address) = Read(settings[0]);
  EXPORT_CHECK(guest->data.data.unicode.size == motto_size);
  EXPORT_CHECK(next_address == 0x1000 + motto_size);
  EXPORT_CHECK(Bytes(test_guest_memory + 0x1000,
                     test_guest_memory + 0x1000 + motto_size) ==
               Utf16(std::u16string(motto_size / 2 - 1, u'm')));
}

// The key of the picture of another player.
static void TestGamerPictureKeys() {
  constexpr auto kPicture = xam::UserSettingId::XPROFILE_GAMERCARD_PICTURE_KEY;
  const auto Key = [&](const Bytes& text) {
    const auto settings = ReceiveSettings(SerializedSetting(
        kPicture, X_USER_DATA_TYPE::WSTRING, uint32_t(text.size()), 0, text));
    EXPORT_CHECK(settings.size() == 1);
    return xam::GetGamerPictureKey(settings[0]);
  };
  const auto key = Key(Utf16(u"FFFE07D10002000200010002"));
  EXPORT_CHECK(key);
  EXPORT_CHECK(key->GetTitleId() == 0xFFFE07D1);
  EXPORT_CHECK(key->GetBigTileId() == 0x00020002);
  EXPORT_CHECK(key->GetSmallTileId() == 0x00010002);
  EXPORT_CHECK(Key(Utf16(u"fffe07d10002000200010002", false)));

  EXPORT_CHECK(!Key({}));
  EXPORT_CHECK(!Key(Utf16(u"")));
  EXPORT_CHECK(!Key(Utf16(u"FFFE07D1")));
  EXPORT_CHECK(!Key(Utf16(u"FFFE07D1000200020001000")));
  EXPORT_CHECK(!Key(Utf16(u"FFFE07D100020002000100020")));
  EXPORT_CHECK(!Key(Utf16(u"FFFE07D1000200020001000Z")));
  EXPORT_CHECK(!Key(Utf16(u"FFFE07D1-002000200010002")));
  // A setting that is not text.
  EXPORT_CHECK(!xam::GetGamerPictureKey(xam::UserSetting(
      xam::UserSettingId::XPROFILE_GAMERCARD_ZONE, int32_t(1))));
}

// The gamertags of a leaderboard, read up to their terminator.
static void TestLeaderboardGamertags() {
  const auto Gamertag = [](const Bytes& property) {
    LeaderboardObjectJSON leaderboard;
    EXPORT_CHECK(leaderboard.Deserialize(
        "{\"views\":[{\"id\":1,\"total_rows\":1,\"rows\":[{\"xuid\":"
        "\"0009000000000001\",\"columns\":[{\"attribute_id\":65532,"
        "\"property\":\"" +
        Base64(property) + "\"},{\"attribute_id\":65533,\"property\":\"" +
        Base64(property) + "\"},{\"attribute_id\":65534,\"property\":\"" +
        Base64(property) + "\"},{\"attribute_id\":65535,\"property\":\"" +
        Base64(property) + "\"}]}]}]}"));
    EXPORT_CHECK(leaderboard.WriteResults(0x100, 0x1000));
    const auto* const results =
        kernel_memory()->TranslateVirtual<X_USER_STATS_READ_RESULTS*>(0x100);
    const auto* const view =
        kernel_memory()->TranslateVirtual<X_USER_STATS_VIEW*>(
            results->views_ptr);
    EXPORT_CHECK(view->num_rows == 1u);
    return std::string(kernel_memory()
                           ->TranslateVirtual<X_USER_STATS_ROW*>(view->rows_ptr)
                           ->gamertag);
  };
  constexpr auto kText = X_USER_DATA_TYPE::WSTRING;
  constexpr uint32_t kGamerName = 0x40008002;
  const Bytes name = Utf16(u"Player One"), unterminated = Utf16(u"One", false);
  EXPORT_CHECK(Gamertag(SerializedProperty(kGamerName, kText,
                                           uint32_t(name.size()), 0, name)) ==
               "Player One");
  EXPORT_CHECK(Gamertag(SerializedProperty(kGamerName, kText, 6, 0,
                                           unterminated)) == "One");
  EXPORT_CHECK(Gamertag(SerializedProperty(kGamerName, kText, 600, 0,
                                           unterminated)) == "");
}

// The presence text of another player, which has 64 characters of room.
static void TestPresenceText() {
  for (const size_t length : {0, 10, 63, 64, 100, 300}) {
    FriendPresenceObjectJSON received;
    EXPORT_CHECK(received.Deserialize(
        "{\"richPresence\":\"" + std::string(length, 'a') + "\"}"));
    struct {
      X_ONLINE_PRESENCE presence;
      uint8_t after[64];
    } title;
    std::memset(&title, 0xCC, sizeof(title));
    new (&title.presence) X_ONLINE_PRESENCE(received.ToOnlineRichPresence());
    const size_t kept = std::min<size_t>(length, 63);
    EXPORT_CHECK(title.presence.cchRichPresence == kept * 2);
    for (size_t i = 0; i < 64; ++i) {
      EXPORT_CHECK(title.presence.wszRichPresence[i] ==
                   (i < kept ? u'a' : u'\0'));
    }
  }
}

int main() {
  TestPresenceText();
  TestWellFormedProperties();
  TestDeclaredSizes();
  TestTypes();
  TestStringsWithoutATerminator();
  TestNothingPastTheReceivedBytes();
  TestJsonThatIsNotTheExpected();
  TestSettingsGivenToTheTitle();
  TestGamerPictureKeys();
  TestLeaderboardGamertags();

  std::printf("v060_received_user_data_test: PASS\n");
  return 0;
}
