module;
#include <memory>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <glm/glm.hpp>
#include <span>
#include <tuple>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "common/FormatHelper.hpp"
#include "common/ImageBarrierHelper.hpp"
#include "common/PipelineLayoutHelper.hpp"
#include "common/RenderingHelper.hpp"
#include "common/SceneDepth.hpp"
#include "common/Utilities.hpp"
#include "common/ViewportHelper.hpp"
#include "renderer/CullUniforms.hpp"
#include "renderer/FrameRetireQueue.hpp"
#include "renderer/LevelOfDetail.hpp"
#include "renderer/pushConstants/PushConstantRasterizer.hpp"
#include "vulkan_base/PhysicalDeviceChoices.hpp"

module kataglyphis.vulkan.deferred_rasterizer;

import kataglyphis.vulkan.vertex;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.image;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.shader_helper;
import kataglyphis.vulkan.pipeline_builder;
import kataglyphis.vulkan.mesh_draw_recorder;
import kataglyphis.vulkan.occlusion_culler;
import kataglyphis.vulkan.scene_behind_stage;
import kataglyphis.vulkan.depth_attachment;
import kataglyphis.vulkan.color_attachment;

using namespace Kataglyphis::VulkanRendererInternals;

DeferredRasterizer::DeferredRasterizer() = default;

void DeferredRasterizer::init(const std::shared_ptr<VulkanDevice> &in_device,
  std::span<const vk::DescriptorSetLayout> geometryLayouts,
  std::span<const vk::DescriptorSetLayout> lightingLayouts)
{
    device = in_device;
    depth_format = chooseDepthFormat(device->getPhysicalDevice());

    createPushConstantRange();
    createPipelines(geometryLayouts, lightingLayouts);
}

void DeferredRasterizer::shaderHotReload(std::span<const vk::DescriptorSetLayout> geometryLayouts,
  std::span<const vk::DescriptorSetLayout> lightingLayouts)
{
    const bool draws_indirect = static_cast<bool>(geometryPipelineIndirect);
    destroyDerivedPipelines();
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), geometryPipeline, geometryPipelineLayout);
    Kataglyphis::destroyPipelineAndLayout(device->getLogicalDevice(), lightingPipeline, lightingPipelineLayout);
    createPipelines(geometryLayouts, lightingLayouts);
    if (draws_indirect) { createIndirectPipelines(); }
}

void DeferredRasterizer::createIndirectPipelines()
{
    if (!geometryPipelineIndirect) { geometryPipelineIndirect = buildGeometryPipeline(true, "g-buffer, indirect"); }
}

void DeferredRasterizer::setPushConstant(PushConstantRasterizer push_constant) { pushConstant = push_constant; }

void DeferredRasterizer::createTextures()
{
    const vk::Extent2D extent = targetExtent;
    auto createAttachment = [&](vk::Format format, vk::ImageUsageFlags usage, const char *name) {
        auto tex = std::make_unique<Texture>();
        createColorAttachment(*tex, device, extent, format, usage, name);
        return tex;
    };

    // Sampled, no position target: the lighting pass texel-fetches these and rebuilds position from depth.
    gBufferNormal = createAttachment(GBUFFER_NORMAL_FORMAT,
      vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
      "g-buffer normal");
    gBufferAlbedo = createAttachment(GBUFFER_ALBEDO_FORMAT,
      vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
      "g-buffer albedo");
    gBufferMaterial = createAttachment(GBUFFER_MATERIAL_FORMAT,
      vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
      "g-buffer material");
    gBufferDielectric = createAttachment(GBUFFER_DIELECTRIC_FORMAT,
      vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
      "g-buffer dielectric");

    // No transition here: recordCommands() performs the first one from eUndefined every frame.
    depthBufferImage = std::make_unique<Texture>();
    // Sampled view: exactly one aspect, not depthStencilTransitionAspect. See its doc comment.
    std::ignore = createDepthAttachment(*depthBufferImage,
      device,
      extent,
      // Copied for the glass.
      vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferSrc,
      vk::ImageAspectFlagBits::eDepth,
      "deferred depth");
}

