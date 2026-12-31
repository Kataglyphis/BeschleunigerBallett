module;
#include <memory>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <glm/glm.hpp>
#include <span>
#include <sstream>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "renderer/CullUniforms.hpp"
#include "renderer/FrameRetireQueue.hpp"
#include "renderer/LevelOfDetail.hpp"
#include "renderer/pushConstants/PushConstantRasterizer.hpp"

#include "common/FormatHelper.hpp"
#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "common/RenderingHelper.hpp"
#include "common/SceneDepth.hpp"
#include "common/ViewportHelper.hpp"

#include "common/Utilities.hpp"
#include "vulkan_base/PhysicalDeviceChoices.hpp"

module kataglyphis.vulkan.rasterizer;

import kataglyphis.vulkan.vertex;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.image;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.shader_helper;
import kataglyphis.vulkan.pipeline_builder;
import kataglyphis.vulkan.mesh_draw_recorder;
import kataglyphis.vulkan.occlusion_culler;
import kataglyphis.vulkan.color_attachment;
import kataglyphis.vulkan.depth_attachment;
import kataglyphis.vulkan.depth_resolve_pass;
import kataglyphis.vulkan.scene_behind_stage;

Kataglyphis::VulkanRendererInternals::Rasterizer::Rasterizer() = default;

void Kataglyphis::VulkanRendererInternals::Rasterizer::init(const std::shared_ptr<VulkanDevice> &in_device,
  std::span<const vk::DescriptorSetLayout> descriptorSetLayouts,
  uint32_t imageCount)
{
    this->device = in_device;
    depth_format = chooseDepthFormat(device->getPhysicalDevice());

    createPushConstantRange();
    createGraphicsPipeline(descriptorSetLayouts);
    depthResolvePass.init(device, depth_format, imageCount);
}

namespace {
// What draws a mesh with rasterizer.slang's forward shading over a picture that is there.
struct ForwardOverPicture
{
    const char *name;
    vk::CompareOp depth_compare;
    bool blends;
    bool writes_depth;
    vk::SampleCountFlagBits samples;
};

vk::Pipeline buildForwardOverPicture(const std::shared_ptr<Kataglyphis::VulkanDevice> &device,
  vk::PipelineLayout layout,
  vk::Format color_format,
  vk::Format depth_format,
  const ForwardOverPicture &how)
{
    // Relative path: the engine runs from the repo root.
    std::string const slang_spv_dir = "Resources/ShadersSlang/build/spirv/rasterizer/";
    Kataglyphis::ShaderStagePair stages{ device,
        slang_spv_dir + "rasterizer.vs_main.spv",
        Kataglyphis::materialShaderPath(slang_spv_dir + "rasterizer.fs_main.spv", device->materialTextureIndexing()) };

    vk::VertexInputBindingDescription binding_description;
    binding_description.binding = 0;
    binding_description.stride = sizeof(Vertex);
    binding_description.inputRate = vk::VertexInputRate::eVertex;
    const auto attribute_descriptions = vertex::getVertexInputAttributeDesc();

    Kataglyphis::PipelineBuilder pipeline_builder;
    return pipeline_builder.setShaderStages({ stages.stages().begin(), stages.stages().end() })
      .setVertexInput({ binding_description }, { attribute_descriptions.begin(), attribute_descriptions.end() })
      .setAlphaBlending(how.blends)
      // Over the opaque pixels and the sky alike the result stays opaque.
      .setCoverageAccumulation(how.blends)
      .setDepthCompareOp(how.depth_compare)
      .setDepthWrite(how.writes_depth)
      .setDynamicCulling(true)
      .setSampleCount(how.samples)
      .setRenderingFormats({ color_format }, depth_format)
      .setDebugName(how.name)
      .build(device->getLogicalDevice(), layout, device->getPipelineCache());
}
}// namespace

auto Kataglyphis::VulkanRendererInternals::buildTransparentScenePipeline(const std::shared_ptr<VulkanDevice> &device,
  vk::PipelineLayout layout,
  vk::Format color_format,
  vk::Format depth_format,
  vk::SampleCountFlagBits samples) -> vk::Pipeline
{
    // Tested against the opaque depth, never written: a nearer translucent layer must not hide a farther one.
    return buildForwardOverPicture(
      device, layout, color_format, depth_format, { "transparent", kNearer, true, false, samples });
}

auto Kataglyphis::VulkanRendererInternals::buildLayeredScenePipeline(const std::shared_ptr<VulkanDevice> &device,
  vk::PipelineLayout layout,
  vk::Format color_format,
  vk::Format depth_format) -> vk::Pipeline
{
    // Level with the depth its own G-buffer draw left: every vertex Position is Invariant (shader-manifest.json).
    return buildForwardOverPicture(device,
      layout,
      color_format,
      depth_format,
      { "layered", kNearerOrLevel, false, false, vk::SampleCountFlagBits::e1 });
}

