// The blending and the write masks of the color attachments with
// VK_EXT_extended_dynamic_state3, as set by the Vulkan command processor before
// draws: the last command setting the state before a draw must have set it for
// all the attachments of the draw (VUID-vkCmdDraw-firstAttachment-07476).

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "third_party/Vulkan-Headers/include/vulkan/vulkan_core.h"
#include "xenia/gpu/vulkan/color_attachment_dynamic_state.h"

namespace {

int g_failures = 0;

#define CHECK(condition)                                                  \
  do {                                                                    \
    if (!(condition)) {                                                   \
      std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                                       \
    }                                                                     \
  } while (0)

constexpr uint32_t kAttachments = 8;
constexpr uint32_t kUndefined = UINT32_MAX;

// The production state, and the command buffer it's for.
class Commands {
 public:
  Commands() { Invalidate(); }

  void Invalidate() {
    state_.Invalidate();
    set_count_ = 0;
    for (uint32_t& value : set_) {
      value = kUndefined;
    }
  }

  // Returns the attachments set.
  uint32_t Draw(uint32_t count, const uint32_t (&values)[kAttachments]) {
    const uint32_t set_count =
        state_.Update(count, [&](uint32_t i) { return values[i]; });
    if (set_count) {
      std::memcpy(set_, state_.values(), sizeof(uint32_t) * set_count);
      set_count_ = set_count;
    }
    if (set_count_ < count) {
      std::printf("the last command has set %u attachments, not %u\n",
                  set_count_, count);
      ++g_failures;
    }
    for (uint32_t i = 0; i < count; ++i) {
      if (set_[i] != values[i]) {
        std::printf("attachment %u of %u has %u, not %u\n", i, count, set_[i],
                    values[i]);
        ++g_failures;
      }
    }
    return set_count;
  }

 private:
  xe::gpu::vulkan::ColorAttachmentDynamicState<uint32_t, kAttachments> state_;
  uint32_t set_[kAttachments];
  uint32_t set_count_;
};

void TestFewerAttachmentsAfterInvalidation() {
  Commands commands;
  const uint32_t values[kAttachments] = {1, 2, 3, 4, 5, 6, 7, 8};
  CHECK(commands.Draw(4, values) == 4);
  commands.Invalidate();
  // The values are what they were, but the command buffer has only the first
  // one after this.
  CHECK(commands.Draw(1, values) == 1);
  CHECK(commands.Draw(4, values) == 4);
  CHECK(commands.Draw(4, values) == 0);
  CHECK(commands.Draw(8, values) == 8);
  CHECK(commands.Draw(1, values) == 0);
  CHECK(commands.Draw(8, values) == 0);
}

void TestSameCount() {
  // As with one flag: everything when invalidated or changed, or nothing.
  Commands commands;
  uint32_t values[kAttachments] = {};
  CHECK(commands.Draw(2, values) == 2);
  CHECK(commands.Draw(2, values) == 0);
  values[1] = 1;
  CHECK(commands.Draw(2, values) == 2);
  // Not of this draw.
  values[2] = 1;
  CHECK(commands.Draw(2, values) == 0);
  commands.Invalidate();
  CHECK(commands.Draw(0, values) == 0);
  CHECK(commands.Draw(2, values) == 2);
}

void TestChangeWithFewerAttachments() {
  // The rest isn't set by the last command.
  Commands commands;
  uint32_t values[kAttachments] = {1, 1, 1, 1};
  CHECK(commands.Draw(4, values) == 4);
  values[0] = 2;
  CHECK(commands.Draw(1, values) == 1);
  CHECK(commands.Draw(4, values) == 4);
  CHECK(commands.Draw(1, values) == 0);
  CHECK(commands.Draw(4, values) == 0);
}

// Every sequence of 6 of 9 operations: invalidation, or a draw with 1, 2, 4 or 8
// attachments and one of two values in the last one of them.
void TestSequences() {
  constexpr uint32_t kCounts[] = {1, 2, 4, 8};
  constexpr uint32_t kSequences = 9 * 9 * 9 * 9 * 9 * 9;
  for (uint32_t sequence = 0; sequence < kSequences; ++sequence) {
    Commands commands;
    uint32_t remaining = sequence;
    for (uint32_t i = 0; i < 6; ++i, remaining /= 9) {
      const uint32_t operation = remaining % 9;
      if (operation == 8) {
        commands.Invalidate();
        continue;
      }
      const uint32_t count = kCounts[operation >> 1];
      uint32_t values[kAttachments] = {};
      values[count - 1] = operation & 1;
      commands.Draw(count, values);
      if (g_failures) {
        std::printf("in the sequence %u\n", sequence);
        return;
      }
    }
  }
}

void TestEquation() {
  xe::gpu::vulkan::ColorAttachmentDynamicState<VkColorBlendEquationEXT, 2>
      state;
  VkColorBlendEquationEXT equation = {};
  const auto get = [&](uint32_t) { return equation; };
  CHECK(state.Update(1, get) == 1);
  CHECK(state.Update(1, get) == 0);
  equation.alphaBlendOp = VK_BLEND_OP_MAX;
  CHECK(state.Update(1, get) == 1);
  CHECK(state.values()[0].alphaBlendOp == VK_BLEND_OP_MAX);
  CHECK(state.Update(2, get) == 2);
}

}  // namespace

int main() {
  TestFewerAttachmentsAfterInvalidation();
  TestSameCount();
  TestChangeWithFewerAttachments();
  TestSequences();
  TestEquation();
  if (g_failures) {
    std::printf("v060_color_attachment_dynamic_state_test: %d failures\n",
                g_failures);
    return 1;
  }
  std::printf("v060_color_attachment_dynamic_state_test: ok\n");
  return 0;
}
