module;
#include <cstdint>
#include <functional>
#include <optional>

#include "renderer/FrameRetireQueue.hpp"
#include "renderer/LevelOfDetail.hpp"
#include "renderer/pushConstants/PushConstantRasterizer.hpp"
#include <glm/glm.hpp>
#include <memory>
#include <span>
#include <vector>
#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.deferred_rasterizer;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.rasterizer;
import kataglyphis.vulkan.mesh_draw_recorder;
import kataglyphis.vulkan.occlusion_culler;
import kataglyphis.vulkan.scene_behind_stage;

export namespace Kataglyphis::VulkanRendererInternals {
class DeferredRasterizer
{
  public:
    DeferredRasterizer();

    DeferredRasterizer(const DeferredRasterizer &) = delete;
    DeferredRasterizer &operator=(const DeferredRasterizer &) = delete;

    // Builds the pipelines only; the G-buffer waits for createFrameTargets, as a forward frame needs none.
    void init(const std::shared_ptr<VulkanDevice> &in_device,
      std::span<const vk::DescriptorSetLayout> geometryLayouts,
      std::span<const vk::DescriptorSetLayout> lightingLayouts);

    void shaderHotReload(std::span<const vk::DescriptorSetLayout> geometryLayouts,
      std::span<const vk::DescriptorSetLayout> lightingLayouts);

    // The G-buffer and its depth at the scene extent, which recordCommands then draws at.
    void createFrameTargets(vk::Extent2D extent);
    // Destroys them, so no frame in flight may read them.
    void releaseFrameTargets() { takeFrameTextures().clear(); }
    [[nodiscard]] bool hasFrameTargets() const { return depthBufferImage != nullptr; }
    // The textures createFrameTargets made, none while released.
    [[nodiscard]] std::vector<Kataglyphis::Texture *> frameTargetTextures() const;

    vk::ImageView getGBufferNormal() const { return gBufferNormal->getImageView(); }
    vk::ImageView getGBufferAlbedo() const { return gBufferAlbedo->getImageView(); }
    vk::ImageView getGBufferMaterial() const { return gBufferMaterial->getImageView(); }
    vk::ImageView getGBufferDielectric() const { return gBufferDielectric->getImageView(); }
    vk::ImageView getDepthBufferImageView() const { return depthBufferImage->getImageView(); }
    vk::Format getDepthFormat() const { return depth_format; }

    void setPushConstant(PushConstantRasterizer push_constant);
    /// Rasterizer::setSceneBehind's.
    void setSceneBehind(SceneBehindStage *behind) { sceneBehind = behind; }

    /// What a frame with an OcclusionCuller fills the G-buffer with; made once, kept through a hot reload.
    void createIndirectPipelines();

    /// `lod` picks each mesh's level of detail; without it every mesh is drawn whole.
    /// `eye` orders the glTF BLEND meshes, shaded forward over the lit result, back to front.
    /// `cameraFrustum` culls meshes whose world-space bounds fall entirely
    /// outside the view. Pass std::nullopt to draw everything - and note that
    /// the SHADOW pass must do exactly that: geometry behind or beside the
    /// camera still casts into view, so culling casters by the camera frustum
    /// deletes shadows rather than saving work.
    /// `afterGeometryPass` runs right after the G-buffer pass, `beforeLighting` once its targets are sampleable (SSAO).
    /// `drawSky` records the sky into the lit target before BLEND, inside a pass with the G-buffer depth attached.
    /// In that pass a mesh whose material has layers is first drawn again as the forward path shades it: lit twice.
    /// `sceneColor` is the HDR target every frame in flight shares, the lighting pass's and BLEND's.
    /// `culler`, whose beginFrame said yes, fills the G-buffer in two halves, without what nearer meshes hide.
    /// `underWireframe` and `drawOver` are Rasterizer::recordCommands'.
    /// `mirrorLit` adds reflections to the lit colour, a written attachment, before the sky and BLEND go over it.
    void recordCommands(vk::CommandBuffer &commandBuffer,
      Kataglyphis::Texture &sceneColor,
      Kataglyphis::Scene *scene,
      std::span<const vk::DescriptorSet> descriptorSets,
      const glm::vec3 &eye,
      const std::optional<FrustumPlanes> &cameraFrustum = std::nullopt,
      const std::optional<LodView> &lod = std::nullopt,
      const std::function<void(vk::CommandBuffer)> &afterGeometryPass = {},
      const std::function<void(vk::CommandBuffer)> &drawSky = {},
      const std::function<void(vk::CommandBuffer)> &beforeLighting = {},
      OcclusionCuller *culler = nullptr,
      bool underWireframe = false,
      const std::function<void(vk::CommandBuffer)> &drawOver = {},
      const std::function<void(vk::CommandBuffer)> &mirrorLit = {});