void DeferredRasterizer::createFrameTargets(vk::Extent2D extent)
{
    releaseFrameTargets();
    targetExtent = extent;
    createTextures();
}

auto DeferredRasterizer::frameTargetTextures() const -> std::vector<Kataglyphis::Texture *>
{
    if (!hasFrameTargets()) { return {}; }
    return {
        gBufferNormal.get(), gBufferAlbedo.get(), gBufferMaterial.get(), gBufferDielectric.get(), depthBufferImage.get()
    };
}

void DeferredRasterizer::createPushConstantRange()
{
    push_constant_range.stageFlags = vk::ShaderStageFlagBits::eAll;
    push_constant_range.offset = 0;
    push_constant_range.size = sizeof(PushConstantRasterizer);
}


void DeferredRasterizer::cleanUp()
{
    // Idempotent: the destructor calls it again after an explicit cleanUp.
    if (!device) { return; }

    auto logicalDevice = device->getLogicalDevice();
    destroyDerivedPipelines();
    Kataglyphis::destroyPipelineAndLayout(logicalDevice, geometryPipeline, geometryPipelineLayout);
    Kataglyphis::destroyPipelineAndLayout(logicalDevice, lightingPipeline, lightingPipelineLayout);

    takeFrameTextures().clear();

    device.reset();
}

DeferredRasterizer::~DeferredRasterizer() { cleanUp(); }

void DeferredRasterizer::destroyDerivedPipelines()
{
    for (vk::Pipeline *pipeline :
      { &transparentPipeline, &layeredPipeline, &glassPipeline, &geometryPipelineIndirect }) {
        if (*pipeline) { device->getLogicalDevice().destroyPipeline(*pipeline); }
        *pipeline = nullptr;
    }
}

auto Kataglyphis::VulkanRendererInternals::DeferredRasterizer::takeFrameTextures()
  -> std::vector<std::unique_ptr<Kataglyphis::Texture>>
{
    std::vector<std::unique_ptr<Texture>> taken;
    for (auto *tex : { &gBufferNormal, &gBufferAlbedo, &gBufferMaterial, &gBufferDielectric, &depthBufferImage }) {
        taken.push_back(std::move(*tex));
    }
    return taken;
}

void Kataglyphis::VulkanRendererInternals::DeferredRasterizer::recreateFrameResources(const RetireSink &retire,
  vk::Extent2D extent)
{
    if (!hasFrameTargets()) { return; }
    retireInto(retire, takeFrameTextures());

    createFrameTargets(extent);
}

