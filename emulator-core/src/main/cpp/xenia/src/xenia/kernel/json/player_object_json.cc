/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2024 Xenia Emulator. All rights reserved.                        *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <string>

#include "xenia/base/string_util.h"
#include "xenia/kernel/json/player_object_json.h"
#include "xenia/kernel/util/net_utils.h"

namespace xe {
namespace kernel {
PlayerObjectJSON::PlayerObjectJSON()
    : xuid_(0),
      settings_({}),
      hostAddress_(""),
      gamertag_(""),
      machineId_(0),
      port_(0),
      macAddress_(0),
      sessionId_(0) {}

PlayerObjectJSON::~PlayerObjectJSON() = default;

bool PlayerObjectJSON::Deserialize(const rapidjson::Value& obj) {
  if (!obj.IsObject()) {
    return false;
  }

  if (const char* xuid = JsonHexString(obj, "xuid")) {
    XUID(string_util::from_string<uint64_t>(xuid, true));
  }

  if (const char* machine_id = JsonHexString(obj, "machineId")) {
    MachineID(string_util::from_string<uint64_t>(machine_id, true));
  }

  if (const char* host_address = JsonString(obj, "hostAddress")) {
    HostAddress(host_address);
  }

  if (const char* gamertag = JsonString(obj, "gamertag")) {
    Gamertag(gamertag);
  }

  if (const char* mac_address = JsonHexString(obj, "macAddress")) {
    xe::kernel::MacAddress address = xe::kernel::MacAddress(mac_address);

    MacAddress(address.to_uint64());
  }

  DeserializeSettings(obj);

  if (const char* session_id = JsonHexString(obj, "sessionId")) {
    SessionID(string_util::from_string<uint64_t>(session_id, true));
  }

  if (const auto port = JsonUint(obj, "port", UINT16_MAX)) {
    Port(static_cast<uint16_t>(*port));
  }

  return true;
}

bool PlayerObjectJSON::Serialize(
    rapidjson::PrettyWriter<rapidjson::StringBuffer>* writer) const {
  writer->StartObject();

  writer->String("xuid");
  writer->String(fmt::format("{:016X}", xuid_.get()));

  writer->String("machineId");
  writer->String(fmt::format("{:016x}", machineId_.get()));

  writer->String("hostAddress");
  writer->String(hostAddress_);

  writer->String("gamertag");
  writer->String(gamertag_);

  writer->String("macAddress");
  writer->String(fmt::format("{:012x}", macAddress_.get()));

  writer->String("settings");
  writer->StartObject();

  for (const auto& [title_id, settings] : settings_) {
    writer->String(fmt::format("{:08X}", title_id));
    writer->StartArray();

    for (const auto& setting : settings) {
      const auto setting_base64 = setting.SerializeToBase64();

      if (setting_base64.has_value()) {
        writer->String(setting_base64.value());
      }
    }

    writer->EndArray();
  }

  writer->EndObject();

  writer->EndObject();

  return true;
}

void PlayerObjectJSON::DeserializeSettings(const rapidjson::Value& obj) {
  // The shape Serialize writes: {"TITLEID": ["base64", ...]}.
  const rapidjson::Value* settings = JsonMember(obj, "settings");
  if (!settings || !settings->IsObject()) {
    return;
  }

  for (const auto& [name, values] : settings->GetObj()) {
    if (!values.IsArray()) {
      continue;
    }

    if (!IsHexNumber(name.GetString(), UINT32_MAX)) {
      continue;
    }

    const uint32_t title_id =
        xe::string_util::from_string<uint32_t>(name.GetString(), true);

    for (const auto& serialized_setting : values.GetArray()) {
      if (!serialized_setting.IsString()) {
        continue;
      }

      const auto setting = xam::UserSetting::DeserializeBase64(
          serialized_setting.GetString());

      if (setting.has_value()) {
        settings_[title_id].push_back(setting.value());
      }
    }
  }
}

}  // namespace kernel
}  // namespace xe
