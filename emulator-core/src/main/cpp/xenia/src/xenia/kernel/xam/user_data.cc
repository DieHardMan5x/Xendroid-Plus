/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2024 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/user_data.h"
#include "xenia/base/logging.h"
#include "xenia/base/string_util.h"
#include "xenia/kernel/util/shim_utils.h"

namespace xe {
namespace kernel {
namespace xam {

UserData::UserData(const UserData& user_data) {
  data_ = user_data.data_;
  extended_data_ = user_data.extended_data_;
}

UserData::UserData(X_USER_DATA_TYPE data_type, UserDataTypes user_data) {
  data_.data = {};
  data_.type = data_type;

  switch (data_type) {
    case X_USER_DATA_TYPE::BINARY:
      extended_data_ = std::get<std::vector<uint8_t>>(user_data);

      data_.data.binary.size = std::min(
          static_cast<uint32_t>(extended_data_.size()), kMaxUserDataSize);

      if (extended_data_.size() > kMaxUserDataSize) {
        extended_data_.resize(kMaxUserDataSize);
      }
      break;
    case X_USER_DATA_TYPE::WSTRING: {
      std::u16string str = std::get<std::u16string>(user_data);
      uint32_t max_chars = (kMaxUserDataSize / sizeof(char16_t)) - 1;

      if (str.size() > max_chars) {
        str.resize(max_chars);
      }

      str.push_back(u'\0');

      data_.data.unicode.size =
          static_cast<uint16_t>(string_util::size_in_bytes(str, false));

      extended_data_.resize(data_.data.unicode.size);
      memcpy(extended_data_.data(), reinterpret_cast<uint8_t*>(str.data()),
             data_.data.unicode.size);
      break;
    }
    case X_USER_DATA_TYPE::INT32:
      data_.data.s32 = std::get<int32_t>(user_data);
      break;
    case X_USER_DATA_TYPE::FLOAT:
      data_.data.f32 = std::get<float>(user_data);
      break;
    case X_USER_DATA_TYPE::CONTEXT:
      data_.data.s32 = std::get<uint32_t>(user_data);
      break;
    case X_USER_DATA_TYPE::DOUBLE:
      data_.data.f64 = std::get<double>(user_data);
      break;
    case X_USER_DATA_TYPE::DATETIME:
    case X_USER_DATA_TYPE::INT64:
      data_.data.s64 = std::get<int64_t>(user_data);
      break;
    default:
      assert_always();
  }
}

UserData::UserData(const X_USER_DATA_TYPE data_type,
                   const X_USER_DATA* user_data) {
  memcpy(&data_, user_data, sizeof(X_USER_DATA));
  data_.type = data_type;

  if (requires_additional_data()) {
    data_.data.binary.size = std::min(
        static_cast<uint32_t>(data_.data.binary.size), kMaxUserDataSize);

    if (!data_.data.binary.size) {
      return;
    }

    extended_data_.resize(data_.data.binary.size);

    if (!user_data->data.binary.ptr) {
      return;
    }

    memcpy(
        extended_data_.data(),
        kernel_memory()->TranslateVirtual<uint8_t*>(user_data->data.binary.ptr),
        data_.data.binary.size);
  }
}

UserData::UserData(X_USER_DATA_TYPE data_type, std::span<const uint8_t> data) {
  data_.data = {};
  data_.type = data_type;

  if (!requires_additional_data()) {
    memcpy(&data_.data, data.data(),
           std::min(static_cast<size_t>(8), data.size()));
    return;
  }

  data_.data.binary.size = static_cast<uint32_t>(data.size());
  extended_data_.insert(extended_data_.begin(), data.begin(), data.end());
}

UserData::UserData(std::span<const uint8_t> data) {
  if (data.size() < kSerializedHeaderSize) {
    return;
  }

  memcpy(&data_, data.data() + sizeof(AttributeKey), sizeof(X_USER_DATA));
  AssignExtendedData(data.subspan(kSerializedHeaderSize));
}

UserData::UserData(const X_USER_DATA_TYPE data_type,
                   const X_USER_DATA_UNION* user_data,
                   std::span<const uint8_t> extended_data) {
  data_.type = data_type;
  data_.data = *user_data;
  AssignExtendedData(extended_data);
}

bool UserData::IsReceivedDataValid(uint32_t id, X_USER_DATA_TYPE type,
                                   uint32_t declared_size,
                                   size_t received_size) {
  // The server answers UNSET for a statistic without a value. Where the title
  // expects an address, though, it would take whatever is in its place for one.
  const bool is_type_valid =
      type == X_USER_DATA_TYPE::UNSET
          ? !requires_additional_data(id)
          : type <= X_USER_DATA_TYPE::DATETIME && type == get_type(id);

  if (!is_type_valid) {
    XELOGW("Attribute {:08X} of another player discarded: its type is {}", id,
           static_cast<uint32_t>(type));
    return false;
  }

  if (type != X_USER_DATA_TYPE::UNSET && requires_additional_data(id) &&
      (declared_size > received_size || declared_size > kMaxUserDataSize)) {
    XELOGW(
        "Attribute {:08X} of another player discarded: it declares {} bytes, "
        "{} came and the limit is {}",
        id, declared_size, received_size, kMaxUserDataSize);
    return false;
  }

  return true;
}

void UserData::AssignExtendedData(std::span<const uint8_t> available) {
  if (!requires_additional_data()) {
    return;
  }

  const size_t size =
      std::min({static_cast<size_t>(data_.data.binary.size), available.size(),
                static_cast<size_t>(kMaxUserDataSize)});

  extended_data_.assign(available.begin(), available.begin() + size);
  data_.data.binary.size = static_cast<uint32_t>(size);
  // An address of whoever wrote the data, it means nothing here.
  data_.data.binary.ptr = 0;
}

void UserData::TerminateString() {
  if (data_.type != X_USER_DATA_TYPE::WSTRING || extended_data_.empty()) {
    return;
  }

  extended_data_.resize(extended_data_.size() & ~(sizeof(char16_t) - 1));

  if (extended_data_.empty() || *extended_data_.rbegin() ||
      *(extended_data_.rbegin() + 1)) {
    extended_data_.resize(std::min(extended_data_.size(),
                                   kMaxUserDataSize - sizeof(char16_t)));
    extended_data_.resize(extended_data_.size() + sizeof(char16_t));
  }

  data_.data.unicode.size = static_cast<uint32_t>(extended_data_.size());
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
