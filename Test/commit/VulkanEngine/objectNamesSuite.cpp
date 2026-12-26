// Every object a rendered frame creates carries a name, so a capture and a validation message say what it is.

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "ScopedDispatchFault.hpp"

// Last: it imports the engine.
#include "GoldenRenderHarness.hpp"

import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.gltf_loader;
import kataglyphis.vulkan.model;
import kataglyphis.vulkan.renderer;

using namespace Kataglyphis::TestSupport::GoldenRender;
using Kataglyphis::TestSupport::DispatchFault;
using Kataglyphis::TestSupport::ScopedDispatchFault;

namespace {

// Records every name the engine gives, from any thread: a model's textures are named on its upload thread.
class NameRecorder final : public Kataglyphis::debug::ObjectNameObserver
{
  public:
    void deviceLoaded(vk::Device device) override
    {
        const std::scoped_lock lock(mutex);
        devices.insert(static_cast<VkDevice>(device));
    }

    void objectNamed(vk::ObjectType type, std::uint64_t handle, const char *name) override
    {
        const std::scoped_lock lock(mutex);
        names[{ type, handle }] = name;
        if (type == vk::ObjectType::ePipelineLayout) { layoutNames[handle].insert(name); }
    }

    // Pipelines share a layout, so a layout renamed by each pipeline ends up with whichever was built last.
    [[nodiscard]] std::map<std::uint64_t, std::set<std::string>> pipelineLayoutNames() const
    {
        const std::scoped_lock lock(mutex);
        return layoutNames;
    }

    [[nodiscard]] std::map<std::pair<vk::ObjectType, std::uint64_t>, std::string> recorded() const
    {
        const std::scoped_lock lock(mutex);
        return names;
    }

    [[nodiscard]] bool loaded(vk::Device device) const
    {
        const std::scoped_lock lock(mutex);
        return devices.contains(static_cast<VkDevice>(device));
    }

  private:
    mutable std::mutex mutex;
    std::set<VkDevice> devices;
    std::map<std::pair<vk::ObjectType, std::uint64_t>, std::string> names;
    std::map<std::uint64_t, std::set<std::string>> layoutNames;
};

// VMA's detailed map lists each allocation with its Type, Size and Usage; a named one also carries Name.
void collectUnnamedAllocations(const nlohmann::json &node, std::size_t &allocations, std::vector<std::string> &unnamed)
{
    if (node.is_array()) {
        for (const nlohmann::json &child : node) { collectUnnamedAllocations(child, allocations, unnamed); }
        return;
    }
    if (!node.is_object()) { return; }
    if (node.contains("Type") && node.contains("Size") && node.contains("Usage") && node["Type"] != "FREE") {
        ++allocations;
        if (!node.contains("Name") || node["Name"].get<std::string>().empty()) { unnamed.push_back(node.dump()); }
        return;
    }
    for (const auto &item : node.items()) { collectUnnamedAllocations(item.value(), allocations, unnamed); }
}

void renderEveryMode(EngineHarness &engine)
{
    auto &renderer_vars = engine.useForwardRaster();
    renderer_vars.bloom_strength = 0.5F;
    renderer_vars.ssao_strength = 0.5F;
    renderer_vars.auto_exposure = true;
    engine.render_frames(WARMUP_FRAMES);
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    renderer_vars.bent_normals = true;
    renderer_vars.reflections = true;
    engine.render_frames(SETTLE_FRAMES);
    if (engine.renderer->supportsHardwareRaytracing()) {
        renderer_vars.traced_shadows = true;
        renderer_vars.traced_ao = true;
        engine.render_frames(SETTLE_FRAMES);
    }
    if (!engine.renderer->tracesRays()) { return; }
    renderer_vars.raytracing = true;
    engine.render_frames(SETTLE_FRAMES);
    // One path per pixel and bounce: the frame's objects are measured, not its image.
    renderer_vars.raytracing = false;
    renderer_vars.pathTracing = true;
    renderer_vars.pathTracingSamplesPerPixel = 1;
    renderer_vars.pathTracingMaxBounces = 1;
    engine.render_frames(SETTLE_FRAMES);
}

}// namespace

