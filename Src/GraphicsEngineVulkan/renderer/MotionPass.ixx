module;

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan.hpp>

#include "renderer/LevelOfDetail.hpp"
#include "renderer/MotionUniforms.hpp"

export module kataglyphis.vulkan.motion_pass;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis::VulkanRendererInternals {

// One opaque mesh that moved by itself since the last resolved frame, or one place of a shared mesh that did.
struct MovedDraw
{
    const Kataglyphis::Mesh *mesh = nullptr;
    // Buffers as the draw binds them; `last` holds three floats a vertex for a posed mesh, else it is the mesh's own.
    vk::Buffer vertices{};
    vk::Buffer indices{};
    vk::Buffer last{};
    vk::DeviceSize lastOffset = 0;
    // The level of detail the frame drew.
    MeshSlice slice{};
    bool posed = false;
    glm::mat4 model{ 1.0F };
    glm::mat4 lastModel{ 1.0F };
};

// Every model's matrix, which the next resolved frame compares its own with.
std::vector<glm::mat4> modelPlacements(const Kataglyphis::Scene &scene);

// The meshes `frustum` keeps whose model left its place in `last`, or which a clip moved when `posed`.
// Empty where `last` is of another scene. `lod` is what the frame's raster passes got.
std::vector<MovedDraw> collectMovedDraws(const Kataglyphis::Scene &scene,
  std::span<const glm::mat4> last,
  bool posed,
  const std::optional<FrustumPlanes> &frustum,
  const std::optional<LodView> &lod);

// OxidANT's motion.slang: how far each surface that moved by itself moved over the picture, for the temporal resolve.
class MotionPass
{
  public:
    static constexpr vk::Format kFormat = vk::Format::eR16G16Sfloat;

    MotionPass();

    MotionPass(const MotionPass &) = delete;
    MotionPass &operator=(const MotionPass &) = delete;

    void init(const std::shared_ptr<VulkanDevice> &in_device, uint32_t swapchainImages);
    // A set and a uniform buffer per swapchain image.
    void recreateSets(uint32_t swapchainImages);
    void shaderHotReload();

    // The pictures come with the first frame that moves something, in the extent the mean has.
    [[nodiscard]] bool hasTargets() const { return motion != nullptr; }
    struct Targets
    {
        std::unique_ptr<Kataglyphis::Texture> motion;
        std::unique_ptr<Kataglyphis::Texture> depth;
    };
    // Handed out, so the frames in flight that still read them can finish first.
    [[nodiscard]] Targets takeTargets();
    [[nodiscard]] Kataglyphis::Texture *motionTexture() const { return motion.get(); }
    [[nodiscard]] Kataglyphis::Texture *depthTexture() const { return depth.get(); }

    // Leaves the motion picture in eShaderReadOnlyOptimal for the resolve. The image's last frame must be done.
    // `sceneDepth` is the depth the frame was drawn with, which hides what the frame hid.
    [[nodiscard]] bool recordCommands(vk::CommandBuffer commandBuffer,
      uint32_t imageIndex,
      vk::Extent2D extent,
      const MotionUniforms &frame,
      std::span<const MovedDraw> draws,
      vk::ImageView sceneDepth,
      vk::ImageLayout sceneDepthLayout);

    void cleanUp();

    ~MotionPass();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };
    std::vector<VulkanBuffer> uniforms{};
    DescriptorSetGroup descriptors;
    std::unique_ptr<Kataglyphis::Texture> motion;
    std::unique_ptr<Kataglyphis::Texture> depth;
    vk::PipelineLayout pipelineLayout{};
    // The two read the last positions at another stride.
    vk::Pipeline placedPipeline{};
    vk::Pipeline posedPipeline{};

    void createTargets(vk::Extent2D extent);
    void createPipelines();
};

}// namespace Kataglyphis::VulkanRendererInternals
