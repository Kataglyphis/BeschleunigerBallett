module;

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <vulkan/vulkan.hpp>

#include "renderer/DebugLines.hpp"

export module kataglyphis.vulkan.debug_line_pass;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.device;

export namespace Kataglyphis::VulkanRendererInternals {

// The debug lines over either raster path's picture. Nothing of it is made before the first frame that has a line.
class DebugLinePass
{
  public:
    DebugLinePass();

    DebugLinePass(const DebugLinePass &) = delete;
    DebugLinePass &operator=(const DebugLinePass &) = delete;

    void init(const std::shared_ptr<VulkanDevice> &in_device, vk::Format colorFormat, vk::Format depthFormat);
    // The next frame with a line makes the pipelines anew.
    void shaderHotReload();

    // The lines the image's next frame draws, two ends each; the GPU must be done with the image's last one.
    void setLines(std::uint32_t imageIndex, std::span<const DebugLineEnd> ends);
    [[nodiscard]] std::size_t lineCount(std::uint32_t imageIndex) const;

    // Last inside a pass of init()'s formats at `samples` with the scene's depth attached, which the lines test and never
    // write: whole before the scene, faint behind it.
    void recordCommands(vk::CommandBuffer commandBuffer, std::uint32_t imageIndex, vk::SampleCountFlagBits samples);

    void cleanUp();

    ~DebugLinePass();

  private:
    // Every sample of a line is before the scene or behind it, never both.
    struct Pipelines
    {
        vk::Pipeline before{};
        vk::Pipeline behind{};
    };
    struct FrameLines
    {
        VulkanBuffer ends;
        // How many it has room for, and how many this frame has.
        std::size_t capacity = 0;
        std::size_t count = 0;
    };

    std::shared_ptr<VulkanDevice> device{ nullptr };
    vk::Format color_format{ vk::Format::eUndefined };
    vk::Format depth_format{ vk::Format::eUndefined };
    vk::PipelineLayout pipelineLayout{};
    Pipelines singleSampled{};
    Pipelines multisampled{};
    std::vector<FrameLines> frames;

    [[nodiscard]] vk::Pipeline createPipeline(vk::SampleCountFlagBits samples, bool behind) const;
    void ensurePipelines(Pipelines &pipelines, vk::SampleCountFlagBits samples);
    void destroyPipelines();
};

}// namespace Kataglyphis::VulkanRendererInternals