void DeferredRasterizer::createPipelines(std::span<const vk::DescriptorSetLayout> geometryLayouts,
  std::span<const vk::DescriptorSetLayout> lightingLayouts)
{
    // Relative path: the engine runs from the repo root.
    std::string const slang_spv_dir = "Resources/ShadersSlang/build/spirv/deferred/";

    const std::array<vk::PushConstantRange, 1> push_constant_ranges = { push_constant_range };
    vk::PipelineLayoutCreateInfo pipelineLayoutInfo =
      buildPipelineLayoutCreateInfo(geometryLayouts, push_constant_ranges);

    geometryPipelineLayout = vkCheck(device->getLogicalDevice().createPipelineLayout(pipelineLayoutInfo),
      "Failed to create deferred geometry pipeline layout!");
    debug::nameObject(device->getLogicalDevice(), geometryPipelineLayout, "g-buffer layout");

    geometryPipeline = buildGeometryPipeline(false, "g-buffer");

    // BLEND has no G-buffer encoding: it is shaded forward over the lit result, as the Rust renderer does.
    transparentPipeline = buildTransparentScenePipeline(
      device, geometryPipelineLayout, FINAL_FORMAT, depth_format, vk::SampleCountFlagBits::e1);
    layeredPipeline = buildLayeredScenePipeline(device, geometryPipelineLayout, FINAL_FORMAT, depth_format);
    glassPipeline = buildGlassScenePipeline(device, geometryPipelineLayout, FINAL_FORMAT, depth_format);

    // Lighting Pipeline (Slang-emitted SPIR-V)
    const bool bends = bindsHiddenWay(device->materialTextureIndexing());
    ShaderStagePair lightStages{ device,
        slang_spv_dir + "deferred.lighting_vs_main.spv",
        bends ? slang_spv_dir + "deferred.lighting_fs_main.spv"
              : slang_spv_dir + "deferred.lighting_fs_own_normal.spv" };

    vk::PipelineLayoutCreateInfo lightPipelineLayoutInfo = buildPipelineLayoutCreateInfo(lightingLayouts);

    lightingPipelineLayout = vkCheck(device->getLogicalDevice().createPipelineLayout(lightPipelineLayoutInfo),
      "Failed to create deferred lighting pipeline layout!");
    debug::nameObject(device->getLogicalDevice(), lightingPipelineLayout, "deferred lighting layout");

    PipelineBuilder lightingPipelineBuilder;
    lightingPipeline = lightingPipelineBuilder
                         .setShaderStages({ lightStages.stages().begin(), lightStages.stages().end() })
                         // Fullscreen triangle from SV_VertexID: no vertex buffer.
                         .setVertexInput({}, {})
                         .setCullMode(vk::CullModeFlagBits::eNone)
                         .setDepthTest(false)
                         .setDepthWrite(false)
                         // No depth attachment: the lighting pass samples the geometry pass's depth instead.
                         .setRenderingFormats({ FINAL_FORMAT })
                         .setDebugName("deferred lighting")
                         .build(device->getLogicalDevice(), lightingPipelineLayout, device->getPipelineCache());
}

auto DeferredRasterizer::buildGeometryPipeline(bool indirect, const char *name) const -> vk::Pipeline
{
    // Relative path: the engine runs from the repo root.
    std::string const slang_spv_dir = "Resources/ShadersSlang/build/spirv/deferred/";
    const MaterialTextureIndexing indexing = device->materialTextureIndexing();
    ShaderStagePair stages{ device,
        indirect ? slang_spv_dir + "deferred.geometry_vs_indirect.spv"
                 : slang_spv_dir + "deferred.geometry_vs_main.spv",
        indirect ? materialShaderPath(slang_spv_dir + "deferred.geometry_fs_indirect.spv", indexing)
                 : materialShaderPath(slang_spv_dir + "deferred.geometry_fs_main.spv", indexing) };

    vk::VertexInputBindingDescription bindingDescription;
    bindingDescription.binding = 0;
    bindingDescription.stride = sizeof(Vertex);
    bindingDescription.inputRate = vk::VertexInputRate::eVertex;
    const auto attributeDescriptions = vertex::getVertexInputAttributeDesc();

    PipelineBuilder builder;
    // As the forward pass tests: a depth tie goes to the last draw on both paths.
    builder.setDepthCompareOp(kNearerOrLevel);
    return builder.setShaderStages({ stages.stages().begin(), stages.stages().end() })
      .setVertexInput({ bindingDescription }, { attributeDescriptions.begin(), attributeDescriptions.end() })
      // Dynamic, so doubleSided meshes skip culling and mirrored models flip their winding here too.
      .setDynamicCulling(true)
      .setDynamicDepthBias(true)
      .setRenderingFormats(
        { GBUFFER_NORMAL_FORMAT, GBUFFER_ALBEDO_FORMAT, GBUFFER_MATERIAL_FORMAT, GBUFFER_DIELECTRIC_FORMAT },
        depth_format)
      .setDebugName(name)
      .build(device->getLogicalDevice(), geometryPipelineLayout, device->getPipelineCache());
}

