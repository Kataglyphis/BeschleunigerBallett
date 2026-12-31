module;
#include <cstdint>
#include <functional>
#include <optional>

#include "renderer/CullUniforms.hpp"
#include "renderer/FrameRetireQueue.hpp"
#include "renderer/LevelOfDetail.hpp"
#include "renderer/pushConstants/PushConstantRasterizer.hpp"
#include <glm/glm.hpp>
#include <memory>
#include <span>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.rasterizer;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.command_buffer_manager;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.mesh_draw_recorder;
import kataglyphis.vulkan.occlusion_culler;
import kataglyphis.vulkan.depth_resolve_pass;
import kataglyphis.vulkan.scene_behind_stage;

export namespace Kataglyphis::VulkanRendererInternals {

/// The glTF BLEND pipeline both raster modes draw their sorted transparent meshes with: rasterizer.slang's
/// forward shading, src-alpha blending that accumulates coverage, depth test on and depth writes off.
[[nodiscard]] vk::Pipeline buildTransparentScenePipeline(const std::shared_ptr<VulkanDevice> &device,
  vk::PipelineLayout layout,
  vk::Format color_format,
  vk::Format depth_format,
  vk::SampleCountFlagBits samples);

/// What the forward pass's colour samples outlive its one scope for; either costs a tile-based GPU their memory.
struct ColorSampleUses
{
    // A later pass samples them.
    bool read{ false };
    // A culler or the glass cuts the pass in two.
    bool inHalves{ false };
    bool operator==(const ColorSampleUses &) const = default;
};

/// Deferred's pipeline for materials with layers, which the G-buffer has no room for: rasterizer.slang's forward shading
/// in place of the lit pixel, wherever the mesh is what the G-buffer pass left in the depth.
[[nodiscard]] vk::Pipeline buildLayeredScenePipeline(const std::shared_ptr<VulkanDevice> &device,
  vk::PipelineLayout layout,
  vk::Format color_format,
  vk::Format depth_format);

/// Deferred's pipeline for glass over the picture behind it: the same shading, and the nearest pane keeps the pixel.
[[nodiscard]] vk::Pipeline buildGlassScenePipeline(const std::shared_ptr<VulkanDevice> &device,
  vk::PipelineLayout layout,
  vk::Format color_format,
  vk::Format depth_format);

class Rasterizer
{
  public:
    Rasterizer();

    Rasterizer(const Rasterizer &) = delete;
    Rasterizer &operator=(const Rasterizer &) = delete;

    // Builds the pipelines only; the depth targets wait for createFrameTargets, as a deferred frame needs none.
    void init(const std::shared_ptr<VulkanDevice> &in_device,
      std::span<const vk::DescriptorSetLayout> descriptorSetLayouts,
      uint32_t imageCount);

    void shaderHotReload(std::span<const vk::DescriptorSetLayout> descriptor_set_layouts);

    // The depth at the scene extent, which recordCommands then draws at, and SSAO's prepass depth when asked for.
    // Above one sample (forwardSampleCount's) also the samples' colour and depth, and the depth's spread.
    void createFrameTargets(vk::Extent2D extent,
      bool withPrepassDepth,
      vk::SampleCountFlagBits samples,
      ColorSampleUses uses = {});
    // Destroys them, so no frame in flight may read them.
    void releaseFrameTargets() { takeFrameTextures().clear(); }
    [[nodiscard]] bool hasFrameTargets() const { return depthBufferImage != nullptr; }
    // The samples of the targets that exist, 1 while released.
    [[nodiscard]] vk::SampleCountFlagBits getSamples() const
    { return hasFrameTargets() ? targetSamples : vk::SampleCountFlagBits::e1; }
    // The colour of every sample, which a recordCommands with `samplesAreRead` leaves readable; null where none can be.
    [[nodiscard]] vk::ImageView getColorSamplesImageView() const
    { return colorSamplesImage && targetSampleUses.read ? colorSamplesImage->getImageView() : vk::ImageView{}; }
    // What the colour samples were made for, nothing at one sample.
    [[nodiscard]] ColorSampleUses getColorSampleUses() const { return targetSampleUses; }
    // The textures createFrameTargets made, none while released.
    [[nodiscard]] std::vector<Kataglyphis::Texture *> frameTargetTextures() const;

