module;

#include <cstdint>
#include <memory>

#include <glm/glm.hpp>
#include <vulkan/vulkan.hpp>

#include "scene/sky_box/SkyBaker.hpp"
#include "scene/sky_box/SkyboxFaces.hpp"

module kataglyphis.vulkan.computed_sky;

namespace Kataglyphis {

ComputedSky::ComputedSky() = default;

ComputedSky::~ComputedSky() { cleanUp(); }

void ComputedSky::init(const std::shared_ptr<VulkanDevice> &device, vk::CommandPool commandPool, uint32_t imageCount)
{ table.init(device, commandPool, "computed sky table", { kSkyTableWidth, kSkyTableHeight }, imageCount); }

void ComputedSky::createFrameResources(uint32_t imageCount) { table.createFrameResources(imageCount); }

bool ComputedSky::follow(const SkyInputs &inputs)
{
    const bool another = baker.follow(inputs);
    if (another) { ++bakedSkies; }
    return another;
}

void ComputedSky::recordUpload(vk::CommandBuffer commandBuffer, uint32_t imageIndex)
{ table.recordUpload(commandBuffer, imageIndex, baker.texels()); }

float ComputedSky::bakedYaw(glm::vec3 lightTravelDirection)
{ return photoSkyYaw(glm::vec3(1.0F, 0.0F, 0.0F), -lightTravelDirection); }

void ComputedSky::cleanUp() { table.cleanUp(); }

}// namespace Kataglyphis