    /// Meshes drawn / considered by the most recent recordCommands call; the culler counts what the GPU drew.
    /// Reset at the start of each call, so a frame that records nothing
    /// reports zeros rather than stale counts from the previous frame.
    unsigned int getMeshesDrawn() const { return meshesDrawn; }
    unsigned int getMeshesConsidered() const { return meshesConsidered; }
    /// The draws that took: a shared mesh's visible instances in a row are one.
    unsigned int getDrawCalls() const { return drawCalls; }
    std::uint64_t getTrianglesDrawn() const { return trianglesDrawn; }

    // At a new scene extent; a released path stays released.
    void recreateFrameResources(const RetireSink &retire, vk::Extent2D extent);

    void cleanUp();

    ~DeferredRasterizer();

    // GBuffer / final-target formats, written once here and read by both
    // createTextures() and createPipelines(): a mismatch between the image and
    // the pipeline's rendering format is a validation error at vkCmdBeginRendering,
    // not a compile error, so both call sites must use these instead of
    // re-spelling the literals.
    static constexpr vk::Format FINAL_FORMAT = vk::Format::eR16G16B16A16Sfloat;
    static constexpr vk::Format GBUFFER_NORMAL_FORMAT = vk::Format::eR16G16B16A16Sfloat;
    static constexpr vk::Format GBUFFER_ALBEDO_FORMAT = vk::Format::eR8G8B8A8Srgb;
    static constexpr vk::Format GBUFFER_MATERIAL_FORMAT = vk::Format::eR16G16B16A16Sfloat;
    static constexpr vk::Format GBUFFER_DIELECTRIC_FORMAT = vk::Format::eR8G8B8A8Unorm;
    // FINAL_FORMAT backs the same forward-offscreen contract as Rasterizer's
    // offscreen target, so the two must never drift apart silently.
    static_assert(FINAL_FORMAT == Rasterizer::OFFSCREEN_FORMAT);

  private:
    unsigned int meshesDrawn{ 0 };
    unsigned int meshesConsidered{ 0 };
    unsigned int drawCalls{ 0 };
    std::uint64_t trianglesDrawn{ 0 };
    std::shared_ptr<VulkanDevice> device{ nullptr };

    // GBuffer attachments: written by the geometry pass, sampled by the lighting pass; one for every frame in flight.
    std::unique_ptr<Kataglyphis::Texture> gBufferNormal;
    std::unique_ptr<Kataglyphis::Texture> gBufferAlbedo;
    std::unique_ptr<Kataglyphis::Texture> gBufferMaterial;// Roughness, emissive
    std::unique_ptr<Kataglyphis::Texture> gBufferDielectric;// ObjMaterial::dielectric, rgb by its square root

    std::unique_ptr<Kataglyphis::Texture> depthBufferImage;
    // The extent the targets were made at, which every pass here renders at.
    vk::Extent2D targetExtent{};
    // Resolved once by init(), before createPipelines() and any target, so the
    // pipeline's depth format and the image it renders to cannot diverge.
    vk::Format depth_format{ vk::Format::eUndefined };

