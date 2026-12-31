module;

#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "renderer/FrameRetireQueue.hpp"

export module kataglyphis.vulkan.ssao_stage;

import kataglyphis.vulkan.bloom_stage;
import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis::VulkanRendererInternals {

// OxidANT's ssao.slang at half size; the lit passes bring it up (gtao_upsample) and darken their ambient light by it.
class SsaoStage
{
  public:
    // The occlusion, the nearness that tells its surface from the one behind it, and the sun past contact shadows.
    static constexpr vk::Format kFormat = vk::Format::eR16G16B16A16Sfloat;

    SsaoStage();

    SsaoStage(const SsaoStage &) = delete;
    SsaoStage &operator=(const SsaoStage &) = delete;

    // The pool records the one-off clear of the white texel that stands in for the occlusion.
    void init(const std::shared_ptr<VulkanDevice> &in_device, vk::CommandPool commandPool, uint32_t in_imageCount);
    // At a new scene extent or image count; released targets stay released.
    void recreateFrameResources(const RetireSink &retire, vk::Extent2D sceneExtent, uint32_t in_imageCount);
    void shaderHotReload();

    // The occlusion as ssao.slang writes it and its blur, which exist only while SSAO runs; the ways with bent normals.
    struct Targets
    {
        std::unique_ptr<Kataglyphis::Texture> raw;
        std::unique_ptr<Kataglyphis::Texture> blurred;
        std::unique_ptr<Kataglyphis::Texture> rawWay;
        std::unique_ptr<Kataglyphis::Texture> way;
    };
    [[nodiscard]] bool hasTargets() const { return targets.blurred != nullptr; }
    [[nodiscard]] bool hasWay() const { return targets.way != nullptr; }
    // At half the scene extent; a frame that has them writes all of them before it reads one.
    void createTargets(vk::Extent2D sceneExtent, bool bentNormals);
    // Handed out, so the frames in flight that still read them can finish first.
    [[nodiscard]] Targets takeTargets() { return std::exchange(targets, Targets{}); }

    // Reads the depth in eShaderReadOnlyOptimal; leaves the blurred occlusion there for the lit fragments.
    // `radius` is how far away an occluder still hides the sky, in scene units; `sun` as SsaoUniforms::sun.
    void recordCommands(vk::CommandBuffer commandBuffer,
      uint32_t imageIndex,
      vk::ImageView depthView,
      const glm::mat4 &projection,
      float radius,
      const glm::vec4 &sun);

    // What the lit passes bind, in eShaderReadOnlyOptimal: without targets one white texel, which hides nothing.
    [[nodiscard]] Kataglyphis::Texture &boundOcclusion() const
    { return targets.blurred != nullptr ? *targets.blurred : *unoccluded; }
    // The way the hidden light came from, or the same texel, which nobody reads without bent normals.
    [[nodiscard]] Kataglyphis::Texture &boundWay() const { return hasWay() ? *targets.way : *unoccluded; }
    // Every half-resolution target, for the scene-target footprint.
    [[nodiscard]] std::array<Kataglyphis::Texture *, 4> targetTextures() const
    { return { targets.raw.get(), targets.blurred.get(), targets.rawWay.get(), targets.way.get() }; }

    void cleanUp();

    ~SsaoStage();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };

    vk::Extent2D extent{};
    uint32_t imageCount{ 0 };
    Targets targets;
    std::unique_ptr<Kataglyphis::Texture> unoccluded;
    std::vector<VulkanBuffer> uniforms{};
    // An occlusion and a blur set per swapchain image: a frame writes its own, which nothing in flight binds.
    DescriptorSetGroup descriptors;

    vk::PipelineLayout pipelineLayout{};
    vk::Pipeline occlusionPipeline{};
    vk::Pipeline blurPipeline{};
    vk::Pipeline bentPipeline{};
    vk::Pipeline bentBlurPipeline{};

    void createSets(uint32_t in_imageCount);
    void writeSets(uint32_t imageIndex, vk::ImageView depthView);
    void createPipelines();
    void destroyPipelines();
    [[nodiscard]] bool ready(uint32_t imageIndex) const;
};

}// namespace Kataglyphis::VulkanRendererInternals