auto Kataglyphis::VulkanRendererInternals::buildGlassScenePipeline(const std::shared_ptr<VulkanDevice> &device,
  vk::PipelineLayout layout,
  vk::Format color_format,
  vk::Format depth_format) -> vk::Pipeline
{
    // Its depth is a copy that only the BLEND meshes after it test against.
    return buildForwardOverPicture(device,
      layout,
      color_format,
      depth_format,
      { "glass", kNearerOrLevel, false, true, vk::SampleCountFlagBits::e1 });
}

void Kataglyphis::VulkanRendererInternals::Rasterizer::shaderHotReload(
  std::span<const vk::DescriptorSetLayout> descriptor_set_layouts)
{
    const bool draws_indirect = graphics_pipeline_indirect || multisampled_pipeline_indirect;
    destroyDerivedPipelines();
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), graphics_pipeline, pipeline_layout);
    createGraphicsPipeline(descriptor_set_layouts);
    if (draws_indirect) { createIndirectPipelines(); }
}

void Kataglyphis::VulkanRendererInternals::Rasterizer::createIndirectPipelines()
{
    // SSAO's prepass has one sample a pixel whatever the forward pass has.
    if (!prepass_pipeline_indirect) {
        prepass_pipeline_indirect = buildOpaquePipeline(OpaquePass::DepthPrepass, true, "depth prepass, indirect");
    }
    if (multisampled()) {
        if (!multisampled_pipeline_indirect) {
            multisampled_pipeline_indirect =
              buildOpaquePipeline(OpaquePass::Forward, true, "forward, multisampled, indirect", targetSamples);
        }
        return;
    }
    if (graphics_pipeline_indirect) { return; }
    graphics_pipeline_indirect = buildOpaquePipeline(OpaquePass::Forward, true, "forward, indirect");
    graphics_pipeline_prepass_depth_indirect =
      buildOpaquePipeline(OpaquePass::ForwardOverPrepass, true, "forward over the prepass depth, indirect");
}

auto Kataglyphis::VulkanRendererInternals::Rasterizer::recordOpaque(vk::CommandBuffer commandBuffer,
  OpaquePass pass,
  DrawList list,
  Scene *scene,
  std::span<const vk::DescriptorSet> descriptorSets,
  const std::optional<FrustumPlanes> &cameraFrustum,
  const std::optional<LodView> &lod,
  const OcclusionCuller *culler) -> MeshDrawStats
{
    CulledPass drawn_with{ .layout = pipeline_layout,
        .pushConstantStages = push_constant_range.stageFlags,
        .direct = graphics_pipeline,
        .indirect = graphics_pipeline_indirect };
    if (pass == OpaquePass::Forward && multisampled()) {
        drawn_with.direct = multisampled_pipeline;
        drawn_with.indirect = multisampled_pipeline_indirect;
    } else if (pass == OpaquePass::ForwardOverPrepass) {
        drawn_with.direct = graphics_pipeline_prepass_depth;
        drawn_with.indirect = graphics_pipeline_prepass_depth_indirect;
    } else if (pass == OpaquePass::DepthPrepass) {
        drawn_with.direct = prepass_pipeline;
        drawn_with.indirect = prepass_pipeline_indirect;
    }
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, drawn_with.direct);
    // The set is identical for every mesh: bind once, not per draw.
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline_layout, 0, descriptorSets, nullptr);
    if (culler != nullptr) {
        return culler->recordDraws(
          commandBuffer, list, drawn_with, *scene, cameraFrustum, lod, pushConstant, sceneBehind == nullptr);
    }
    return recordSceneMeshDraws(commandBuffer,
      pipeline_layout,
      drawn_with.pushConstantStages,
      scene,
      cameraFrustum,
      lod,
      pushConstant,
      sceneBehind != nullptr ? MeshChoice::Solid : MeshChoice::All);
}