TEST(Integration, EveryObjectOfARenderedFrameCarriesAName)
{
    SKIP_WITHOUT_GPU();

    NameRecorder recorder;
    const Kataglyphis::debug::ScopedObjectNameObserver observing(&recorder);
    // A textured card: it brings a model texture, its sampler and, where tracing runs, a BLAS.
    const ScopedModelOverride card(MASK_CARD_MODEL);
    EngineHarness engine;
    renderEveryMode(engine);

    const vk::Device device = engine.renderer->sharedDevice()->getLogicalDevice();
    EXPECT_TRUE(recorder.loaded(device)) << "the device never told the observer its functions loaded";
    const auto names = recorder.recorded();
    if (!Kataglyphis::debug::namesAvailable()) {
        EXPECT_TRUE(names.empty()) << "a name went out although no device loaded vkSetDebugUtilsObjectNameEXT";
        return;
    }

    std::map<vk::ObjectType, std::size_t> per_kind;
    for (const auto &[key, name] : names) {
        ++per_kind[key.first];
        EXPECT_FALSE(name.empty()) << vk::to_string(key.first) << " named with an empty name";
        EXPECT_LT(name.size(), Kataglyphis::debug::ObjectNameText{}.size() - 1U)
          << '"' << name << "\" fills the name buffer, so it was probably cut short";
    }
    std::vector<vk::ObjectType> kinds = { vk::ObjectType::eDevice,
        vk::ObjectType::eQueue,
        vk::ObjectType::ePipelineCache,
        vk::ObjectType::eSwapchainKHR,
        vk::ObjectType::eBuffer,
        vk::ObjectType::eImage,
        vk::ObjectType::eImageView,
        vk::ObjectType::eSampler,
        vk::ObjectType::eShaderModule,
        vk::ObjectType::ePipelineLayout,
        vk::ObjectType::ePipeline,
        vk::ObjectType::eDescriptorSetLayout,
        vk::ObjectType::eDescriptorPool,
        vk::ObjectType::eDescriptorSet,
        vk::ObjectType::eCommandPool,
        vk::ObjectType::eCommandBuffer,
        vk::ObjectType::eFence,
        vk::ObjectType::eSemaphore };
    if (engine.feedback.gpuTimings.supported) { kinds.push_back(vk::ObjectType::eQueryPool); }
    if (engine.renderer->supportsHardwareRaytracing()) {
        kinds.push_back(vk::ObjectType::eAccelerationStructureKHR);
        EXPECT_TRUE(engine.feedback.tracingReady) << "the card never got a TLAS, so no acceleration structure was made";
    }
    for (const vk::ObjectType kind : kinds) {
        EXPECT_GT(per_kind[kind], 0U) << "no " << vk::to_string(kind) << " carries a name";
    }
    for (const auto &[handle, layout_names] : recorder.pipelineLayoutNames()) {
        std::string joined;
        for (const std::string &name : layout_names) { joined += '"' + name + "\" "; }
        EXPECT_EQ(layout_names.size(), 1U) << "a pipeline layout was named " << joined;
    }

    // Every buffer and image the engine holds is a VMA allocation, and VMA's statistics list each with its name.
    char *stats = nullptr;
    vmaBuildStatsString(engine.renderer->sharedDevice()->getVmaAllocator(), &stats, VK_TRUE);
    ASSERT_NE(stats, nullptr);
    const nlohmann::json map = nlohmann::json::parse(stats, nullptr, false);
    vmaFreeStatsString(engine.renderer->sharedDevice()->getVmaAllocator(), stats);
    ASSERT_FALSE(map.is_discarded()) << "VMA's statistics are not JSON";
    std::size_t allocations = 0;
    std::vector<std::string> unnamed;
    collectUnnamedAllocations(map, allocations, unnamed);
    EXPECT_GT(allocations, 20U) << "the walk found almost no allocations, so it no longer reads VMA's map";
    for (const std::string &allocation : unnamed) { ADD_FAILURE() << "an unnamed allocation: " << allocation; }
}

// The backend creates its objects itself and names none, so a capture showed the editor's draws without a word.
TEST(Integration, TheEditorsOwnObjectsCarryNames)
{
    SKIP_WITHOUT_GPU();

    NameRecorder recorder;
    const Kataglyphis::debug::ScopedObjectNameObserver observing(&recorder);
    const ScopedModelOverride card(MASK_CARD_MODEL);
    EngineHarness engine;
    // The vertex and index buffers exist once the editor drew, and a font size's texture once it is needed.
    engine.gui->setOverlayVisible(true);
    engine.render_frames(SETTLE_FRAMES);
    if (!Kataglyphis::debug::namesAvailable()) { GTEST_SKIP() << "no device loaded vkSetDebugUtilsObjectNameEXT"; }

    std::set<std::pair<vk::ObjectType, std::string>> given;
    for (const auto &[key, name] : recorder.recorded()) { given.emplace(key.first, name); }
    const std::vector<std::pair<vk::ObjectType, std::string>> expected = {
        { vk::ObjectType::eBuffer, "imgui vertices" },
        { vk::ObjectType::eBuffer, "imgui indices" },
        { vk::ObjectType::eBuffer, "imgui upload" },
        { vk::ObjectType::eDeviceMemory, "imgui" },
        { vk::ObjectType::eImage, "imgui texture" },
        { vk::ObjectType::eImageView, "imgui texture" },
        { vk::ObjectType::eSampler, "imgui linear" },
        { vk::ObjectType::eSampler, "imgui nearest" },
        { vk::ObjectType::eShaderModule, "imgui" },
        { vk::ObjectType::eDescriptorSetLayout, "imgui" },
        { vk::ObjectType::eDescriptorSet, "imgui" },
        { vk::ObjectType::ePipelineLayout, "imgui layout" },
        { vk::ObjectType::ePipeline, "imgui" },
        { vk::ObjectType::eCommandPool, "imgui uploads" },
        { vk::ObjectType::eCommandBuffer, "imgui uploads" },
    };
    for (const auto &[type, name] : expected) {
        EXPECT_TRUE(given.contains({ type, name })) << "no " << vk::to_string(type) << " is called \"" << name << '"';
    }
}

