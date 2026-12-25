module;

#include <cstdint>
#include <memory>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan.hpp>

#include "common/Fog.hpp"
#include "scene/sky_box/SkyBaker.hpp"

export module kataglyphis.vulkan.computed_sky;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.uploaded_table;

export namespace Kataglyphis {

// The sky OxidANT computes from the air into one small table, on the CPU and not before the sky first shows.
class ComputedSky
{
  public:
    ComputedSky();
    ComputedSky(const ComputedSky &) = delete;
    ComputedSky &operator=(const ComputedSky &) = delete;

    // Creates the table, sampleable though unwritten, so every descriptor set can name it before the sky first shows.
    void init(const std::shared_ptr<VulkanDevice> &device, vk::CommandPool commandPool, uint32_t imageCount);
    // One staging buffer per swapchain image; again whenever the image count changes.
    void createFrameResources(uint32_t imageCount);

    // Bakes the sky for inputs, on the CPU alone and so before init() too; whether recordUpload() has a new one to copy.
    bool follow(const SkyInputs &inputs);
    // Copies the last baked sky into the table and leaves it to be sampled from every stage.
    void recordUpload(vk::CommandBuffer commandBuffer, uint32_t imageIndex);

    [[nodiscard]] glm::vec3 sunlight() const { return baker.sunlight(); }
    [[nodiscard]] CloudAmbient ambient() const { return baker.ambient(); }
    [[nodiscard]] FarAir farAir(float distance) const { return baker.farAir(distance); }
    // The path tracer's cells of the last baked sky, in the maps' frame; empty without a bright part.
    [[nodiscard]] std::vector<float> skyCells() const { return baker.skyCells(); }
    // The yaw about up that turns the maps, which are baked under a sun towards +X, under the light: SkyBox::skyYaw's twin.
    [[nodiscard]] static float bakedYaw(glm::vec3 lightTravelDirection);
    // Counts the skies follow() baked: another number is another sky.
    [[nodiscard]] uint32_t revision() const { return bakedSkies; }
    // Null before init().
    [[nodiscard]] vk::ImageView getTableView() const { return table.getView(); }

    void cleanUp();

    ~ComputedSky();

  private:
    SkyBaker baker;
    uint32_t bakedSkies{ 0 };
    UploadedTable table;
};

}// namespace Kataglyphis
