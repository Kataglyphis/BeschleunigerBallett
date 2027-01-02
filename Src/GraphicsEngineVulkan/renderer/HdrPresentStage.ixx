module;

#include <array>
#include <cstdint>
#include <memory>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "vulkan_base/SwapchainChoices.hpp"

export module kataglyphis.vulkan.hdr_present_stage;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.gui_overlay;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis::VulkanRendererInternals {

// The last pass on an HDR surface: post's or FXAA's sixteen-bit picture and the editor, drawn alone, meet here.
class HdrPresentStage
{
  public:
    HdrPresentStage();

    HdrPresentStage(const HdrPresentStage &) = delete;
    HdrPresentStage &operator=(const HdrPresentStage &) = delete;

    // The editor keeps the SDR format its pipeline was built for.
    void init(const std::shared_ptr<VulkanDevice> &in_device, vk::Format in_editor_format, uint32_t swapchainImages);
    // The pictures exist only while the output takes HDR; the caller drained the device.
    void recreateFrameResources(vk::Extent2D extent, vk::Format outputFormat, uint32_t swapchainImages);
    void shaderHotReload();

    // What the frame's tonemap draws into instead of the surface; it leaves it for sampling.
    [[nodiscard]] OutputTarget sceneTarget() const;
    // Both pictures, for the scene-target footprint; null while the output is SDR.
    [[nodiscard]] std::array<Kataglyphis::Texture *, 2> targetTextures() const { return { scene.get(), editor.get() }; }

    // The editor where `surface` shows one, then both pictures into `surface`, whose paper white is `white`.
    void recordCommands(vk::CommandBuffer commandBuffer, uint32_t imageIndex, const OutputTarget &surface, float white);

    void cleanUp();

    ~HdrPresentStage();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };
    vk::Format editorFormat{ vk::Format::eUndefined };
    vk::Extent2D pictureExtent{};

    // One of each for every frame in flight: the barriers into them wait out the last frame's present pass.
    std::unique_ptr<Kataglyphis::Texture> scene{};
    std::unique_ptr<Kataglyphis::Texture> editor{};
    std::vector<VulkanBuffer> uniforms{};
    DescriptorSetGroup descriptors;
    vk::Pipeline pipeline{};
    vk::PipelineLayout pipelineLayout{};

    void createSets(uint32_t swapchainImages);
    void releaseTargets();
    void createPipeline();
    void recordEditor(vk::CommandBuffer commandBuffer, const OutputTarget &surface);
};
}// namespace Kataglyphis::VulkanRendererInternals
