module;

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.uploaded_table;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis {

// A table of four floats a texel that the CPU makes and shaders load from: OxidANT's skies.
class UploadedTable
{
  public:
    UploadedTable();
    UploadedTable(const UploadedTable &) = delete;
    UploadedTable &operator=(const UploadedTable &) = delete;

    // Creates the table black and sampleable, so every descriptor set can name it before its first upload; name is a literal.
    void init(const std::shared_ptr<VulkanDevice> &device,
      vk::CommandPool commandPool,
      const char *name,
      vk::Extent2D size,
      uint32_t imageCount);
    // One staging buffer per swapchain image; again whenever the image count changes.
    void createFrameResources(uint32_t imageCount);

    // Copies texels, four floats each and row by row, over the whole table and leaves it to be sampled from every stage.
    void recordUpload(vk::CommandBuffer commandBuffer, uint32_t imageIndex, std::span<const float> texels);

    // Null before init().
    [[nodiscard]] vk::ImageView getView() const { return view; }

    void cleanUp();

    ~UploadedTable();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };
    const char *name{ nullptr };
    vk::Extent2D size{};
    Texture table;
    vk::ImageView view{};
    std::vector<VulkanBuffer> staging{};
};

}// namespace Kataglyphis
