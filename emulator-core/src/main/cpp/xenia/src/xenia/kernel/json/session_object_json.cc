/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2024 Xenia Emulator. All rights reserved.                        *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <string>

#include "xenia/kernel/json/session_object_json.h"

namespace xe {
namespace kernel {
SessionObjectJSON::SessionObjectJSON()
    : sessionid_(""),
      title_(""),
      mediaId_(""),
      version_(""),
      flags_(0),
      publicSlotsCount_(0),
      privateSlotsCount_(0),
      userIndex_(0),
      hostAddress_(""),
      macAddress_(""),
      port_(0),
      openPublicSlotsCount_(0),
      openPrivateSlotsCount_(0),
      filledPublicSlotsCount_(0),
      filledPrivateSlotsCount_(0) {}

SessionObjectJSON::~SessionObjectJSON() = default;

bool SessionObjectJSON::Deserialize(const rapidjson::Value& obj) {
  if (!obj.IsObject()) {
    return false;
  }

  if (const char* value = JsonHexString(obj, "id")) {
    SessionID(value);
  }

  if (const char* value = JsonHexString(obj, "xuid")) {
    XUID(value);
  }

  if (const char* value = JsonString(obj, "title")) {
    Title(value);
  }

  if (const char* value = JsonString(obj, "mediaId")) {
    MediaID(value);
  }

  if (const char* value = JsonString(obj, "version")) {
    Version(value);
  }

  if (const auto value = JsonUint(obj, "flags")) {
    Flags(static_cast<uint32_t>(*value));
  }

  if (const auto value = JsonUint(obj, "publicSlotsCount")) {
    PublicSlotsCount(static_cast<uint32_t>(*value));
  }

  if (const auto value = JsonUint(obj, "privateSlotsCount")) {
    PrivateSlotsCount(static_cast<uint32_t>(*value));
  }

  // Create session only?
  if (const auto value = JsonUint(obj, "userIndex")) {
    UserIndex(static_cast<uint32_t>(*value));
  }

  if (const char* value = JsonString(obj, "hostAddress")) {
    HostAddress(value);
  }

  if (const char* value = JsonHexString(obj, "macAddress")) {
    MacAddress(value);
  }

  if (const auto value = JsonUint(obj, "port", UINT16_MAX)) {
    Port(static_cast<uint16_t>(*value));
  }

  // GetDetails
  if (const auto value = JsonUint(obj, "openPublicSlotsCount")) {
    OpenPublicSlotsCount(static_cast<uint32_t>(*value));
  }

  if (const auto value = JsonUint(obj, "openPrivateSlotsCount")) {
    OpenPrivateSlotsCount(static_cast<uint32_t>(*value));
  }

  if (const auto value = JsonUint(obj, "filledPublicSlotsCount")) {
    FilledPublicSlotsCount(static_cast<uint32_t>(*value));
  }

  if (const auto value = JsonUint(obj, "filledPrivateSlotsCount")) {
    FilledPrivateSlotsCount(static_cast<uint32_t>(*value));
  }

  const rapidjson::Value* players_array = JsonMember(obj, "players");
  if (players_array && players_array->IsArray()) {
    std::vector<PlayerObjectJSON> players{};

    for (const auto& entry : players_array->GetArray()) {
      PlayerObjectJSON player = PlayerObjectJSON();
      if (player.Deserialize(entry)) {
        players.push_back(player);
      }
    }

    Players(players);
  }

  return true;
}

bool SessionObjectJSON::Serialize(
    rapidjson::PrettyWriter<rapidjson::StringBuffer>* writer) const {
  writer->StartObject();

  writer->String("sessionId");
  writer->String(sessionid_);

  writer->String("xuid");
  writer->String(xuid_);

  writer->String("title");
  writer->String(title_);

  writer->String("mediaId");
  writer->String(mediaId_);

  writer->String("version");
  writer->String(version_);

  writer->String("flags");
  writer->Uint(flags_);

  writer->String("publicSlotsCount");
  writer->Uint(publicSlotsCount_);

  writer->String("privateSlotsCount");
  writer->Uint(privateSlotsCount_);

  writer->String("userIndex");
  writer->Uint(userIndex_);

  writer->String("hostAddress");
  writer->String(hostAddress_);

  writer->String("macAddress");
  writer->String(macAddress_);

  writer->String("port");
  writer->Int(port_);

  writer->String("xlast_src");
  writer->String(xlast_src_);

  writer->EndObject();

  return true;
}
}  // namespace kernel
}  // namespace xe