void Kataglyphis::VulkanRendererInternals::Rasterizer::recordDepthPrepass(vk::CommandBuffer &commandBuffer,
  Scene *scene,
  std::span<const vk::DescriptorSet> descriptorSets,
  const std::optional<FrustumPlanes> &cameraFrustum,
  const std::optional<LodView> &lod,
  OcclusionCuller *culler)
{
    prepassMeshesDrawn = 0;
    if (descriptorSets.empty()) {
        spdlog::error("Rasterizer::recordDepthPrepass called with an empty shared descriptor set span");
        return;
    }
    if (!prepassDepthImage) {
        spdlog::error("Rasterizer::recordDepthPrepass: SSAO's prepass depth was not made; drawing nothing.");
        return;
    }
    const vk::Extent2D extent = targetExtent;
    const vk::Image depth_image = prepassDepthImage->getImage();
    const vk::ImageAspectFlags depth_aspect = depthStencilTransitionAspect(depth_format);

    // The last frame's SSAO, forward pass and clouds read it; the clear overwrites it.
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(depth_image,
        vk::ImageLayout::eUndefined,
        vk::ImageLayout::eDepthStencilAttachmentOptimal,
        vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader
          | vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
        vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eDepthStencilAttachmentRead,
        vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
        vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
        depth_aspect));

    const auto draw = [&](vk::AttachmentLoadOp load, DrawList list) {
        const vk::RenderingAttachmentInfo depth_attachment =
          buildRenderingAttachmentInfo(prepassDepthImage->getImageView(),
            vk::ImageLayout::eDepthStencilAttachmentOptimal,
            load,
            vk::AttachmentStoreOp::eStore,
            vk::ClearValue{ vk::ClearDepthStencilValue{ FAR_DEPTH, 0 } });
        commandBuffer.beginRendering(buildRenderingInfo(extent, {}, &depth_attachment));
        setFullExtentViewportAndScissor(commandBuffer, extent);
        prepassMeshesDrawn +=
          recordOpaque(commandBuffer, OpaquePass::DepthPrepass, list, scene, descriptorSets, cameraFrustum, lod, culler)
            .drawn;
        commandBuffer.endRendering();
    };
    draw(vk::AttachmentLoadOp::eClear, culler != nullptr ? culler->firstList() : DrawList::All);
    if (culler != nullptr) {
        const DrawList second_list =
          culler->cullAgainst(commandBuffer, depth_image, prepassDepthImage->getImageView(), depth_aspect);
        draw(vk::AttachmentLoadOp::eLoad, second_list);
    }

    // SSAO's occlusion pass reads it in its fragment shader.
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(depth_image,
        vk::ImageLayout::eDepthStencilAttachmentOptimal,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
        vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
        vk::PipelineStageFlagBits2::eFragmentShader,
        vk::AccessFlagBits2::eShaderSampledRead,
        depth_aspect));
}

void Kataglyphis::VulkanRendererInternals::Rasterizer::setPushConstant(PushConstantRasterizer push_constant)
{ this->pushConstant = push_constant; }

namespace {
// What the forward pass drew of depth, for the passes that sample it; over the prepass it only tested against it.
vk::ImageMemoryBarrier2
  depthToSampled(vk::Image depth, vk::ImageLayout drawn, bool onlyTested, vk::ImageAspectFlags aspect)
{
    return Kataglyphis::buildImageMemoryBarrier(depth,
      drawn,
      vk::ImageLayout::eShaderReadOnlyOptimal,
      vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
      onlyTested ? vk::AccessFlagBits2::eDepthStencilAttachmentRead : vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
      vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
      vk::AccessFlagBits2::eShaderSampledRead,
      aspect);
}
}// namespace

void Kataglyphis::VulkanRendererInternals::Rasterizer::beginGlass(vk::CommandBuffer commandBuffer,
  uint32_t imageIndex,
  Kataglyphis::Texture &sceneColor,
  Kataglyphis::Texture &passDepth,
  vk::ImageLayout depthLayout,
  vk::RenderingAttachmentInfo color,
  vk::RenderingAttachmentInfo depth)
{
    const vk::ImageAspectFlags depth_aspect = depthStencilTransitionAspect(depth_format);
    const bool only_tested = depthLayout == vk::ImageLayout::eDepthStencilReadOnlyOptimal;
    recordImageBarrier(commandBuffer, depthToSampled(passDepth.getImage(), depthLayout, only_tested, depth_aspect));
    if (multisampled()) {
        // The clouds and the temporal stage read this one too: resolved now, it holds no glass.
        depthResolvePass.recordCommands(commandBuffer,
          imageIndex,
          depthSamplesImage->getImageView(),
          targetExtent,
          *depthBufferImage,
          *depthSpreadImage);
        depthWasResolved = true;
    }
    sceneBehind->recordCommands(commandBuffer, sceneColor, multisampled() ? *depthBufferImage : passDepth);

    color.loadOp = vk::AttachmentLoadOp::eLoad;
    depth.loadOp = vk::AttachmentLoadOp::eLoad;
    if (multisampled()) {
        // The samples go on, colour and depth; nothing reads their depth again.
        const std::array<vk::ImageMemoryBarrier2, 2> samples_kept = {
            buildImageMemoryBarrier(colorSamplesImage->getImage(),
              vk::ImageLayout::eColorAttachmentOptimal,
              vk::ImageLayout::eColorAttachmentOptimal,
              vk::PipelineStageFlagBits2::eColorAttachmentOutput,
              vk::AccessFlagBits2::eColorAttachmentWrite,
              vk::PipelineStageFlagBits2::eColorAttachmentOutput,
              vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite),
            buildImageMemoryBarrier(passDepth.getImage(),
              vk::ImageLayout::eShaderReadOnlyOptimal,
              vk::ImageLayout::eDepthStencilAttachmentOptimal,
              vk::PipelineStageFlagBits2::eFragmentShader,
              vk::AccessFlagBits2::eNone,
              vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
              vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
              depth_aspect),
        };
        recordImageBarriers(commandBuffer, samples_kept);
    } else {
        depth.imageView = sceneBehind->glassDepthView();
        depth.imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
    }
    depth.storeOp = vk::AttachmentStoreOp::eDontCare;
    commandBuffer.beginRendering(
      buildRenderingInfo(targetExtent, std::span<const vk::RenderingAttachmentInfo>(&color, 1), &depth));
    setFullExtentViewportAndScissor(commandBuffer, targetExtent);
}

