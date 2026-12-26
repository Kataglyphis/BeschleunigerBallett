module;

#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <span>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "scene/sky_box/CloudAmbient.hpp"
#include "scene/sky_box/PhotoLight.hpp"
#include "scene/sky_box/SkyUniforms.hpp"

export module kataglyphis.vulkan.sky_box;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.command_buffer_manager;
import kataglyphis.vulkan.descriptor_set_group;

export namespace Kataglyphis {
// OxidANT's sky.slang drawn into the HDR scene target, which post tonemaps with the scene.
class SkyBox
{
  public:
    SkyBox();

    SkyBox(const SkyBox &) = delete;
    SkyBox &operator=(const SkyBox &) = delete;

    // skyTable is ComputedSky's, sampled in eShaderReadOnlyOptimal while the uniforms ask for the computed sky.
    void init(const std::shared_ptr<VulkanDevice> &device,
      vk::CommandPool commandPool,
      uint32_t imageCount,
      vk::ImageView skyTable);

    // colorFormat: the HDR target; depthFormat: the raster passes' depth attachment. Kept for shaderHotReload().
    void createGraphicsPipelines(vk::Format colorFormat, vk::Format depthFormat);
    void shaderHotReload();
    // One uniform buffer and descriptor set per swapchain image; again whenever the image count changes.
    void createFrameResources(uint32_t imageCount);
    void uploadUniforms(uint32_t imageIndex, const SkyUniforms &uniforms);
    // FogStage's volume, before the image's first draw and whenever it is another; the image's last frame must be done.
    void bindFogVolume(uint32_t imageIndex, vk::ImageView volume);

    // Inside a raster pass with its depth attached: level with a cleared one only, so it fills what no surface covered.
    // Samples are the pass's: above one, each no surface covered takes the sky, by a pipeline made at the first use.
    void recordRasterDraw(vk::CommandBuffer commandBuffer, uint32_t imageIndex, vk::SampleCountFlagBits samples);
    // A ray-traced frame's target in eGeneral, its alpha what the camera ray's surfaces cover, its colour theirs alone:
    // fills the rest, behind thin glass too, and leaves the target for post to sample.
    void recordTracedDraw(vk::CommandBuffer commandBuffer,
      uint32_t imageIndex,
      vk::Image target,
      vk::ImageView targetView,
      vk::Extent2D extent) const;

    void cleanUp();

    // Null until init(); the path tracer's bounces sample the same cubemap.
    Kataglyphis::Texture *getCubeMapTexture() const { return cubeMapTexture.get(); }

    // The uploaded faces' side in texels; 0 before an upload succeeded.
    uint32_t getCubeFaceSize() const { return cubeFaceSize; }

    // The uploaded faces' hash, which keys the IBL bake's cache; none while kAmbientBakeCacheVariable is unset.
    [[nodiscard]] std::optional<std::uint64_t> getCubeFacesHash() const { return cubeFacesHash; }

    // The loaded faces' hemisphere means, computed once per load; the analytic sky's when no faces loaded.
    const CloudAmbient &getCloudAmbient() const { return cloudAmbient; }

    // No skybox faces loaded, so the cubemap holds OxidANT's procedural sky.
    bool usesAnalyticSky() const { return analyticSky; }

    // The yaw about up that turns the photo's sun under the light, given the light's travel direction as makeSkyUniforms
    // takes it; zero without a sun, so an analytic or sunless sky draws as before.
    [[nodiscard]] float skyYaw(glm::vec3 lightTravelDirection) const;

    // The sunlit ground under a loaded photo, whose own is dark; none under the analytic sky, which holds one.
    [[nodiscard]] glm::vec3 groundLight(glm::vec3 lightTravelDirection, glm::vec3 sunlight) const;

    // The path tracer's cells of a loaded photo over ground of this radiance; none under the analytic sky, which is even.
    [[nodiscard]] std::vector<float> skyCells(glm::vec3 ground) const { return photoLight.skyCells(ground); }

    ~SkyBox();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };

    std::unique_ptr<Kataglyphis::Texture> cubeMapTexture;
    vk::ImageView skyTable{};
    CloudAmbient cloudAmbient{};
    bool analyticSky{ false };
    uint32_t cubeFaceSize{ 0 };
    std::optional<std::uint64_t> cubeFacesHash{};
    PhotoLight photoLight;
    // The loaded photo's sun, when it shows one: the sky turns the photo so this sits under the light.
    std::optional<glm::vec3> photoSun{};

    std::vector<VulkanBuffer> uniformBuffers{};
    DescriptorSetGroup descriptors;
    vk::Pipeline rasterPipeline{};
    vk::Pipeline multisampledPipeline{};
    vk::Pipeline tracedPipeline{};
    vk::PipelineLayout pipelineLayout{};
    vk::Format colorFormat{ vk::Format::eUndefined };
    vk::Format depthFormat{ vk::Format::eUndefined };

    void loadCubeMap(vk::CommandPool commandPool);
    void loadAnalyticSky(vk::CommandPool commandPool);
    bool uploadCubeMapFaces(vk::CommandPool commandPool,
      uint32_t width,
      uint32_t height,
      std::span<const unsigned char *const, 6> faceData);
    void writeCubeMapDescriptors();
    [[nodiscard]] vk::Pipeline createRasterPipeline(vk::SampleCountFlagBits samples) const;
    // Every pipeline over pipelineLayout but rasterPipeline.
    void destroyDerivedPipelines();
    void recordDraw(vk::CommandBuffer commandBuffer, vk::Pipeline pipeline, uint32_t imageIndex) const;
};
}// namespace Kataglyphis