void DeferredRasterizer::beginOverLit(vk::CommandBuffer commandBuffer,
  Kataglyphis::Texture &sceneColor,
  vk::ImageAspectFlags depth_aspect)
{
    const vk::Image offscreen_image = sceneColor.getImage();
    const vk::Image depth_image = depthBufferImage->getImage();

    // All of it goes onto the lit colour; the depth the lighting pass sampled goes back to an attachment for the test.
    const std::array<vk::ImageMemoryBarrier2, 2> to_blend = {
        buildImageMemoryBarrier(offscreen_image,
          vk::ImageLayout::eColorAttachmentOptimal,
          vk::ImageLayout::eColorAttachmentOptimal,
          vk::PipelineStageFlagBits2::eColorAttachmentOutput,
          vk::AccessFlagBits2::eColorAttachmentWrite,
          vk::PipelineStageFlagBits2::eColorAttachmentOutput,
          vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite),
        buildImageMemoryBarrier(depth_image,
          vk::ImageLayout::eShaderReadOnlyOptimal,
          vk::ImageLayout::eDepthStencilAttachmentOptimal,
          vk::PipelineStageFlagBits2::eFragmentShader,
          vk::AccessFlagBits2::eNone,
          vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
          vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
          depth_aspect),
    };
    recordImageBarriers(commandBuffer, to_blend);

    const vk::RenderingAttachmentInfo colour_attachment = buildRenderingAttachmentInfo(sceneColor.getImageView(),
      vk::ImageLayout::eColorAttachmentOptimal,
      vk::AttachmentLoadOp::eLoad,
      vk::AttachmentStoreOp::eStore,
      vk::ClearValue{});
    // Kept: the clouds stop their march at it.
    const vk::RenderingAttachmentInfo depth_attachment = buildRenderingAttachmentInfo(depthBufferImage->getImageView(),
      vk::ImageLayout::eDepthStencilAttachmentOptimal,
      vk::AttachmentLoadOp::eLoad,
      vk::AttachmentStoreOp::eStore,
      vk::ClearValue{});
    commandBuffer.beginRendering(buildRenderingInfo(
      targetExtent, std::span<const vk::RenderingAttachmentInfo>(&colour_attachment, 1), &depth_attachment));

    setFullExtentViewportAndScissor(commandBuffer, targetExtent);
}

void DeferredRasterizer::recordLayeredPass(vk::CommandBuffer commandBuffer,
  Kataglyphis::Texture &sceneColor,
  Kataglyphis::Scene *scene,
  std::span<const vk::DescriptorSet> descriptorSets,
  const std::optional<FrustumPlanes> &cameraFrustum,
  const std::optional<LodView> &lod,
  vk::ImageAspectFlags depth_aspect)
{
    if (!sceneHasLayeredMesh(scene)) { return; }
    beginOverLit(commandBuffer, sceneColor, depth_aspect);
    recordLayeredMeshes(commandBuffer, scene, descriptorSets, cameraFrustum, lod);
    commandBuffer.endRendering();
    recordDepthToSampled(commandBuffer);
}

MeshDrawStats DeferredRasterizer::recordForwardPass(vk::CommandBuffer &commandBuffer,
  Kataglyphis::Texture &sceneColor,
  Kataglyphis::Scene *scene,
  std::span<const vk::DescriptorSet> descriptorSets,
  const std::vector<BlendDraw> &blend_draws,
  const std::optional<FrustumPlanes> &cameraFrustum,
  const std::optional<LodView> &lod,
  vk::ImageAspectFlags depth_aspect,
  const std::function<void(vk::CommandBuffer)> &drawSky,
  const std::function<void(vk::CommandBuffer)> &drawOver)
{
    beginOverLit(commandBuffer, sceneColor, depth_aspect);
    recordLayeredMeshes(commandBuffer, scene, descriptorSets, cameraFrustum, lod);
    // Where the lighting pass discarded, depth is still 1: there the sky fills in, under BLEND.
    if (drawSky) { drawSky(commandBuffer); }
    MeshDrawStats drawn{ 0, 0, 0, 0 };
    if (sceneBehind != nullptr) {
        drawn = recordGlass(commandBuffer, sceneColor, scene, descriptorSets, cameraFrustum, lod);
    }
    if (!blend_draws.empty()) {
        commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, transparentPipeline);
        commandBuffer.bindDescriptorSets(
          vk::PipelineBindPoint::eGraphics, geometryPipelineLayout, 0, 1, &descriptorSets[0], 0, nullptr);
        const MeshDrawStats blended = recordBlendDraws(
          commandBuffer, geometryPipelineLayout, vk::ShaderStageFlagBits::eAll, scene, blend_draws, pushConstant);
        drawn.drawn += blended.drawn;
        drawn.calls += blended.calls;
        drawn.triangles += blended.triangles;
    }
    if (drawOver) { drawOver(commandBuffer); }

    commandBuffer.endRendering();

    if (sceneBehind == nullptr) { recordDepthToSampled(commandBuffer); }
    return drawn;
}