auto Kataglyphis::VulkanRendererInternals::Rasterizer::recordGlass(vk::CommandBuffer commandBuffer,
  Scene *scene,
  std::span<const vk::DescriptorSet> descriptorSets,
  const std::optional<FrustumPlanes> &cameraFrustum,
  const std::optional<LodView> &lod) -> MeshDrawStats
{
    commandBuffer.bindPipeline(
      vk::PipelineBindPoint::eGraphics, multisampled() ? multisampled_pipeline : graphics_pipeline);
    // The picture's own set 0 replaced the shared one.
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline_layout, 0, descriptorSets, nullptr);
    setFaceDepthBias(commandBuffer, false);
    return recordSceneMeshDraws(commandBuffer,
      pipeline_layout,
      push_constant_range.stageFlags,
      scene,
      cameraFrustum,
      lod,
      pushConstant,
      MeshChoice::Glass);
}

void Kataglyphis::VulkanRendererInternals::Rasterizer::recordCommands(vk::CommandBuffer &commandBuffer,
  uint32_t imageIndex,
  Texture &sceneColor,
  Scene *scene,
  std::span<const vk::DescriptorSet> descriptorSets,
  const glm::vec3 &eye,
  const std::optional<FrustumPlanes> &cameraFrustum,
  const std::optional<LodView> &lod,
  const std::function<void(vk::CommandBuffer)> &drawSky,
  bool depthFromPrepass,
  OcclusionCuller *culler,
  bool depthIsRead,
  bool underWireframe,
  bool samplesAreRead,
  const std::function<void(vk::CommandBuffer)> &drawOver)
{
    depthWasResolved = false;
    // Every draw reads set 0, as Clouds::recordComputeCommands' dispatch does.
    if (descriptorSets.empty()) {
        spdlog::error("Rasterizer::recordCommands called with an empty shared descriptor set span");
        return;
    }
    if (depthFromPrepass && !hasPrepassDepth()) {
        spdlog::error("Rasterizer::recordCommands: SSAO's prepass depth was not made; drawing nothing.");
        return;
    }
    const bool resolves = multisampled();
    if (depthFromPrepass && resolves) {
        spdlog::error("Rasterizer::recordCommands: the prepass has one sample a pixel; drawing nothing.");
        return;
    }
    const bool in_halves = culler != nullptr && !depthFromPrepass;
    if ((in_halves || sceneBehind != nullptr) && resolves && !targetSampleUses.inHalves) {
        spdlog::error("Rasterizer::recordCommands: the samples were made for one scope; drawing nothing.");
        return;
    }

    const vk::Image offscreen_image = sceneColor.getImage();
    // Over the prepass, the depth it wrote is this pass's: SSAO sampled it and left it readable.
    Texture &pass_depth = depthFromPrepass ? *prepassDepthImage : resolves ? *depthSamplesImage : *depthBufferImage;
    const vk::Image depth_image = pass_depth.getImage();
    const vk::ImageAspectFlags depth_aspect = depthStencilTransitionAspect(depth_format);
    const vk::ImageLayout depth_layout = depthFromPrepass ? vk::ImageLayout::eDepthStencilReadOnlyOptimal
                                                          : vk::ImageLayout::eDepthStencilAttachmentOptimal;

    const vk::PipelineStageFlags2 depth_tests =
      vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;
    const vk::AccessFlags2 depth_read_write =
      vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    // Frames in flight share the depth: this waits out the last frame's use, or only SSAO's read over the prepass.
    const vk::ImageMemoryBarrier2 depth_to_attachment =
      depthFromPrepass
        ? buildImageMemoryBarrier(depth_image,
            vk::ImageLayout::eShaderReadOnlyOptimal,
            depth_layout,
            vk::PipelineStageFlagBits2::eFragmentShader,
            vk::AccessFlagBits2::eShaderSampledRead,
            depth_tests,
            vk::AccessFlagBits2::eDepthStencilAttachmentRead,
            depth_aspect)
        : buildImageMemoryBarrier(depth_image,
            vk::ImageLayout::eUndefined,
            depth_layout,
            depth_tests | vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
            vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
            depth_tests,
            depth_read_write,
            depth_aspect);
    const bool stores_samples = resolves && samplesAreRead && static_cast<bool>(getColorSamplesImageView());
    // UNDEFINED: each cleared or resolved into; frames in flight share them, so this waits out the last one's use.
    std::vector<vk::ImageMemoryBarrier2> to_attachment = {
        buildImageMemoryBarrier(offscreen_image,
          vk::ImageLayout::eUndefined,
          vk::ImageLayout::eColorAttachmentOptimal,
          vk::PipelineStageFlagBits2::eColorAttachmentOutput | vk::PipelineStageFlagBits2::eFragmentShader
            | vk::PipelineStageFlagBits2::eComputeShader,
          vk::AccessFlagBits2::eColorAttachmentWrite,
          vk::PipelineStageFlagBits2::eColorAttachmentOutput,
          vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite),
        depth_to_attachment,
    };
    if (resolves) {
        to_attachment.push_back(buildImageMemoryBarrier(colorSamplesImage->getImage(),
          vk::ImageLayout::eUndefined,
          vk::ImageLayout::eColorAttachmentOptimal,
          vk::PipelineStageFlagBits2::eColorAttachmentOutput | vk::PipelineStageFlagBits2::eFragmentShader,
          vk::AccessFlagBits2::eColorAttachmentWrite,
          vk::PipelineStageFlagBits2::eColorAttachmentOutput,
          vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite));
    }
    recordImageBarriers(commandBuffer, to_attachment);

    const vk::ClearValue no_color{ vk::ClearColorValue{ std::array<float, 4>{ 0.0F, 0.0F, 0.0F, 0.0F } } };
    // The plain mean of the HDR samples, as the Rust renderer resolves them.
    const vk::RenderingAttachmentInfo color_attachment =
      resolves
        ? buildResolvingAttachmentInfo(colorSamplesImage->getImageView(),
            sceneColor.getImageView(),
            no_color,
            stores_samples || sceneBehind != nullptr ? vk::AttachmentStoreOp::eStore : vk::AttachmentStoreOp::eDontCare)
        : buildRenderingAttachmentInfo(sceneColor.getImageView(),
            vk::ImageLayout::eColorAttachmentOptimal,
            vk::AttachmentLoadOp::eClear,
            vk::AttachmentStoreOp::eStore,
            no_color);
    // The samples leave the pass only for the depth resolve, and that runs only for a reader.
    const bool resolves_depth = resolves && (depthIsRead || sceneBehind != nullptr);
    // Stored: the clouds stop their march at it; over the prepass it stays read-only, since a store is a write.
    const vk::RenderingAttachmentInfo depth_attachment =
      depthFromPrepass
        ? buildRenderingAttachmentInfo(
            pass_depth.getImageView(), depth_layout, vk::AttachmentLoadOp::eLoad, vk::AttachmentStoreOp::eNone)
        : buildRenderingAttachmentInfo(pass_depth.getImageView(),
            depth_layout,
            vk::AttachmentLoadOp::eClear,
            resolves && !resolves_depth ? vk::AttachmentStoreOp::eDontCare : vk::AttachmentStoreOp::eStore,
            vk::ClearValue{ vk::ClearDepthStencilValue{ FAR_DEPTH, 0 } });
    // The first of two halves leaves all it drew to the second, which alone resolves.
    vk::RenderingAttachmentInfo color_first = color_attachment;
    vk::RenderingAttachmentInfo depth_first = depth_attachment;
    if (in_halves) {
        color_first.storeOp = vk::AttachmentStoreOp::eStore;
        color_first.resolveMode = vk::ResolveModeFlagBits::eNone;
        color_first.resolveImageView = nullptr;
        depth_first.storeOp = vk::AttachmentStoreOp::eStore;
    }

    commandBuffer.beginRendering(
      buildRenderingInfo(targetExtent, std::span<const vk::RenderingAttachmentInfo>(&color_first, 1), &depth_first));

    setFullExtentViewportAndScissor(commandBuffer, targetExtent);

    // Kept over both halves and their pipelines, which all take it dynamically.
    setFaceDepthBias(commandBuffer, underWireframe);
    const OpaquePass pass = depthFromPrepass ? OpaquePass::ForwardOverPrepass : OpaquePass::Forward;
    // The Early list, or after SSAO's prepass, which culled by its own depth, all that it drew.
    const DrawList first_list = culler != nullptr ? culler->firstList() : DrawList::All;
    MeshDrawStats draw_stats =
      recordOpaque(commandBuffer, pass, first_list, scene, descriptorSets, cameraFrustum, lod, culler);
    if (in_halves) {
        commandBuffer.endRendering();
        const DrawList second_list =
          culler->cullAgainst(commandBuffer, depth_image, pass_depth.getImageView(), depth_aspect, getSamples());
        recordImageBarrier(commandBuffer,
          buildImageMemoryBarrier(resolves ? colorSamplesImage->getImage() : offscreen_image,
            vk::ImageLayout::eColorAttachmentOptimal,
            vk::ImageLayout::eColorAttachmentOptimal,
            vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            vk::AccessFlagBits2::eColorAttachmentWrite,
            vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite));
        vk::RenderingAttachmentInfo color_kept = color_attachment;
        color_kept.loadOp = vk::AttachmentLoadOp::eLoad;
        vk::RenderingAttachmentInfo depth_kept = depth_attachment;
        depth_kept.loadOp = vk::AttachmentLoadOp::eLoad;
        commandBuffer.beginRendering(
          buildRenderingInfo(targetExtent, std::span<const vk::RenderingAttachmentInfo>(&color_kept, 1), &depth_kept));
        draw_stats.calls +=
          recordOpaque(commandBuffer, pass, second_list, scene, descriptorSets, cameraFrustum, lod, culler).calls;
    }
    meshesDrawn = draw_stats.drawn;
    meshesConsidered = draw_stats.considered;
    drawCalls = draw_stats.calls;
    trianglesDrawn = draw_stats.triangles;

    // After the opaque draws, so it fills only what they left cleared; before BLEND, which shows it through.
    if (drawSky) { drawSky(commandBuffer); }

    if (sceneBehind != nullptr) {
        commandBuffer.endRendering();
        beginGlass(commandBuffer, imageIndex, sceneColor, pass_depth, depth_layout, color_attachment, depth_attachment);
        const MeshDrawStats glass = recordGlass(commandBuffer, scene, descriptorSets, cameraFrustum, lod);
        meshesDrawn += glass.drawn;
        drawCalls += glass.calls;
        trianglesDrawn += glass.triangles;
    }

    // glTF BLEND last, farthest first, over the opaque colour and sky and against their depth.
    const std::vector<BlendDraw> blend_draws =
      underWireframe ? std::vector<BlendDraw>{} : collectBlendDraws(scene, cameraFrustum, lod, eye);
    if (!blend_draws.empty()) {
        commandBuffer.bindPipeline(
          vk::PipelineBindPoint::eGraphics, resolves ? multisampled_transparent_pipeline : transparent_pipeline);
        // The sky's own set 0 replaced the shared one.
        commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline_layout, 0, descriptorSets, nullptr);
        const MeshDrawStats blended = recordBlendDraws(commandBuffer,
          pipeline_layout,
          vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
          scene,
          blend_draws,
          pushConstant);
        meshesDrawn += blended.drawn;
        drawCalls += blended.calls;
        trianglesDrawn += blended.triangles;
    }
    if (drawOver) { drawOver(commandBuffer); }

    commandBuffer.endRendering();

    // Both leave for sampling: post reads the colour, the clouds, the temporal stage or the depth resolve the depth.
    std::vector<vk::ImageMemoryBarrier2> to_sampled = {
        buildImageMemoryBarrier(offscreen_image,
          vk::ImageLayout::eColorAttachmentOptimal,
          vk::ImageLayout::eShaderReadOnlyOptimal,
          vk::PipelineStageFlagBits2::eColorAttachmentOutput,
          vk::AccessFlagBits2::eColorAttachmentWrite,
          vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
          vk::AccessFlagBits2::eShaderSampledRead),
    };
    // Taken for the glass, it is sampleable already.
    if (sceneBehind == nullptr) {
        to_sampled.push_back(depthToSampled(depth_image, depth_layout, depthFromPrepass, depth_aspect));
    }
    if (stores_samples) {
        to_sampled.push_back(buildImageMemoryBarrier(colorSamplesImage->getImage(),
          vk::ImageLayout::eColorAttachmentOptimal,
          vk::ImageLayout::eShaderReadOnlyOptimal,
          vk::PipelineStageFlagBits2::eColorAttachmentOutput,
          vk::AccessFlagBits2::eColorAttachmentWrite,
          vk::PipelineStageFlagBits2::eFragmentShader,
          vk::AccessFlagBits2::eShaderSampledRead));
    }
    recordImageBarriers(commandBuffer, to_sampled);

    if (resolves_depth && sceneBehind == nullptr) {
        depthResolvePass.recordCommands(commandBuffer,
          imageIndex,
          depthSamplesImage->getImageView(),
          targetExtent,
          *depthBufferImage,
          *depthSpreadImage);
        depthWasResolved = true;
    }
}

