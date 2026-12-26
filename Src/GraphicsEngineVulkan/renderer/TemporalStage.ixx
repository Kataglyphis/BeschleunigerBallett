module;

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>
#include <vulkan/vulkan.hpp>

#include <glm/glm.hpp>

#include "renderer/FrameRetireQueue.hpp"
#include "renderer/LevelOfDetail.hpp"
#include "renderer/TemporalScene.hpp"
#include "renderer/TemporalView.hpp"

export module kataglyphis.vulkan.temporal_stage;

import kataglyphis.vulkan.bloom_stage;
import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.motion_pass;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis::VulkanRendererInternals {

// What one frame's resolve reads besides the last mean.
struct TemporalPictures
{
    // The HDR target in eShaderReadOnlyOptimal.
    vk::ImageView sceneView{};
    vk::Extent2D sceneExtent{};
    // The four samples of each of its pixels, in eShaderReadOnlyOptimal; null where the mean reads the pixels.
    vk::ImageView samplesView{};
    // Of the mean's extent, taking the resolved picture in eShaderReadOnlyOptimal: the scene's own where it is as large.
    vk::Image resolved{};
    // The depth it was drawn with.
    vk::ImageView depthView{};
    vk::ImageLayout depthLayout = vk::ImageLayout::eUndefined;
    // Premultiplied, composited over the scene first where `clouded`; else any readable picture.
    vk::ImageView cloudView{};
    vk::ImageLayout cloudLayout = vk::ImageLayout::eUndefined;
    bool clouded = false;
    vk::Buffer exposure{};
};

// What moved in the scene, for the motion picture.
struct TemporalMeshes
{
    const Kataglyphis::Scene &scene;
    const std::optional<FrustumPlanes> &frustum;
    const std::optional<LodView> &lod;
    // The frame's own, with its jitter.
    glm::mat4 viewProjection{ 1.0F };
    // A clip posed the meshes in this frame.
    bool posed = false;
};

// OxidANT's taa.slang: the scene under its clouds joins the last frames' mean before the histogram, bloom and post.
class TemporalStage
{
  public:
    // The HDR target's, into which the resolved picture is copied. a: the frames a pixel's mean spans.
    static constexpr vk::Format kFormat = vk::Format::eR16G16B16A16Sfloat;

    // The last resolved picture and the one before it, whose place the next takes, and what the last was drawn from.
    struct Mean
    {
        std::array<std::unique_ptr<Kataglyphis::Texture>, 2> pictures{};
        vk::Extent2D extent{};
        std::uint32_t newest{ 0 };
        TemporalView view{};
        std::optional<TemporalScene> scene{};
        // Where that frame's models stood.
        std::vector<glm::mat4> placements{};
    };

    TemporalStage();

    TemporalStage(const TemporalStage &) = delete;
    TemporalStage &operator=(const TemporalStage &) = delete;

    void init(const std::shared_ptr<VulkanDevice> &in_device, uint32_t swapchainImages);
    // A set and a uniform buffer per swapchain image, and pictures of the new extent where there are any.
    void recreateFrameResources(const RetireSink &retire,
      vk::CommandBuffer commandBuffer,
      vk::Extent2D pictureExtent,
      uint32_t swapchainImages);
    void shaderHotReload();

    // The pictures exist only while the stage runs. `commandBuffer` takes the clear that leaves them sampleable.
    [[nodiscard]] bool hasTargets() const { return mean.pictures[0] != nullptr; }
    void createTargets(vk::CommandBuffer commandBuffer, vk::Extent2D pictureExtent);
    // Handed out, so the frames in flight that still read them can finish first, or a screenshot can draw meanwhile.
    [[nodiscard]] Mean takeMean();
    // The motion picture, which a frame that moves something makes again; the frames in flight may still read it.
    [[nodiscard]] MotionPass &motion() { return motionPass; }
    [[nodiscard]] MotionPass::Targets takeMotion() { return motionPass.takeTargets(); }
    void giveMean(Mean &&taken);
    // The means and the motion picture with its depth, for the scene-target footprint; null while released.
    [[nodiscard]] std::array<Kataglyphis::Texture *, 4> targetTextures() const
    {
        return {
            mean.pictures[0].get(), mean.pictures[1].get(), motionPass.motionTexture(), motionPass.depthTexture()
        };
    }

    // `projection` moved to the frame's sample of every pixel; unmoved where nothing is resolved and the mean restarts.
    [[nodiscard]] glm::mat4
      frameProjection(const glm::mat4 &view, const glm::mat4 &projection, const TemporalSizes &sizes, bool resolves);
    // The next frame stands alone: another scene, or one whose recording never ran.
    void restart() { mean.view.restart(); }

    // Whether recordCommands can resolve a frame.
    [[nodiscard]] bool ready() const
    { return hasTargets() && !descriptors.sets().empty() && static_cast<bool>(scenePipeline); }

    // The image's last frame must be done: its set and uniforms are rewritten.
    void recordCommands(vk::CommandBuffer commandBuffer,
      uint32_t imageIndex,
      const TemporalPictures &pictures,
      const TemporalScene &scene,
      const TemporalMeshes &meshes);

    void cleanUp();

    ~TemporalStage();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };

    Mean mean{};
    MotionPass motionPass;
    std::vector<VulkanBuffer> uniforms{};
    DescriptorSetGroup descriptors;
    // The samples alone, taa.slang's set 1.
    DescriptorSetGroup sampleDescriptors;

    vk::PipelineLayout pipelineLayout{};
    vk::Pipeline scenePipeline{};
    vk::Pipeline cloudedPipeline{};
    // The same two over the samples of a scene below the mean's size.
    vk::Pipeline samplesPipeline{};
    vk::Pipeline cloudedSamplesPipeline{};

    void createSets(uint32_t swapchainImages);
    void releaseSets();
    void createPipelines();
    void destroyPipelines();
    void writeSet(uint32_t imageIndex, const TemporalPictures &pictures, vk::ImageView last, vk::ImageView motion);
};

}// namespace Kataglyphis::VulkanRendererInternals