void DeferredRasterizer::recordDepthToSampled(vk::CommandBuffer commandBuffer) const
{
    // Sampleable again for the clouds' compute read, as the geometry pass left it.
    recordImageBarrier(commandBuffer,
      buildImageMemoryBarrier(depthBufferImage->getImage(),
        vk::ImageLayout::eDepthStencilAttachmentOptimal,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
        vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
        vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
        vk::AccessFlagBits2::eShaderSampledRead,
        depthStencilTransitionAspect(depth_format)));
}

MeshDrawStats DeferredRasterizer::recordGlass(vk::CommandBuffer commandBuffer,
  Kataglyphis::Texture &sceneColor,
  Kataglyphis::Scene *scene,
  std::span<const vk::DescriptorSet> descriptorSets,
  const std::optional<FrustumPlanes> &cameraFrustum,
  const std::optional<LodView> &lod)
{
    commandBuffer.endRendering();
    recordDepthToSampled(commandBuffer);
    sceneBehind->recordCommands(commandBuffer, sceneColor, *depthBufferImage);

    const vk::RenderingAttachmentInfo colour_attachment = buildRenderingAttachmentInfo(sceneColor.getImageView(),
      vk::ImageLayout::eColorAttachmentOptimal,
      vk::AttachmentLoadOp::eLoad,
      vk::AttachmentStoreOp::eStore,
      vk::ClearValue{});
    const vk::RenderingAttachmentInfo depth_attachment = buildRenderingAttachmentInfo(sceneBehind->glassDepthView(),
      vk::ImageLayout::eDepthStencilAttachmentOptimal,
      vk::AttachmentLoadOp::eLoad,
      vk::AttachmentStoreOp::eDontCare,
      vk::ClearValue{});
    commandBuffer.beginRendering(buildRenderingInfo(
      targetExtent, std::span<const vk::RenderingAttachmentInfo>(&colour_attachment, 1), &depth_attachment));
    setFullExtentViewportAndScissor(commandBuffer, targetExtent);
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, glassPipeline);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eGraphics, geometryPipelineLayout, 0, 1, &descriptorSets[0], 0, nullptr);
    return recordSceneMeshDraws(commandBuffer,
      geometryPipelineLayout,
      vk::ShaderStageFlagBits::eAll,
      scene,
      cameraFrustum,
      lod,
      pushConstant,
      MeshChoice::Glass);
}

void DeferredRasterizer::recordLayeredMeshes(vk::CommandBuffer commandBuffer,
  Kataglyphis::Scene *scene,
  std::span<const vk::DescriptorSet> descriptorSets,
  const std::optional<FrustumPlanes> &cameraFrustum,
  const std::optional<LodView> &lod)
{
    if (!sceneHasLayeredMesh(scene)) { return; }
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, layeredPipeline);
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eGraphics, geometryPipelineLayout, 0, 1, &descriptorSets[0], 0, nullptr);
    // The geometry pass has counted these meshes, not their second draw.
    const MeshDrawStats draw_stats = recordSceneMeshDraws(commandBuffer,
      geometryPipelineLayout,
      vk::ShaderStageFlagBits::eAll,
      scene,
      cameraFrustum,
      lod,
      pushConstant,
      MeshChoice::Layered);
    drawCalls += draw_stats.calls;
}