    // SSAO's prepass depth exists only while SSAO runs, as Rust's graph declares it only then.
    [[nodiscard]] bool hasPrepassDepth() const { return prepassDepthImage != nullptr; }
    void createPrepassDepth();
    // Handed out, so the frames in flight that still sample it can finish first.
    [[nodiscard]] std::unique_ptr<Kataglyphis::Texture> takePrepassDepth() { return std::move(prepassDepthImage); }

    // One depth a pixel whatever the samples, the nearest one's.
    vk::ImageView getDepthImageView() const { return depthBufferImage->getImageView(); }
    // DepthResolvePass's spread, null at one sample, where a pixel has no other depth than its own.
    vk::ImageView getDepthSpreadImageView() const
    { return depthSpreadImage ? depthSpreadImage->getImageView() : vk::ImageView{}; }
    [[nodiscard]] DepthResolvePass &depthResolve() { return depthResolvePass; }
    // SSAO's depth: the prepass's, which the forward pass does not share, left in eShaderReadOnlyOptimal.
    vk::ImageView getPrepassDepthImageView() const { return prepassDepthImage->getImageView(); }
    vk::Format getDepthFormat() const { return depth_format; }

    void setPushConstant(PushConstantRasterizer push_constant);
    /// Where the next frame's passes take the picture that the scene's glass, drawn after the sky, lies over; its
    /// beginFrame is recorded. Null draws the glass among the opaque meshes, as a debug view shows it.
    void setSceneBehind(SceneBehindStage *behind) { sceneBehind = behind; }

    /// What a frame with an OcclusionCuller draws the opaque meshes with at the targets' samples; made on first use.
    void createIndirectPipelines();

    /// `cameraFrustum` culls meshes whose world-space bounds fall entirely
    /// outside the view. Pass std::nullopt to draw everything - and note that
    /// the SHADOW pass must do exactly that: geometry behind or beside the
    /// camera still casts into view, so culling casters by the camera frustum
    /// deletes shadows rather than saving work.
    /// `lod` picks each mesh's level of detail; without it every mesh is drawn whole.
    /// `eye` orders the glTF BLEND meshes, drawn after the opaque ones, back to front.
    /// `drawSky` records the sky between the two, inside the pass, with its depth attached.
    /// `sceneColor` is the HDR target every frame in flight shares, so its barrier waits out the last frame's reads.
    /// `depthFromPrepass` draws over SSAO's prepass depth, read-only, instead of this pass's own depth buffer:
    /// recordDepthPrepass wrote the same opaque and MASK depth, so the pass tests against it and never writes.
    /// `culler`, whose beginFrame said yes, draws the opaque meshes in two halves, without what nearer ones hide. After
    /// a prepass drawn like that the first half is what the prepass drew, and over the prepass depth that is all.
    /// Multisampled targets refuse the prepass's one depth a pixel, and a culler unless they were made for one.
    /// `depthIsRead` says whether a later pass reads getDepthImageView(); without a reader no samples are resolved.
    /// `samplesAreRead` says the same of getColorSamplesImageView(), whose samples are else dropped after their mean.
    /// `underWireframe` draws the opaque faces behind the edges `drawSky` then records, and no BLEND mesh, whose faces
    /// would hide the edges behind them.
    /// `drawOver` records last inside the pass, over the BLEND meshes too, with its depth attached.
    void recordCommands(vk::CommandBuffer &commandBuffer,
      uint32_t imageIndex,
      Kataglyphis::Texture &sceneColor,
      Kataglyphis::Scene *scene,
      std::span<const vk::DescriptorSet> descriptorSets,
      const glm::vec3 &eye,
      const std::optional<FrustumPlanes> &cameraFrustum = std::nullopt,
      const std::optional<LodView> &lod = std::nullopt,
      const std::function<void(vk::CommandBuffer)> &drawSky = {},
      bool depthFromPrepass = false,
      OcclusionCuller *culler = nullptr,
      bool depthIsRead = true,
      bool underWireframe = false,
      bool samplesAreRead = false,
      const std::function<void(vk::CommandBuffer)> &drawOver = {});