void Kataglyphis::VulkanRendererInternals::Rasterizer::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }

    takeFrameTextures().clear();

    destroyDerivedPipelines();
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), graphics_pipeline, pipeline_layout);
    depthResolvePass.cleanUp();

    device.reset();
}

void Kataglyphis::VulkanRendererInternals::Rasterizer::destroyDerivedPipelines()
{
    for (vk::Pipeline *pipeline : { &transparent_pipeline,
           &prepass_pipeline,
           &graphics_pipeline_prepass_depth,
           &multisampled_pipeline,
           &multisampled_transparent_pipeline,
           &multisampled_pipeline_indirect,
           &graphics_pipeline_indirect,
           &graphics_pipeline_prepass_depth_indirect,
           &prepass_pipeline_indirect }) {
        if (*pipeline) { device->getLogicalDevice().destroyPipeline(*pipeline); }
        *pipeline = nullptr;
    }
}

Kataglyphis::VulkanRendererInternals::Rasterizer::~Rasterizer() { cleanUp(); }

auto Kataglyphis::VulkanRendererInternals::Rasterizer::takeFrameTextures()
  -> std::vector<std::unique_ptr<Kataglyphis::Texture>>
{
    std::vector<std::unique_ptr<Texture>> taken;
    for (std::unique_ptr<Texture> *target :
      { &depthBufferImage, &prepassDepthImage, &colorSamplesImage, &depthSamplesImage, &depthSpreadImage }) {
        taken.push_back(std::move(*target));
    }
    return taken;
}