void DeferredRasterizer::recordCommands(vk::CommandBuffer &commandBuffer,
  Kataglyphis::Texture &sceneColor,
  Kataglyphis::Scene *scene,
  std::span<const vk::DescriptorSet> descriptorSets,
  const glm::vec3 &eye,
  const std::optional<FrustumPlanes> &cameraFrustum,
  const std::optional<LodView> &lod,
  const std::function<void(vk::CommandBuffer)> &afterGeometryPass,
  const std::function<void(vk::CommandBuffer)> &drawSky,
  const std::function<void(vk::CommandBuffer)> &beforeLighting,
  OcclusionCuller *culler,
  bool underWireframe,
  const std::function<void(vk::CommandBuffer)> &drawOver,
  const std::function<void(vk::CommandBuffer)> &mirrorLit)
{
    // Both passes bind descriptorSets[0], as Clouds::recordComputeCommands' dispatch does.
    if (descriptorSets.empty()) {
        spdlog::error("DeferredRasterizer::recordCommands called with an empty shared descriptor set span");
        return;
    }

    const vk::Image offscreen_image = sceneColor.getImage();
    const std::array<vk::Image, 4> gbuffer_images = {
        gBufferNormal->getImage(),
        gBufferAlbedo->getImage(),
        gBufferMaterial->getImage(),
        gBufferDielectric->getImage(),
    };
    const vk::Image depth_image = depthBufferImage->getImage();
    const vk::ImageAspectFlags depth_aspect = depthStencilTransitionAspect(depth_format);

    // UNDEFINED: all cleared; every frame in flight shares them, so this waits out the last one's reads and traces.
    const auto colour_to_attachment = [](vk::Image image) {
        return buildImageMemoryBarrier(image,
          vk::ImageLayout::eUndefined,
          vk::ImageLayout::eColorAttachmentOptimal,
          vk::PipelineStageFlagBits2::eColorAttachmentOutput | vk::PipelineStageFlagBits2::eFragmentShader
            | vk::PipelineStageFlagBits2::eComputeShader,
          vk::AccessFlagBits2::eColorAttachmentWrite,
          vk::PipelineStageFlagBits2::eColorAttachmentOutput,
          vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite);
    };
    const std::array<vk::ImageMemoryBarrier2, 6> to_attachment = { colour_to_attachment(gbuffer_images[0]),
        colour_to_attachment(gbuffer_images[1]),
        colour_to_attachment(gbuffer_images[2]),
        colour_to_attachment(gbuffer_images[3]),
        colour_to_attachment(offscreen_image),
        buildImageMemoryBarrier(depth_image,
          vk::ImageLayout::eUndefined,
          vk::ImageLayout::eDepthStencilAttachmentOptimal,
          vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests
            | vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
          vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
          vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
          vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
          depth_aspect) };
    recordImageBarriers(commandBuffer, to_attachment);

    // Geometry pass: the four G-buffer targets and depth.
    const vk::ClearValue clear_zero{ vk::ClearColorValue{ std::array<float, 4>{ 0.0F, 0.0F, 0.0F, 0.0F } } };
    const std::array<vk::RenderingAttachmentInfo, 4> gbuffer_attachments = {
        buildRenderingAttachmentInfo(gBufferNormal->getImageView(),
          vk::ImageLayout::eColorAttachmentOptimal,
          vk::AttachmentLoadOp::eClear,
          vk::AttachmentStoreOp::eStore,
          clear_zero),
        buildRenderingAttachmentInfo(gBufferAlbedo->getImageView(),
          vk::ImageLayout::eColorAttachmentOptimal,
          vk::AttachmentLoadOp::eClear,
          vk::AttachmentStoreOp::eStore,
          clear_zero),
        buildRenderingAttachmentInfo(gBufferMaterial->getImageView(),
          vk::ImageLayout::eColorAttachmentOptimal,
          vk::AttachmentLoadOp::eClear,
          vk::AttachmentStoreOp::eStore,
          vk::ClearValue{ vk::ClearColorValue{ std::array<float, 4>{ 0.0F, 0.0F, 0.0F, 1.0F } } }),
        buildRenderingAttachmentInfo(gBufferDielectric->getImageView(),
          vk::ImageLayout::eColorAttachmentOptimal,
          vk::AttachmentLoadOp::eClear,
          vk::AttachmentStoreOp::eStore,
          clear_zero),
    };
    // Stored: the lighting pass reconstructs position from it and the clouds stop their march at it.
    const vk::RenderingAttachmentInfo depth_attachment = buildRenderingAttachmentInfo(depthBufferImage->getImageView(),
      vk::ImageLayout::eDepthStencilAttachmentOptimal,
      vk::AttachmentLoadOp::eClear,
      vk::AttachmentStoreOp::eStore,
      vk::ClearValue{ vk::ClearDepthStencilValue{ FAR_DEPTH, 0 } });
    commandBuffer.beginRendering(buildRenderingInfo(targetExtent, gbuffer_attachments, &depth_attachment));

    setFullExtentViewportAndScissor(commandBuffer, targetExtent);

    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, geometryPipeline);
    setFaceDepthBias(commandBuffer, underWireframe);

    // Set 0 is identical for every mesh: bind once, not per draw.
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eGraphics, geometryPipelineLayout, 0, 1, &descriptorSets[0], 0, nullptr);

    MeshDrawStats draw_stats{};
    if (culler == nullptr) {
        // objectIndex advances for every mesh, culled ones included, to stay the flat object-description index.
        draw_stats = recordSceneMeshDraws(commandBuffer,
          geometryPipelineLayout,
          vk::ShaderStageFlagBits::eAll,
          scene,
          cameraFrustum,
          lod,
          pushConstant,
          sceneBehind != nullptr ? MeshChoice::Solid : MeshChoice::All);
    } else {
        const CulledPass drawn_with{ .layout = geometryPipelineLayout,
            .pushConstantStages = vk::ShaderStageFlagBits::eAll,
            .direct = geometryPipeline,
            .indirect = geometryPipelineIndirect };
        const bool with_glass = sceneBehind == nullptr;
        draw_stats = culler->recordDraws(
          commandBuffer, culler->firstList(), drawn_with, *scene, cameraFrustum, lod, pushConstant, with_glass);
        commandBuffer.endRendering();
        const DrawList second_list =
          culler->cullAgainst(commandBuffer, depth_image, depthBufferImage->getImageView(), depth_aspect);

        std::array<vk::ImageMemoryBarrier2, 4> to_second_half{};
        std::array<vk::RenderingAttachmentInfo, 4> gbuffer_kept = gbuffer_attachments;
        for (std::size_t i = 0; i < gbuffer_images.size(); ++i) {
            to_second_half[i] = buildImageMemoryBarrier(gbuffer_images[i],
              vk::ImageLayout::eColorAttachmentOptimal,
              vk::ImageLayout::eColorAttachmentOptimal,
              vk::PipelineStageFlagBits2::eColorAttachmentOutput,
              vk::AccessFlagBits2::eColorAttachmentWrite,
              vk::PipelineStageFlagBits2::eColorAttachmentOutput,
              vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite);
            gbuffer_kept[i].loadOp = vk::AttachmentLoadOp::eLoad;
        }
        recordImageBarriers(commandBuffer, to_second_half);
        vk::RenderingAttachmentInfo depth_kept = depth_attachment;
        depth_kept.loadOp = vk::AttachmentLoadOp::eLoad;
        commandBuffer.beginRendering(buildRenderingInfo(targetExtent, gbuffer_kept, &depth_kept));
        draw_stats.calls +=
          culler
            ->recordDraws(commandBuffer, second_list, drawn_with, *scene, cameraFrustum, lod, pushConstant, with_glass)
            .calls;
    }
    meshesDrawn = draw_stats.drawn;
    meshesConsidered = draw_stats.considered;
    drawCalls = draw_stats.calls;
    trianglesDrawn = draw_stats.triangles;

    commandBuffer.endRendering();
    if (afterGeometryPass) { afterGeometryPass(commandBuffer); }

    // The lighting fragment shader samples the G-buffer and depth; depth stays sampleable for the clouds' compute read.
    const auto colour_to_sampled = [](vk::Image image, vk::PipelineStageFlags2 consumers) {
        return buildImageMemoryBarrier(image,
          vk::ImageLayout::eColorAttachmentOptimal,
          vk::ImageLayout::eShaderReadOnlyOptimal,
          vk::PipelineStageFlagBits2::eColorAttachmentOutput,
          vk::AccessFlagBits2::eColorAttachmentWrite,
          consumers,
          vk::AccessFlagBits2::eShaderSampledRead);
    };
    const std::array<vk::ImageMemoryBarrier2, 5> gbuffer_to_sampled = { colour_to_sampled(gbuffer_images[0],
                                                                          vk::PipelineStageFlagBits2::eFragmentShader),
        colour_to_sampled(gbuffer_images[1], vk::PipelineStageFlagBits2::eFragmentShader),
        colour_to_sampled(gbuffer_images[2], vk::PipelineStageFlagBits2::eFragmentShader),
        colour_to_sampled(gbuffer_images[3], vk::PipelineStageFlagBits2::eFragmentShader),
        buildImageMemoryBarrier(depth_image,
          vk::ImageLayout::eDepthStencilAttachmentOptimal,
          vk::ImageLayout::eShaderReadOnlyOptimal,
          vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
          vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
          vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
          vk::AccessFlagBits2::eShaderSampledRead,
          depth_aspect) };
    recordImageBarriers(commandBuffer, gbuffer_to_sampled);
    if (beforeLighting) { beforeLighting(commandBuffer); }

    // Lighting pass: one fullscreen triangle into the offscreen target.
    const vk::RenderingAttachmentInfo lighting_attachment = buildRenderingAttachmentInfo(sceneColor.getImageView(),
      vk::ImageLayout::eColorAttachmentOptimal,
      vk::AttachmentLoadOp::eClear,
      vk::AttachmentStoreOp::eStore,
      clear_zero);
    commandBuffer.beginRendering(
      buildRenderingInfo(targetExtent, std::span<const vk::RenderingAttachmentInfo>(&lighting_attachment, 1), nullptr));

    setFullExtentViewportAndScissor(commandBuffer, targetExtent);

    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, lightingPipeline);

    // descriptorSets[1] holds the G-buffer textures (set 1).
    if (descriptorSets.size() > 1) {
        commandBuffer.bindDescriptorSets(
          vk::PipelineBindPoint::eGraphics, lightingPipelineLayout, 1, 1, &descriptorSets[1], 0, nullptr);
    }
    commandBuffer.bindDescriptorSets(
      vk::PipelineBindPoint::eGraphics, lightingPipelineLayout, 0, 1, &descriptorSets[0], 0, nullptr);

    commandBuffer.draw(3, 1, 0, 0);// Fullscreen triangle

    commandBuffer.endRendering();
    if (mirrorLit) {
        recordLayeredPass(commandBuffer, sceneColor, scene, descriptorSets, cameraFrustum, lod, depth_aspect);
        mirrorLit(commandBuffer);
    }

    const std::vector<BlendDraw> blend_draws =
      underWireframe ? std::vector<BlendDraw>{} : collectBlendDraws(scene, cameraFrustum, lod, eye);
    const MeshDrawStats blended = recordForwardPass(commandBuffer,
      sceneColor,
      scene,
      descriptorSets,
      blend_draws,
      cameraFrustum,
      lod,
      depth_aspect,
      drawSky,
      drawOver);
    meshesDrawn += blended.drawn;
    drawCalls += blended.calls;
    trianglesDrawn += blended.triangles;

    // Post samples the lit result.
    recordImageBarrier(commandBuffer,
      colour_to_sampled(
        offscreen_image, vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader));
}