    vk::PushConstantRange push_constant_range{ vk::ShaderStageFlagBits::eAll, 0, 0 };
    PushConstantRasterizer pushConstant{ glm::mat4(1.f), 0 };
    SceneBehindStage *sceneBehind{ nullptr };

    // Geometry Pass
    vk::Pipeline geometryPipeline{};
    vk::PipelineLayout geometryPipelineLayout{};
    // For indirect calls, null until createIndirectPipelines; shares geometryPipelineLayout.
    vk::Pipeline geometryPipelineIndirect{};

    // Lighting Pass
    vk::Pipeline lightingPipeline{};
    vk::PipelineLayout lightingPipelineLayout{};

    // glTF BLEND meshes after the lighting pass; shares geometryPipelineLayout.
    vk::Pipeline transparentPipeline{};
    // Materials with layers over their lit pixels; shares geometryPipelineLayout.
    vk::Pipeline layeredPipeline{};
    // Glass over the picture behind it; shares geometryPipelineLayout.
    vk::Pipeline glassPipeline{};

    void createTextures();
    [[nodiscard]] std::vector<std::unique_ptr<Kataglyphis::Texture>> takeFrameTextures();
    void createPipelines(std::span<const vk::DescriptorSetLayout> geometryLayouts,
      std::span<const vk::DescriptorSetLayout> lightingLayouts);
    [[nodiscard]] vk::Pipeline buildGeometryPipeline(bool indirect, const char *name) const;
    // Those that share geometryPipelineLayout with geometryPipeline.
    void destroyDerivedPipelines();
    // The layered meshes, the sky, the glass, then BLEND, over the lit colour and against the G-buffer pass's depth.
    MeshDrawStats recordForwardPass(vk::CommandBuffer &commandBuffer,
      Kataglyphis::Texture &sceneColor,
      Kataglyphis::Scene *scene,
      std::span<const vk::DescriptorSet> descriptorSets,
      const std::vector<BlendDraw> &blend_draws,
      const std::optional<FrustumPlanes> &cameraFrustum,
      const std::optional<LodView> &lod,
      vk::ImageAspectFlags depth_aspect,
      const std::function<void(vk::CommandBuffer)> &drawSky,
      const std::function<void(vk::CommandBuffer)> &drawOver);
    // The layered meshes alone, for the reflections to show them; recordForwardPass draws them again over those.
    void recordLayeredPass(vk::CommandBuffer commandBuffer,
      Kataglyphis::Texture &sceneColor,
      Kataglyphis::Scene *scene,
      std::span<const vk::DescriptorSet> descriptorSets,
      const std::optional<FrustumPlanes> &cameraFrustum,
      const std::optional<LodView> &lod,
      vk::ImageAspectFlags depth_aspect);
    // Loads the lit colour and the depth, which recordForwardPass and recordLayeredPass draw against.
    void beginOverLit(vk::CommandBuffer commandBuffer,
      Kataglyphis::Texture &sceneColor,
      vk::ImageAspectFlags depth_aspect);
    void recordLayeredMeshes(vk::CommandBuffer commandBuffer,
      Kataglyphis::Scene *scene,
      std::span<const vk::DescriptorSet> descriptorSets,
      const std::optional<FrustumPlanes> &cameraFrustum,
      const std::optional<LodView> &lod);
    // Ends the rendering, takes the picture and draws the glass over it in a rendering of its own, which goes on.
    MeshDrawStats recordGlass(vk::CommandBuffer commandBuffer,
      Kataglyphis::Texture &sceneColor,
      Kataglyphis::Scene *scene,
      std::span<const vk::DescriptorSet> descriptorSets,
      const std::optional<FrustumPlanes> &cameraFrustum,
      const std::optional<LodView> &lod);
    // The forward pass's depth, back for the passes that sample it.
    void recordDepthToSampled(vk::CommandBuffer commandBuffer) const;
    void createPushConstantRange();
};
}// namespace Kataglyphis::VulkanRendererInternals