// Every mesh's buffers shared four names, so a capture could not tell which mesh a draw read.
TEST(Integration, AMeshsBuffersAreNamedByItsPlaceInTheModel)
{
    SKIP_WITHOUT_GPU();

    constexpr std::size_t kMeshes = 3;
    const auto cubes = write_gltf_variant(
      "Models/GltfTest/cube_textured.gltf", "kataglyphis_three_mesh_cube.gltf", [](nlohmann::json &gltf) {
          const nlohmann::json primitive = gltf["meshes"][0]["primitives"][0];
          for (std::size_t copy = 1; copy < kMeshes; ++copy) { gltf["meshes"][0]["primitives"].push_back(primitive); }
      });
    ASSERT_TRUE(cubes.has_value()) << "could not write the three-mesh cube";

    const ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness engine;
    if (!Kataglyphis::debug::namesAvailable()) { GTEST_SKIP() << "no device loaded vkSetDebugUtilsObjectNameEXT"; }
    const std::shared_ptr<Kataglyphis::VulkanDevice> device = engine.renderer->sharedDevice();
    vk::CommandPoolCreateInfo pool_info{};
    pool_info.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
    pool_info.queueFamilyIndex = static_cast<uint32_t>(device->getQueueFamilies().graphics_family);
    auto [pool_result, pool] = device->getLogicalDevice().createCommandPoolUnique(pool_info);
    ASSERT_EQ(pool_result, vk::Result::eSuccess);

    NameRecorder recorder;
    const Kataglyphis::debug::ScopedObjectNameObserver observing(&recorder);
    Kataglyphis::GltfLoader loader(device, pool.get());
    const std::shared_ptr<Kataglyphis::Model> model = loader.loadModel(cubes->string());
    ASSERT_NE(model, nullptr) << "the three-mesh cube did not load";
    ASSERT_EQ(model->getMeshCount(), kMeshes);
    const auto names = recorder.recorded();
    const auto name_of = [&names](vk::Buffer buffer) {
        const auto named =
          names.find({ vk::ObjectType::eBuffer, reinterpret_cast<std::uint64_t>(static_cast<VkBuffer>(buffer)) });
        return named == names.end() ? std::string("nothing") : named->second;
    };
    for (std::size_t mesh = 0; mesh < kMeshes; ++mesh) {
        const std::string index = std::to_string(mesh);
        EXPECT_EQ(name_of(model->getMesh(mesh)->getVertexBuffer()), "mesh vertices " + index);
        EXPECT_EQ(name_of(model->getMesh(mesh)->getIndexBuffer()), "mesh indices " + index);
    }
    model->cleanUp();
}

// The enhanced setDebugUtilsObjectNameEXT asserted on a failure, so a name the driver refused aborted a Debug build.
TEST(ObjectNamesUnit, ANameTheDriverRefusesReturnsFalseAndReachesNoObserver)
{
    NameRecorder recorder;
    const Kataglyphis::debug::ScopedObjectNameObserver observing(&recorder);
    // The fault answers every call, so no driver sees the made-up handles.
    const ScopedDispatchFault refused(DispatchFault::SetObjectName, 0, VK_ERROR_OUT_OF_HOST_MEMORY);
    const vk::Device device(reinterpret_cast<VkDevice>(std::uintptr_t{ 0x10 }));
    EXPECT_FALSE(Kataglyphis::debug::setObjectName(device, vk::ObjectType::eBuffer, 0x20U, "refused"));
    EXPECT_EQ(refused.calls(), 1) << "the name never reached the dispatcher";
    EXPECT_TRUE(recorder.recorded().empty()) << "the observer heard of a name the driver refused";
}