void Kataglyphis::VulkanRendererInternals::Rasterizer::recreateFrameResources(const RetireSink &retire,
  vk::Extent2D extent,
  uint32_t imageCount)
{
    depthResolvePass.recreateFrameResources(imageCount);
    if (!hasFrameTargets()) { return; }
    const bool with_prepass_depth = hasPrepassDepth();
    retireInto(retire, takeFrameTextures());

    createFrameTargets(extent, with_prepass_depth, targetSamples, targetSampleUses);
}

void Kataglyphis::VulkanRendererInternals::Rasterizer::createFrameTargets(vk::Extent2D extent,
  bool withPrepassDepth,
  vk::SampleCountFlagBits samples,
  ColorSampleUses uses)
{
    releaseFrameTargets();
    targetExtent = extent;
    targetSamples = samples;
    targetSampleUses = samples != vk::SampleCountFlagBits::e1 ? uses : ColorSampleUses{};
    createTextures();
    if (multisampled()) {
        createSampleTextures();
        if (!multisampled_pipeline) { createMultisampledPipelines(); }
    }
    if (withPrepassDepth) { createPrepassDepth(); }
}

auto Kataglyphis::VulkanRendererInternals::Rasterizer::frameTargetTextures() const
  -> std::vector<Kataglyphis::Texture *>
{
    if (!hasFrameTargets()) { return {}; }
    std::vector<Kataglyphis::Texture *> textures{ depthBufferImage.get() };
    if (hasPrepassDepth()) { textures.push_back(prepassDepthImage.get()); }
    if (multisampled()) {
        textures.insert(textures.end(), { colorSamplesImage.get(), depthSamplesImage.get(), depthSpreadImage.get() });
    }
    return textures;
}

