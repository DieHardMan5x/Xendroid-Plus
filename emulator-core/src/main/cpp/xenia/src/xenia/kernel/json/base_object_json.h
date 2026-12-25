/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2024 Xenia Emulator. All rights reserved.                        *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_BASE_OBJECT_JSON_H_
#define XENIA_KERNEL_BASE_OBJECT_JSON_H_

#define RAPIDJSON_HAS_STDSTRING 1

#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <third_party/rapidjson/include/rapidjson/document.h>
#include <third_party/rapidjson/include/rapidjson/prettywriter.h>
#include <third_party/rapidjson/include/rapidjson/stringbuffer.h>

namespace xe {
namespace kernel {
// The server's answers are untrusted, and rapidjson asserts (or reads garbage)
// when a value isn't the type asked of it. These say "absent" instead.
inline const rapidjson::Value* JsonMember(const rapidjson::Value& obj,
                                          const char* name) {
  if (!obj.IsObject()) {
    return nullptr;
  }
  const auto member = obj.FindMember(name);
  return member == obj.MemberEnd() ? nullptr : &member->value;
}

inline const char* JsonString(const rapidjson::Value& obj, const char* name) {
  const rapidjson::Value* value = JsonMember(obj, name);
  return value && value->IsString() ? value->GetString() : nullptr;
}

// A hexadecimal number as a string; string_util asserts on anything else.
inline bool IsHexNumber(std::string_view text, uint64_t max = UINT64_MAX) {
  if (text.starts_with("0x")) {
    text.remove_prefix(2);
  }
  uint64_t value = 0;
  const char* const end = text.data() + text.size();
  const auto [parsed_to, error] = std::from_chars(text.data(), end, value, 16);
  return error == std::errc() && parsed_to == end && value <= max;
}

inline const char* JsonHexString(const rapidjson::Value& obj,
                                 const char* name) {
  const char* value = JsonString(obj, name);
  return value && IsHexNumber(value) ? value : nullptr;
}

inline std::optional<uint64_t> JsonUint(const rapidjson::Value& obj,
                                        const char* name,
                                        uint64_t max = UINT64_MAX) {
  const rapidjson::Value* value = JsonMember(obj, name);
  return value && value->IsUint64() && value->GetUint64() <= max
             ? std::make_optional(value->GetUint64())
             : std::nullopt;
}
class BaseObjectJSON {
 public:
  bool Deserialize(const std::string& s);
  bool Serialize(std::string& s);

  virtual std::pair<bool, std::string> Serialize() const;
  virtual bool Deserialize(const rapidjson::Value& obj) = 0;
  virtual bool Serialize(
      rapidjson::PrettyWriter<rapidjson::StringBuffer>* writer) const = 0;

 protected:
  bool InitDocument(const std::string& s, rapidjson::Document& doc);
};
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_BASE_OBJECT_JSON_H_
