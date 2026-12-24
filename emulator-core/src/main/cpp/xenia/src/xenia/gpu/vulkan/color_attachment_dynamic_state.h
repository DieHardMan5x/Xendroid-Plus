/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_VULKAN_COLOR_ATTACHMENT_DYNAMIC_STATE_H_
#define XENIA_GPU_VULKAN_COLOR_ATTACHMENT_DYNAMIC_STATE_H_

#include <cstdint>
#include <cstring>

namespace xe {
namespace gpu {
namespace vulkan {

// A state of VK_EXT_extended_dynamic_state3 which every color attachment has its
// own value of in the command buffer. The last command setting the state before
// a draw must have set it for all the attachments of the draw
// (VUID-vkCmdDraw-firstAttachment-07476), so how many it was for must be known,
// not only whether there was one.
template <typename Value, uint32_t kMaxAttachments>
class ColorAttachmentDynamicState {
 public:
  // The command buffer has the state of no attachments, such as in a new one, or
  // after binding a pipeline where it's static.
  void Invalidate() { set_count_ = 0; }

  // Before a draw with the first attachment_count attachments: takes
  // get_value(index) of each, and returns the number of the attachments, from 0,
  // to set to values(), or 0 if the command buffer has it all already.
  template <typename GetValue>
  uint32_t Update(uint32_t attachment_count, const GetValue& get_value) {
    bool set_needed = attachment_count > set_count_;
    for (uint32_t i = 0; i < attachment_count; ++i) {
      const Value value = get_value(i);
      if (std::memcmp(&values_[i], &value, sizeof(Value))) {
        values_[i] = value;
        set_needed = true;
      }
    }
    if (!set_needed) {
      return 0;
    }
    set_count_ = attachment_count;
    return attachment_count;
  }

  const Value* values() const { return values_; }

 private:
  Value values_[kMaxAttachments] = {};
  uint32_t set_count_ = 0;
};

}  // namespace vulkan
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_VULKAN_COLOR_ATTACHMENT_DYNAMIC_STATE_H_