void Kataglyphis::VulkanRendererInternals::Rasterizer::createPushConstantRange()
{
    // Fragment too: the frag shader indexes object_description with it.
    push_constant_range.stageFlags = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
    push_constant_range.offset = 0;
    push_constant_range.size = sizeof(PushConstantRasterizer);
}

void Kataglyphis::VulkanRendererInternals::Rasterizer::createTextures()
{
    // No transition here: recordCommands() performs the first one from eUndefined every frame.
    depthBufferImage = std::make_unique<Texture>();
    // Sampled view: exactly one aspect, not depthStencilTransitionAspect. See its doc comment.
    std::ignore = createDepthAttachment(*depthBufferImage,
      device,
      targetExtent,
      // Copied for the glass.
      vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferSrc,
      vk::ImageAspectFlagBits::eDepth,
      "forward depth");
}

void Kataglyphis::VulkanRendererInternals::Rasterizer::createSampleTextures()
{
    // No layout yet: the pass takes each from UNDEFINED, and nothing samples one before it has drawn.
    colorSamplesImage = std::make_unique<Texture>();
    vk::ImageUsageFlags color_usage = vk::ImageUsageFlagBits::eColorAttachment;
    if (targetSampleUses.read) { color_usage |= vk::ImageUsageFlagBits::eSampled; }
    // Samples that end with the pass's one scope need no memory on a tile-based GPU.
    if (targetSampleUses == ColorSampleUses{}) { color_usage |= vk::ImageUsageFlagBits::eTransientAttachment; }
    createColorAttachment(
      *colorSamplesImage, device, targetExtent, OFFSCREEN_FORMAT, color_usage, "forward colour samples", targetSamples);
    depthSamplesImage = std::make_unique<Texture>();
    std::ignore = createDepthAttachment(*depthSamplesImage,
      device,
      targetExtent,
      vk::ImageUsageFlagBits::eSampled,
      vk::ImageAspectFlagBits::eDepth,
      "forward depth samples",
      targetSamples);
    depthSpreadImage = std::make_unique<Texture>();
    createColorAttachment(*depthSpreadImage,
      device,
      targetExtent,
      DepthResolvePass::kSpreadFormat,
      vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
      "forward depth spread");
}