    /// Whether the last recordCommands resolved the depth samples.
    [[nodiscard]] bool resolvedDepth() const { return depthWasResolved; }

    /// The opaque and MASK meshes' depth alone, for SSAO before the forward pass shades; culled as recordCommands culls.
    void recordDepthPrepass(vk::CommandBuffer &commandBuffer,
      Kataglyphis::Scene *scene,
      std::span<const vk::DescriptorSet> descriptorSets,
      const std::optional<FrustumPlanes> &cameraFrustum = std::nullopt,
      const std::optional<LodView> &lod = std::nullopt,
      OcclusionCuller *culler = nullptr);

    /// Meshes drawn / considered by the most recent recordCommands call; the culler counts what the GPU drew.
    /// Reset at the start of each call, so a frame that records nothing
    /// reports zeros rather than stale counts from the previous frame.
    unsigned int getMeshesDrawn() const { return meshesDrawn; }
    unsigned int getMeshesConsidered() const { return meshesConsidered; }
    /// The draws that took: a shared mesh's visible instances in a row are one.
    unsigned int getDrawCalls() const { return drawCalls; }
    std::uint64_t getTrianglesDrawn() const { return trianglesDrawn; }
    /// Meshes drawn by the most recent recordDepthPrepass call, counted like getMeshesDrawn().
    unsigned int getPrepassMeshesDrawn() const { return prepassMeshesDrawn; }

    // At a new scene extent; a released path stays released, and so does a released prepass depth.
    void recreateFrameResources(const RetireSink &retire, vk::Extent2D extent, uint32_t imageCount);

    void cleanUp();

    ~Rasterizer();

    // HDR offscreen target format. The pipeline's rendering format and the offscreen
    // textures MUST agree on this, so it lives in one place: lighting scales
    // with the GUI light radiance (default 10), so the lit scene exceeds 1.0
    // everywhere - a UNORM target clamps it flat before post's tonemap runs
    // (measured: everything at the 186 ceiling). FP16 keeps the range for
    // Reinhard. Public: DeferredRasterizer's FINAL_FORMAT is static-asserted
    // equal to this one, since both back the same forward-offscreen contract.
    static constexpr vk::Format OFFSCREEN_FORMAT = vk::Format::eR16G16B16A16Sfloat;

  private:
    // The passes over the opaque and MASK meshes.
    enum class OpaquePass { Forward, ForwardOverPrepass, DepthPrepass };

    unsigned int meshesDrawn{ 0 };
    unsigned int meshesConsidered{ 0 };
    unsigned int drawCalls{ 0 };
    std::uint64_t trianglesDrawn{ 0 };
    unsigned int prepassMeshesDrawn{ 0 };
    std::shared_ptr<VulkanDevice> device{ nullptr };

    std::unique_ptr<Kataglyphis::Texture> depthBufferImage;
    std::unique_ptr<Kataglyphis::Texture> prepassDepthImage;
    // Above one sample: what the pass draws into, and how far apart a pixel's depths lie.
    std::unique_ptr<Kataglyphis::Texture> colorSamplesImage;
    std::unique_ptr<Kataglyphis::Texture> depthSamplesImage;
    std::unique_ptr<Kataglyphis::Texture> depthSpreadImage;
    DepthResolvePass depthResolvePass;
    bool depthWasResolved{ false };
    // The extent the targets were made at, which both passes render at.
    vk::Extent2D targetExtent{};
    vk::SampleCountFlagBits targetSamples{ vk::SampleCountFlagBits::e1 };
    ColorSampleUses targetSampleUses;
    // Resolved once by init(), before createGraphicsPipeline() and any target, so the
    // pipeline's depth format and the image it renders to cannot diverge.
    vk::Format depth_format{ vk::Format::eUndefined };

