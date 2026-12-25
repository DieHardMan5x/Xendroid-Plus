// Host test of the calls to a driver with VK_KHR_pipeline_binary: the production
// PipelineBinaryDriver, store and order of the steps, over vk* functions made up
// by this test that hold them to the rules of the specification (the VUIDs named
// below) and count what is created and not destroyed.
#if !defined(VULKAN_HPP_NO_TO_STRING)
#define VULKAN_HPP_NO_TO_STRING  // As CMakeLists.txt.
#endif

#include "xenia/base/platform.h"

// No window system is needed here, and the host may have no headers of one.
#undef XE_PLATFORM_WIN32
#undef XE_PLATFORM_GNU_LINUX

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "xenia/gpu/vulkan/vulkan_pipeline_binary_driver.h"

namespace fs = std::filesystem;
namespace pbs = xe::gpu::vulkan::pipeline_binary_store;

namespace {

int g_failed = 0;

#define CHECK(condition)                                                    \
  do {                                                                      \
    if (!(condition)) {                                                     \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s (%s)\n", __FILE__,      \
                   __LINE__, #condition, g_case.c_str());                   \
      ++g_failed;                                                           \
    }                                                                       \
  } while (0)

std::string g_case;

// Only what the class may use.
struct Functions {
  PFN_vkCreateGraphicsPipelines vkCreateGraphicsPipelines;
  PFN_vkCreatePipelineBinariesKHR vkCreatePipelineBinariesKHR;
  PFN_vkDestroyPipelineBinaryKHR vkDestroyPipelineBinaryKHR;
  PFN_vkGetPipelineBinaryDataKHR vkGetPipelineBinaryDataKHR;
  PFN_vkGetPipelineKeyKHR vkGetPipelineKeyKHR;
  PFN_vkReleaseCapturedPipelineDataKHR vkReleaseCapturedPipelineDataKHR;
};

template <typename Handle>
Handle MakeHandle(uint64_t value) {
  return (Handle)(uintptr_t)(value);
}
template <typename Handle>
uint64_t HandleValue(Handle handle) {
  return uint64_t((uintptr_t)(handle));
}

const VkDevice kDevice = MakeHandle<VkDevice>(0xD0);

struct Binary {
  std::vector<uint8_t> key;
  std::vector<uint8_t> data;
  bool operator==(const Binary& other) const {
    return key == other.key && data == other.data;
  }
};

struct FakeDriver {
  // What it does.
  std::vector<Binary> binaries;
  uint32_t key_size = 20;
  VkResult key_result = VK_SUCCESS;
  VkResult capture_result = VK_SUCCESS;
  VkResult from_binaries_result = VK_SUCCESS;
  VkResult count_result = VK_SUCCESS;
  VkResult binaries_result = VK_SUCCESS;
  // Of the calls for the binaries: how many of them it creates in the end.
  uint32_t created_limit = UINT32_MAX;
  // What it says there are, if not what there is.
  uint32_t count = 0;
  uint32_t failing_binary = UINT32_MAX;
  bool failing_size = false;
  // How much more than needed it asks for.
  size_t extra_size = 0;

  // The create info that it is given for a pipeline must be this one.
  const VkGraphicsPipelineCreateInfo* expected = nullptr;

  // What it was asked: k(ey), c(apture), n(umber), b(inaries), s(ize), d(ata),
  // x (destroy), r(elease), i(mport), p(ipeline from binaries).
  std::string calls;
  uint64_t last_handle = 0x1000;
  struct Pipeline {
    bool captured = false;
    bool released = false;
  };
  std::map<uint64_t, Pipeline> pipelines;
  std::map<uint64_t, size_t> alive;

  bool all_released() const {
    for (const auto& pipeline : pipelines) {
      if (pipeline.second.captured && !pipeline.second.released) return false;
    }
    return true;
  }
};
FakeDriver* g_driver = nullptr;

// Everything but pNext, as it was.
void CheckCreateInfo(const VkGraphicsPipelineCreateInfo& info) {
  const VkGraphicsPipelineCreateInfo& expected = *g_driver->expected;
  VkGraphicsPipelineCreateInfo same = info;
  same.pNext = expected.pNext;
  CHECK(same.sType == expected.sType && same.flags == expected.flags &&
        same.stageCount == expected.stageCount &&
        same.pStages == expected.pStages &&
        same.pVertexInputState == expected.pVertexInputState &&
        same.pDynamicState == expected.pDynamicState &&
        same.layout == expected.layout &&
        same.renderPass == expected.renderPass &&
        same.subpass == expected.subpass &&
        same.basePipelineIndex == expected.basePipelineIndex);
}

VKAPI_ATTR VkResult VKAPI_CALL FakeGetKey(VkDevice device,
                                          const VkPipelineCreateInfoKHR* info,
                                          VkPipelineBinaryKeyKHR* key) {
  FakeDriver& driver = *g_driver;
  driver.calls += 'k';
  CHECK(device == kDevice);
  CHECK(key->sType == VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR && !key->pNext);
  uint8_t id = 0;
  if (info) {
    CHECK(info->sType == VK_STRUCTURE_TYPE_PIPELINE_CREATE_INFO_KHR);
    // VkPipelineCreateInfoKHR-pNext-09604, vkGetPipelineKeyKHR-pNext-09605.
    const auto* pipeline =
        static_cast<const VkGraphicsPipelineCreateInfo*>(info->pNext);
    CHECK(pipeline != nullptr);
    if (pipeline) {
      CheckCreateInfo(*pipeline);
      CHECK(pipeline->pNext == driver.expected->pNext);
      id = uint8_t(pipeline->subpass + 1);
    }
  }
  key->keySize = driver.key_size;
  std::memset(key->key, 0, sizeof(key->key));
  std::memset(key->key, 0xC0 + id, 20);
  return driver.key_result;
}

VKAPI_ATTR VkResult VKAPI_CALL FakeCreatePipelines(
    VkDevice device, VkPipelineCache cache, uint32_t count,
    const VkGraphicsPipelineCreateInfo* info,
    const VkAllocationCallbacks* allocator, VkPipeline* pipeline) {
  FakeDriver& driver = *g_driver;
  CHECK(device == kDevice);
  // vkCreateGraphicsPipelines-pNext-09616 and 09617.
  CHECK(cache == VK_NULL_HANDLE);
  CHECK(count == 1 && !allocator);
  CheckCreateInfo(*info);
  const auto* next = static_cast<const VkBaseInStructure*>(info->pNext);
  CHECK(next != nullptr);
  if (!next) return VK_ERROR_UNKNOWN;
  // Followed by all there was.
  CHECK(next->pNext == driver.expected->pNext);
  bool captured = false;
  VkResult result = VK_ERROR_UNKNOWN;
  if (next->sType == VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO) {
    driver.calls += 'c';
    const auto* flags =
        reinterpret_cast<const VkPipelineCreateFlags2CreateInfo*>(next);
    CHECK(flags->flags == (VkPipelineCreateFlags2(driver.expected->flags) |
                           VK_PIPELINE_CREATE_2_CAPTURE_DATA_BIT_KHR));
    captured = true;
    result = driver.capture_result;
  } else if (next->sType == VK_STRUCTURE_TYPE_PIPELINE_BINARY_INFO_KHR) {
    driver.calls += 'p';
    const auto* binaries =
        reinterpret_cast<const VkPipelineBinaryInfoKHR*>(next);
    // VkPipelineBinaryInfoKHR-binaryCount-09603.
    CHECK(binaries->binaryCount == driver.binaries.size());
    for (uint32_t i = 0; i < binaries->binaryCount; ++i) {
      const auto it =
          driver.alive.find(HandleValue(binaries->pPipelineBinaries[i]));
      CHECK(it != driver.alive.end() && it->second == i);
    }
    result = driver.from_binaries_result;
  } else {
    CHECK(!"known structure");
  }
  if (result != VK_SUCCESS) {
    // As left by a driver that does not clean up.
    *pipeline = MakeHandle<VkPipeline>(0xBAD);
    return result;
  }
  *pipeline = MakeHandle<VkPipeline>(++driver.last_handle);
  driver.pipelines[driver.last_handle].captured = captured;
  return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL FakeCreateBinaries(
    VkDevice device, const VkPipelineBinaryCreateInfoKHR* info,
    const VkAllocationCallbacks* allocator,
    VkPipelineBinaryHandlesInfoKHR* handles) {
  FakeDriver& driver = *g_driver;
  CHECK(device == kDevice && !allocator);
  CHECK(info->sType == VK_STRUCTURE_TYPE_PIPELINE_BINARY_CREATE_INFO_KHR &&
        !info->pNext);
  CHECK(handles->sType == VK_STRUCTURE_TYPE_PIPELINE_BINARY_HANDLES_INFO_KHR &&
        !handles->pNext);
  // VkPipelineBinaryCreateInfoKHR-pKeysAndDataInfo-09619, and 09609: the driver
  // may have no internal cache.
  CHECK(!info->pPipelineCreateInfo);
  CHECK((info->pKeysAndDataInfo != nullptr) !=
        (info->pipeline != VK_NULL_HANDLE));
  if (info->pKeysAndDataInfo) {
    driver.calls += 'i';
    const VkPipelineBinaryKeysAndDataKHR& given = *info->pKeysAndDataInfo;
    CHECK(given.binaryCount == driver.binaries.size() &&
          handles->pipelineBinaryCount == given.binaryCount &&
          handles->pPipelineBinaries);
    for (uint32_t i = 0; i < given.binaryCount; ++i) {
      const VkPipelineBinaryKeyKHR& key = given.pPipelineBinaryKeys[i];
      const VkPipelineBinaryDataKHR& data = given.pPipelineBinaryData[i];
      CHECK(key.sType == VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR &&
            !key.pNext);
      const auto* bytes = static_cast<const uint8_t*>(data.pData);
      const Binary binary = {{key.key, key.key + key.keySize},
                             {bytes, bytes + data.dataSize}};
      CHECK(i < driver.binaries.size() && binary == driver.binaries[i]);
    }
  } else {
    // VkPipelineBinaryCreateInfoKHR-pipeline-09607 and 09608.
    const auto it = driver.pipelines.find(HandleValue(info->pipeline));
    CHECK(it != driver.pipelines.end() && it->second.captured &&
          !it->second.released);
    if (!handles->pPipelineBinaries) {
      driver.calls += 'n';
      handles->pipelineBinaryCount =
          driver.count ? driver.count : uint32_t(driver.binaries.size());
      return driver.count_result;
    }
    driver.calls += 'b';
  }
  uint32_t created = 0;
  while (created < handles->pipelineBinaryCount &&
         created < driver.binaries.size() && created < driver.created_limit) {
    handles->pPipelineBinaries[created] =
        MakeHandle<VkPipelineBinaryKHR>(++driver.last_handle);
    driver.alive[driver.last_handle] = created++;
  }
  handles->pipelineBinaryCount = created;
  return driver.binaries_result;
}

VKAPI_ATTR void VKAPI_CALL
FakeDestroyBinary(VkDevice device, VkPipelineBinaryKHR binary,
                  const VkAllocationCallbacks* allocator) {
  g_driver->calls += 'x';
  // vkDestroyPipelineBinaryKHR-pipelineBinary-09615, and only once.
  CHECK(device == kDevice && !allocator);
  CHECK(g_driver->alive.erase(HandleValue(binary)) == 1);
}

VKAPI_ATTR VkResult VKAPI_CALL FakeGetData(
    VkDevice device, const VkPipelineBinaryDataInfoKHR* info,
    VkPipelineBinaryKeyKHR* key, size_t* size, void* data) {
  FakeDriver& driver = *g_driver;
  driver.calls += data ? 'd' : 's';
  CHECK(device == kDevice);
  CHECK(info->sType == VK_STRUCTURE_TYPE_PIPELINE_BINARY_DATA_INFO_KHR &&
        !info->pNext);
  CHECK(key->sType == VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR && !key->pNext);
  const auto it = driver.alive.find(HandleValue(info->pipelineBinary));
  CHECK(it != driver.alive.end());
  if (it == driver.alive.end()) return VK_ERROR_UNKNOWN;
  if (it->second == driver.failing_binary && driver.failing_size == !data) {
    return VK_ERROR_OUT_OF_HOST_MEMORY;
  }
  const Binary& binary = driver.binaries[it->second];
  key->keySize = uint32_t(binary.key.size());
  std::memcpy(key->key, binary.key.data(), binary.key.size());
  if (!data) {
    *size = binary.data.size() + driver.extra_size;
    return VK_SUCCESS;
  }
  CHECK(*size == binary.data.size() + driver.extra_size);
  if (*size < binary.data.size()) return VK_ERROR_NOT_ENOUGH_SPACE_KHR;
  *size = binary.data.size();
  std::memcpy(data, binary.data.data(), binary.data.size());
  return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL
FakeRelease(VkDevice device, const VkReleaseCapturedPipelineDataInfoKHR* info,
            const VkAllocationCallbacks* allocator) {
  FakeDriver& driver = *g_driver;
  driver.calls += 'r';
  // vkReleaseCapturedPipelineDataKHR-pipeline-09612.
  CHECK(device == kDevice && !allocator);
  CHECK(info->sType ==
            VK_STRUCTURE_TYPE_RELEASE_CAPTURED_PIPELINE_DATA_INFO_KHR &&
        !info->pNext);
  // VkReleaseCapturedPipelineDataInfoKHR-pipeline-09613 and 09618.
  const auto it = driver.pipelines.find(HandleValue(info->pipeline));
  CHECK(it != driver.pipelines.end() && it->second.captured &&
        !it->second.released);
  if (it != driver.pipelines.end()) it->second.released = true;
  return VK_SUCCESS;
}

const Functions kFunctions = {FakeCreatePipelines, FakeCreateBinaries,
                              FakeDestroyBinary,   FakeGetData,
                              FakeGetKey,          FakeRelease};
using Driver = xe::gpu::vulkan::PipelineBinaryDriver<Functions>;

// Of different sizes, keys included, so that no two can be taken for each other.
std::vector<Binary> MakeBinaries(size_t count) {
  std::vector<Binary> binaries(count);
  for (size_t i = 0; i < count; ++i) {
    binaries[i].key.assign(i ? 32 - i % 8 : 32, uint8_t(i + 1));
    binaries[i].data.assign(50 + (i * 37) % 200, uint8_t(0x80 + i));
  }
  return binaries;
}

// A pipeline as the emulator describes them: flags of its own, and a chain.
struct Description {
  VkPipelineRenderingCreateInfo rendering = {
      VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  VkPipelineCreationFeedbackCreateInfo feedback = {
      VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO};
  VkPipelineShaderStageCreateInfo stages[2] = {};
  VkGraphicsPipelineCreateInfo info = {
      VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  explicit Description(uint32_t id = 0) {
    rendering.pNext = &feedback;
    info.pNext = &rendering;
    info.flags = VK_PIPELINE_CREATE_DESCRIPTOR_BUFFER_BIT_EXT |
                 VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT;
    info.stageCount = 2;
    info.pStages = stages;
    info.layout = MakeHandle<VkPipelineLayout>(0x77);
    info.subpass = id;
    info.basePipelineIndex = -1;
  }
  Description(const Description&) = delete;
};

fs::path g_directory;

std::shared_ptr<pbs::Store> OpenStore(const char* name) {
  std::string description;
  std::shared_ptr<pbs::Store> store =
      pbs::Store::Open(g_directory / name, pbs::Header(), {}, description);
  CHECK(store != nullptr);
  return store;
}

void Expect(FakeDriver& driver, const std::string& calls) {
  if (driver.calls != calls) {
    std::fprintf(stderr, "%s: calls %s, expected %s\n", g_case.c_str(),
                 driver.calls.c_str(), calls.c_str());
    ++g_failed;
  }
  CHECK(driver.alive.empty());
  driver.calls.clear();
}

// The steps of the emulator for one pipeline, up to other threads seeing it.
pbs::CreatedFrom Create(pbs::Store& store, FakeDriver& fake, uint32_t id = 0) {
  Description description(id);
  g_driver = &fake;
  fake.expected = &description.info;
  Driver driver(kFunctions, kDevice, description.info);
  const pbs::CreatedFrom from = pbs::CreatePipeline(store, driver);
  CHECK((driver.pipeline() != VK_NULL_HANDLE) ==
        (from != pbs::CreatedFrom::kNothing));
  if (from != pbs::CreatedFrom::kNothing) {
    CHECK(fake.pipelines.count(HandleValue(driver.pipeline())) == 1);
  }
  CHECK(fake.all_released());
  CHECK(description.info.pNext == &description.rendering &&
        description.rendering.pNext == &description.feedback);
  return from;
}

void TestStoredAndCreatedAgain() {
  for (size_t count : {size_t(1), size_t(3), size_t(pbs::kMaxBinaries)}) {
    for (size_t extra : {size_t(0), size_t(23)}) {
      g_case = "again " + std::to_string(count);
      fs::remove(g_directory / "again.pbin");
      FakeDriver fake;
      fake.binaries = MakeBinaries(count);
      fake.extra_size = extra;
      std::string reads;
      for (size_t i = 0; i < count; ++i) reads += "sd";
      const std::string destroys(count, 'x');
      {
        const auto store = OpenStore("again.pbin");
        CHECK(Create(*store, fake) == pbs::CreatedFrom::kCompiler);
        Expect(fake, "kcnb" + reads + destroys + "r");
      }
      const auto store = OpenStore("again.pbin");
      CHECK(Create(*store, fake) == pbs::CreatedFrom::kStoredBinaries);
      Expect(fake, "kip" + destroys);
      CHECK(store->GetStats().loaded == 1 && store->GetStats().dropped == 0);
    }
  }
}

void TestNotCaptured() {
  // Whatever goes wrong once there is a pipeline, it is of use, and what was
  // kept for it is let go of after the last read.
  struct Case {
    const char* name;
    void (*set)(FakeDriver&);
    const char* calls;
  };
  const Case cases[] = {
      {"no count", [](FakeDriver& d) { d.count_result = VK_ERROR_UNKNOWN; },
       "kcnr"},
      {"none", [](FakeDriver& d) { d.binaries.clear(); }, "kcnr"},
      {"too many", [](FakeDriver& d) { d.count = pbs::kMaxBinaries + 1; },
       "kcnr"},
      {"incomplete",
       [](FakeDriver& d) {
         d.binaries_result = VK_INCOMPLETE;
         d.created_limit = 2;
       },
       "kcnbxxr"},
      {"incomplete but all there",
       [](FakeDriver& d) { d.binaries_result = VK_INCOMPLETE; }, "kcnbxxxr"},
      {"fewer than it said", [](FakeDriver& d) { d.count = 4; }, "kcnbxxxr"},
      {"fails half way",
       [](FakeDriver& d) {
         d.binaries_result = VK_ERROR_OUT_OF_HOST_MEMORY;
         d.created_limit = 1;
       },
       "kcnbxr"},
      {"no size",
       [](FakeDriver& d) {
         d.failing_binary = 1;
         d.failing_size = true;
       },
       "kcnbsdsxxxr"},
      {"no data", [](FakeDriver& d) { d.failing_binary = 1; }, "kcnbsdsdxxxr"},
      {"empty", [](FakeDriver& d) { d.binaries[2].data.clear(); }, "kcnbsdsdsxxxr"},
  };
  for (const Case& c : cases) {
    g_case = c.name;
    fs::remove(g_directory / "not.pbin");
    FakeDriver fake;
    fake.binaries = MakeBinaries(3);
    c.set(fake);
    const auto store = OpenStore("not.pbin");
    CHECK(Create(*store, fake) == pbs::CreatedFrom::kCompiler);
    Expect(fake, c.calls);
    CHECK(store->GetStats().entries == 0 && store->GetStats().dropped == 1);
  }
  // No pipeline, nothing to let go of.
  g_case = "does not compile";
  FakeDriver fake;
  fake.binaries = MakeBinaries(3);
  const auto store = OpenStore("not.pbin");
  for (VkResult result : {VK_ERROR_UNKNOWN, VK_PIPELINE_COMPILE_REQUIRED}) {
    fake.capture_result = result;
    CHECK(Create(*store, fake) == pbs::CreatedFrom::kNothing);
    Expect(fake, "kc");
  }
  CHECK(store->GetStats().dropped == 0);
}

void TestStoredNotTaken() {
  g_case = "not taken";
  FakeDriver good;
  good.binaries = MakeBinaries(3);
  for (uint32_t id = 0; id < 3; ++id) {
    const auto store = OpenStore("taken.pbin");
    CHECK(Create(*store, good, id) == pbs::CreatedFrom::kCompiler);
  }
  const auto store = OpenStore("taken.pbin");
  // Short of memory: as without the store, which keeps the binaries.
  for (VkResult result :
       {VK_ERROR_OUT_OF_HOST_MEMORY, VK_ERROR_OUT_OF_DEVICE_MEMORY}) {
    FakeDriver fake;
    fake.binaries = good.binaries;
    fake.binaries_result = result;
    fake.created_limit = 2;
    CHECK(Create(*store, fake) == pbs::CreatedFrom::kNothing);
    Expect(fake, "kixx");
    fake.binaries_result = VK_SUCCESS;
    fake.created_limit = UINT32_MAX;
    fake.from_binaries_result = result;
    CHECK(Create(*store, fake) == pbs::CreatedFrom::kNothing);
    Expect(fake, "kipxxx");
  }
  // Refused, at either step: compiled and stored again.
  FakeDriver missing;
  missing.binaries = good.binaries;
  missing.from_binaries_result = VK_ERROR_UNKNOWN;
  CHECK(Create(*store, missing, 0) == pbs::CreatedFrom::kCompiler);
  Expect(missing, "kipxxxcnbsdsdsdxxxr");
  missing.binaries_result = VK_PIPELINE_BINARY_MISSING_KHR;
  missing.created_limit = 0;
  CHECK(Create(*store, missing, 1) == pbs::CreatedFrom::kCompiler);
  Expect(missing, "kicnbr");
  good.calls.clear();
  CHECK(Create(*store, good, 0) == pbs::CreatedFrom::kStoredBinaries);
  Expect(good, "kipxxx");
}

void TestKeys() {
  g_case = "keys";
  FakeDriver fake;
  g_driver = &fake;
  Description description(4);
  fake.expected = &description.info;
  pbs::Key global, own;
  CHECK(Driver::GetKey(kFunctions, kDevice, nullptr, global));
  CHECK(Driver(kFunctions, kDevice, description.info).GetKey(own));
  uint8_t bytes[20];
  std::memset(bytes, 0xC0, sizeof(bytes));
  CHECK(global == pbs::Key::From(bytes, sizeof(bytes)));
  std::memset(bytes, 0xC5, sizeof(bytes));
  CHECK(own == pbs::Key::From(bytes, sizeof(bytes)));
  for (uint32_t size : {0u, 33u}) {
    fake.key_size = size;
    CHECK(!Driver::GetKey(kFunctions, kDevice, nullptr, global));
  }
  fake.key_size = 20;
  fake.key_result = VK_ERROR_OUT_OF_HOST_MEMORY;
  CHECK(!Driver::GetKey(kFunctions, kDevice, nullptr, global));
}

}  // namespace

int main() {
  g_directory = fs::temp_directory_path() /
                ("pipeline_binary_driver_" +
                 std::to_string(std::chrono::steady_clock::now()
                                    .time_since_epoch()
                                    .count()));
  fs::create_directories(g_directory);
  TestStoredAndCreatedAgain();
  TestNotCaptured();
  TestStoredNotTaken();
  TestKeys();
  std::error_code ec;
  fs::remove_all(g_directory, ec);
  if (g_failed) {
    std::fprintf(stderr, "v060_pipeline_binary_driver_test: %d failed\n",
                 g_failed);
    return 1;
  }
  std::printf("v060_pipeline_binary_driver_test: PASS\n");
  return 0;
}