void Kataglyphis::VulkanRendererInternals::Rasterizer::createMultisampledPipelines()
{
    multisampled_pipeline = buildOpaquePipeline(OpaquePass::Forward, false, "forward, multisampled", targetSamples);
    multisampled_transparent_pipeline =
      buildTransparentScenePipeline(device, pipeline_layout, OFFSCREEN_FORMAT, depth_format, targetSamples);
}

void Kataglyphis::VulkanRendererInternals::Rasterizer::createPrepassDepth()
{
    // No transition here either: recordDepthPrepass() draws it from eUndefined before SSAO reads it.
    prepassDepthImage = std::make_unique<Texture>();
    std::ignore = createDepthAttachment(*prepassDepthImage,
      device,
      targetExtent,
      vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferSrc,
      vk::ImageAspectFlagBits::eDepth,
      "forward depth prepass");
}

void Kataglyphis::VulkanRendererInternals::Rasterizer::createGraphicsPipeline(
  std::span<const vk::DescriptorSetLayout> descriptorSetLayouts)
{
    const std::array<vk::PushConstantRange, 1> push_constant_ranges = { push_constant_range };
    vk::PipelineLayoutCreateInfo pipeline_layout_create_info =
      buildPipelineLayoutCreateInfo(descriptorSetLayouts, push_constant_ranges);

    pipeline_layout = vkCheck(device->getLogicalDevice().createPipelineLayout(pipeline_layout_create_info),
      "Failed to create pipeline layout!");
    debug::nameObject(device->getLogicalDevice(), pipeline_layout, "forward layout");

    graphics_pipeline = buildOpaquePipeline(OpaquePass::Forward, false, "forward");
    graphics_pipeline_prepass_depth =
      buildOpaquePipeline(OpaquePass::ForwardOverPrepass, false, "forward over the prepass depth");
    prepass_pipeline = buildOpaquePipeline(OpaquePass::DepthPrepass, false, "depth prepass");
    transparent_pipeline = buildTransparentScenePipeline(
      device, pipeline_layout, OFFSCREEN_FORMAT, depth_format, vk::SampleCountFlagBits::e1);
    if (multisampled()) { createMultisampledPipelines(); }
}

auto Kataglyphis::VulkanRendererInternals::Rasterizer::buildOpaquePipeline(OpaquePass pass,
  bool indirect,
  const char *name,
  vk::SampleCountFlagBits samples) const -> vk::Pipeline
{
    // Relative path: the engine runs from the repo root.
    std::string const slang_spv_dir = "Resources/ShadersSlang/build/spirv/rasterizer/";
    const MaterialTextureIndexing indexing = device->materialTextureIndexing();
    const bool shades = pass != OpaquePass::DepthPrepass;
    std::string fragment_path;
    if (shades) {
        fragment_path = indirect ? materialShaderPath(slang_spv_dir + "rasterizer.fs_indirect.spv", indexing)
                                 : materialShaderPath(slang_spv_dir + "rasterizer.fs_main.spv", indexing);
    } else {
        fragment_path = indirect
                          ? materialShaderPath(slang_spv_dir + "rasterizer.fs_depth_prepass_indirect.spv", indexing)
                          : materialShaderPath(slang_spv_dir + "rasterizer.fs_depth_prepass.spv", indexing);
    }
    ShaderStagePair stages{ device,
        indirect ? slang_spv_dir + "rasterizer.vs_indirect.spv" : slang_spv_dir + "rasterizer.vs_main.spv",
        fragment_path };

    vk::VertexInputBindingDescription binding_description;
    binding_description.binding = 0;
    binding_description.stride = sizeof(Vertex);
    binding_description.inputRate = vk::VertexInputRate::eVertex;
    const auto attribute_descriptions = vertex::getVertexInputAttributeDesc();

    PipelineBuilder pipeline_builder;
    // A shaded tie passes on both, so it goes to the last draw as over the prepass, where every tied draw passes.
    pipeline_builder.setDepthCompareOp(shades ? kNearerOrLevel : kNearer);
    // Over SSAO's prepass it is never written, since that depth already holds this pass's draws.
    if (pass == OpaquePass::ForwardOverPrepass) { pipeline_builder.setDepthWrite(false); }
    if (shades) { pipeline_builder.setAlphaBlending(true).setDynamicDepthBias(true); }
    const std::vector<vk::Format> color_formats =
      shades ? std::vector<vk::Format>{ OFFSCREEN_FORMAT } : std::vector<vk::Format>{};
    return pipeline_builder.setShaderStages({ stages.stages().begin(), stages.stages().end() })
      .setVertexInput({ binding_description }, { attribute_descriptions.begin(), attribute_descriptions.end() })
      // Dynamic, so doubleSided glTF meshes skip back-face culling and mirrored models flip their winding per draw.
      .setDynamicCulling(true)
      .setSampleCount(samples)
      .setRenderingFormats(color_formats, depth_format)
      .setDebugName(name)
      .build(device->getLogicalDevice(), pipeline_layout, device->getPipelineCache());
}