    vk::PushConstantRange push_constant_range{ vk::ShaderStageFlagBits::eAll, 0, 0 };
    PushConstantRasterizer pushConstant{ glm::mat4(1.f), 0 };
    SceneBehindStage *sceneBehind{ nullptr };

    vk::Pipeline graphics_pipeline{};
    // The forward pipeline over SSAO's prepass depth, whose ties pass, never written; shares pipeline_layout.
    vk::Pipeline graphics_pipeline_prepass_depth{};
    // glTF BLEND meshes, after the opaque ones; shares pipeline_layout.
    vk::Pipeline transparent_pipeline{};
    // SSAO's depth prepass; shares pipeline_layout.
    vk::Pipeline prepass_pipeline{};
    // The three opaque ones for indirect calls, null until createIndirectPipelines needs them; share pipeline_layout.
    vk::Pipeline graphics_pipeline_indirect{};
    vk::Pipeline graphics_pipeline_prepass_depth_indirect{};
    vk::Pipeline prepass_pipeline_indirect{};
    // The forward and BLEND pipelines into multisampled targets, made with the first of those; share pipeline_layout.
    vk::Pipeline multisampled_pipeline{};
    vk::Pipeline multisampled_transparent_pipeline{};
    // Its twin for indirect calls, null until createIndirectPipelines meets multisampled targets.
    vk::Pipeline multisampled_pipeline_indirect{};
    vk::PipelineLayout pipeline_layout{};

    [[nodiscard]] bool multisampled() const { return getSamples() != vk::SampleCountFlagBits::e1; }

    void createTextures();
    void createSampleTextures();
    void createMultisampledPipelines();
    [[nodiscard]] std::vector<std::unique_ptr<Kataglyphis::Texture>> takeFrameTextures();
    void createGraphicsPipeline(std::span<const vk::DescriptorSetLayout> descriptorSetLayouts);
    [[nodiscard]] vk::Pipeline buildOpaquePipeline(OpaquePass pass,
      bool indirect,
      const char *name,
      vk::SampleCountFlagBits samples = vk::SampleCountFlagBits::e1) const;
    // Every pipeline made over pipeline_layout but graphics_pipeline.
    void destroyDerivedPipelines();
    // The pass's opaque meshes, all of them without a culler; binds the pipeline and the sets.
    MeshDrawStats recordOpaque(vk::CommandBuffer commandBuffer,
      OpaquePass pass,
      DrawList list,
      Kataglyphis::Scene *scene,
      std::span<const vk::DescriptorSet> descriptorSets,
      const std::optional<FrustumPlanes> &cameraFrustum,
      const std::optional<LodView> &lod,
      const OcclusionCuller *culler);
    void createPushConstantRange();
    // The forward pass's scope after its glass-free one: the picture taken, its attachments back and the glass drawn.
    void beginGlass(vk::CommandBuffer commandBuffer,
      uint32_t imageIndex,
      Kataglyphis::Texture &sceneColor,
      Kataglyphis::Texture &passDepth,
      vk::ImageLayout depthLayout,
      vk::RenderingAttachmentInfo color,
      vk::RenderingAttachmentInfo depth);
    MeshDrawStats recordGlass(vk::CommandBuffer commandBuffer,
      Kataglyphis::Scene *scene,
      std::span<const vk::DescriptorSet> descriptorSets,
      const std::optional<FrustumPlanes> &cameraFrustum,
      const std::optional<LodView> &lod);
};
}// namespace Kataglyphis::VulkanRendererInternals