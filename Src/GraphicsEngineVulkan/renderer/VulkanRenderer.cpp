module;
#include "common/Fog.hpp"
#include "common/FormatHelper.hpp"
#include "common/FrameSubmitHelper.hpp"
#include "common/GuiModelTransform.hpp"
#include "common/ImageBarrierHelper.hpp"
#include "common/ReferencePicture.hpp"
#include "common/ResultReturningCalls.hpp"
#include "common/SavedViews.hpp"
#include "common/SceneUboMarshal.hpp"
#include "common/Shot.hpp"
#include "common/Utilities.hpp"
#include "common/host_device_shared_vars.hpp"
#include "renderer/ColorTableFile.hpp"
#include "renderer/CullUniforms.hpp"
#include "renderer/DebugLines.hpp"
#include "renderer/DebugView.hpp"
#include "renderer/FrameRetireQueue.hpp"
#include "renderer/HdrDisplay.hpp"
#include "renderer/LevelOfDetail.hpp"
#include "renderer/MaterialPassBindings.hpp"
#include "renderer/PartOutline.hpp"
#include "renderer/Particles.hpp"
#include "renderer/PathTracingDispatch.hpp"
#include "renderer/PathTracingHistory.hpp"
#include "renderer/SwapChainDetails.hpp"
#include "renderer/TemporalScene.hpp"
#include "renderer/TemporalView.hpp"
#include "renderer/accelerationStructures/EmitterTables.hpp"
#include "renderer/accelerationStructures/TlasInstance.hpp"
#include "renderer/pushConstants/PushConstantPost.hpp"
#include "renderer/pushConstants/PushConstantRasterizer.hpp"
#include "renderer/pushConstants/PushConstantRayTracing.hpp"
#include "scene/MeshInstances.hpp"
#include "scene/ModelPicker.hpp"
#include "scene/SceneEdits.hpp"
#include "scene/TextureFit.hpp"
#include "scene/atmospheric_effects/clouds/CloudShadowKey.hpp"
#include "scene/light/punctual_light/TileLightGrid.hpp"
#include "scene/sky_box/SkyBaker.hpp"
#include "scene/sky_box/SkyCells.hpp"
#include "scene/sky_box/SkyUniforms.hpp"
#include "scene/sky_box/SkyVisibility.hpp"
#include "spdlog/spdlog.h"
#include "vulkan_base/PhysicalDeviceChoices.hpp"
#include "vulkan_base/SwapchainChoices.hpp"
#include <optional>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/trigonometric.hpp>
#include <limits>
#include <vulkan/vulkan.hpp>

#define GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_VULKAN

#include <GLFW/glfw3.h>

#include <cstdio>
#include <cstdlib>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <vk_mem_alloc.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <imgui.h>
#include <imgui_internal.h>

#include "common/Globals.hpp"
#include "renderer/SceneUBO.hpp"

module kataglyphis.vulkan.renderer;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.mesh_draw_recorder;
import kataglyphis.vulkan.motion_pass;
import kataglyphis.vulkan.object_description;
import kataglyphis.vulkan.queue_family_indices;
import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.gltf_loader;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.scene_config;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.as_manager;
import kataglyphis.vulkan.compute_bvh;
import kataglyphis.vulkan.scene_emitters;
import kataglyphis.vulkan.raytracing_compute;
import kataglyphis.vulkan.buffer_manager;
import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.camera;
import kataglyphis.vulkan.command_buffer_manager;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.instance;
import kataglyphis.vulkan.render_scale;
import kataglyphis.vulkan.outline_pass;
import kataglyphis.vulkan.gui_overlay;
import kataglyphis.shared.imgui.style;
import kataglyphis.vulkan.render_settings;
import kataglyphis.vulkan.render_stage_registry;
import kataglyphis.vulkan.scene_ubo;
import kataglyphis.vulkan.global_ubo;
import kataglyphis.vulkan.swapchain;
import kataglyphis.vulkan.volume_texture;
import kataglyphis.vulkan.window;
import kataglyphis.vulkan.color_attachment;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.model;
import kataglyphis.vulkan.model_file_kind;
import kataglyphis.shared.frontend.camera_controller;
import kataglyphis.shared.util.utf8_path;

namespace {

// What the frame is for: the swapchain image, or F12's shot.
Kataglyphis::VulkanRendererInternals::OutputTarget outputTargetOf(const Kataglyphis::RenderStageFrame &frame,
  const Kataglyphis::VulkanRendererInternals::OutlineDraw &outline)
{
    return Kataglyphis::VulkanRendererInternals::OutputTarget{ .image = frame.outputImage,
        .view = frame.outputImageView,
        .extent = frame.outputExtent,
        .format = frame.outputFormat,
        .finalLayout = frame.outputLayout,
        .drawsEditor = frame.drawsEditor,
        .outline = outline };
}

// The raster, deferred, compute and traced passes that read the punctual-light rows; the traced ones join with RT.
constexpr vk::PipelineStageFlags2 kLightRowReaders =
  vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader;

// Whoever reads a material: the passes above, the casters' alpha test and the tracers.
constexpr vk::PipelineStageFlags2 kMaterialReaders = vk::PipelineStageFlagBits2::eVertexShader | kLightRowReaders;

// Enough of them that a shot's traced shadows and AO are as steady as the screen's.
constexpr std::uint32_t kTracedOcclusionShotFrames = 32;

// Not transitionImageLayout's eGeneral overload: it derives eAllCommands -> eAllCommands, a full stall every frame.
void recordGeneralImageBarrier(vk::CommandBuffer commandBuffer,
  vk::Image image,
  vk::PipelineStageFlags2 srcStage,
  vk::PipelineStageFlags2 dstStage,
  vk::AccessFlags2 srcAccess,
  vk::AccessFlags2 dstAccess)
{
    Kataglyphis::recordImageBarrier(commandBuffer,
      Kataglyphis::buildImageMemoryBarrier(
        image, vk::ImageLayout::eGeneral, vk::ImageLayout::eGeneral, srcStage, srcAccess, dstStage, dstAccess));
}

// The program's first device, on an instance of its own; without one there is no program, so each step may end it.
Kataglyphis::RendererTarget firstTarget(Kataglyphis::Frontend::Window *window,
  const Kataglyphis::RenderSettings &settings)
{
    const auto instance = std::make_shared<Kataglyphis::VulkanInstance>();
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    Kataglyphis::vkCheck(
      glfwCreateWindowSurface(instance->getVulkanInstance(), window->get_window(), nullptr, &surface),
      "Failed to create a surface!");
    Kataglyphis::RendererTarget target{
        .device = std::make_shared<Kataglyphis::VulkanDevice>(instance, vk::SurfaceKHR(surface)), .swapchain = {}
    };
    target.swapchain.initVulkanContext(
      target.device, window, target.device->getSurface(), settings.renderer.vsync, settings.renderer.hdr);
    return target;
}

}// namespace

Kataglyphis::VulkanRenderer::VulkanRenderer(Kataglyphis::Frontend::Window *in_window,
  Scene *in_scene,
  Camera *in_camera,
  const RenderSettings &settings,
  RendererFeedback &feedback)
  : VulkanRenderer(in_window, in_scene, in_camera, settings, feedback, firstTarget(in_window, settings))
{ scene->beginModelLoadAsync(); }

Kataglyphis::VulkanRenderer::VulkanRenderer(Kataglyphis::Frontend::Window *in_window,
  Scene *in_scene,
  Camera *in_camera,
  const RenderSettings &settings,
  RendererFeedback &feedback,
  RendererTarget target)
  : instance(target.device->getInstance()), device(std::move(target.device)),
    vulkanSwapChain(std::move(target.swapchain)), window(in_window), scene(in_scene), camera(in_camera),
    frameSettings(drawnSettings(settings)), output(feedback)
{
    // What the renderer before this one measured on its own device; the rest of the feedback is about the scene.
    output.tracingReady = false;
    output.loadProgress.clear();
    output.exposureEv.reset();
    output.pathTracingAccumulatedSamples = 0;

    create_command_pool();
    scene->setUploadQueue(uploadQueue);

    output.offersHdr = vulkanSwapChain.offersHdr();
    updateSceneExtent();
    gpuTiming.create(*device, vulkanSwapChain.getNumberSwapChainImages(), output.gpuTimings);
    breadcrumbs.create(device, vulkanSwapChain.getNumberSwapChainImages());
    create_uniform_buffers();
    create_command_buffers();
    // Before the post descriptors, which bind its buffer; the first frame's reduce writes the starting EV.
    exposureStage.init(device, vulkanSwapChain.getNumberSwapChainImages(), manualExposureEv(settings.renderer));
    lastExposureSeconds = settings.time_seconds;
    posePass.init(device, vulkanSwapChain.getNumberSwapChainImages());

    createSynchronization();

    // Post's sets bind a table from their first write on, loaded or not.
    if (!makeColorTable({ .ok = true, .size = 1, .texels = std::vector<float>(4), .error = {} })) {
        vkFail("Failed to upload the colour table's stand-in!");
    }
    // The lit passes' sets bind a grid from their first write on, and read it once a bake is in.
    if (!bindSkyVisibility({ .width = 1, .height = 1, .depth = 1, .texels = std::vector<int8_t>(4) })) {
        vkFail("Failed to upload the sky visibility's stand-in!");
    }
    if (const auto requested = colorTableRequest(); requested.has_value()) {
        const LoadedColorTable table = loadColorTableFile(*requested);
        if (!table.ok || !makeColorTable(table)) {
            spdlog::warn("Showing the picture ungraded: {}", table.ok ? "the table's upload failed" : table.error);
        }
    }

    initDescriptorResources();

    rasterizer.init(device, materialPassLayouts(), vulkanSwapChain.getNumberSwapChainImages());
    deferredRasterizer.init(device, deferredGeometryLayouts(), deferredLightingLayouts());
    occlusionCuller.init(device, vulkanSwapChain.getNumberSwapChainImages());
    // One pipeline for both paths, as the sky has.
    wireframePass.init(device,
      materialPassLayouts(),
      Kataglyphis::VulkanRendererInternals::Rasterizer::OFFSCREEN_FORMAT,
      rasterizer.getDepthFormat());
    debugLinePass.init(device,
      Kataglyphis::VulkanRendererInternals::Rasterizer::OFFSCREEN_FORMAT,
      rasterizer.getDepthFormat(),
      vulkanSwapChain.getNumberSwapChainImages());
    particleStage.init(device,
      Kataglyphis::VulkanRendererInternals::Rasterizer::OFFSCREEN_FORMAT,
      vulkanSwapChain.getNumberSwapChainImages());
    createSceneColor();
    // The drawn raster path's targets only; a switch to the other path frees them.
    std::ignore = allocateRasterPathTargets();
    // Before the shared sets' first write, which binds its occlusion.
    ssaoStage.init(device, graphics_command_pool.get(), vulkanSwapChain.getNumberSwapChainImages());
    sceneBehindStage.init(device, graphics_command_pool.get(), vulkanSwapChain.getNumberSwapChainImages());

    clouds.init(device,
      graphics_command_pool.get(),
      sharedRenderDescriptors.getLayout(),
      sceneExtent(),
      vulkanSwapChain.getNumberSwapChainImages());
    fogStage.init(device, graphics_command_pool.get(), sharedRenderDescriptors.getLayout());
    // Same path as later shadow-setting changes, so the settings' default is the one source of truth.
    reinitShadowMapForCurrentSettings();
    reinitPunctualShadows();

    tracedOcclusionStage.init(device, sharedRenderDescriptors.getLayout(), vulkanSwapChain.getNumberSwapChainImages());
    reflectionStage.init(device, deferredLightingLayouts(), vulkanSwapChain.getNumberSwapChainImages());

    std::array<vk::DescriptorSetLayout, 1> const descriptor_set_layouts_post = { postDescriptors.getLayout() };
    postStage.init(device, editorFormat(), descriptor_set_layouts_post);
    fxaaStage.init(device, editorFormat(), outputExtent(), outputFormat());
    hdrPresentStage.init(device, editorFormat(), vulkanSwapChain.getNumberSwapChainImages());
    outlinePass.init(device, editorFormat(), materialPassLayouts(), vulkanSwapChain.getNumberSwapChainImages());
    hdrPresentStage.recreateFrameResources(outputExtent(), outputFormat(), vulkanSwapChain.getNumberSwapChainImages());
    temporalStage.init(device, vulkanSwapChain.getNumberSwapChainImages());
    const bool cleared = recordAheadOfNextFrame([this](vk::CommandBuffer commands) {
        createPictureTarget(commands);
        bloomStage.init(device, &vulkanSwapChain, commands, pictureExtent(), exposureStage.exposureBuffer());
    });
    if (!cleared) { vkFail("Failed to clear the picture's and bloom's first targets!"); }

    if (tracesRays()) {
        createRaytracingDescriptorResources();

        std::array<vk::DescriptorSetLayout, 2> const layouts = { sharedRenderDescriptors.getLayout(),
            raytracingDescriptors.getLayout() };
        if (device->rayTraversal() == RayTraversal::Hardware) {
            raytracingStage.init(device, layouts);
        } else {
            raytracingComputeStage.init(device, layouts);
            computeBvh.init(device, vulkanSwapChain.getNumberSwapChainImages());
        }
        sceneEmitters.init(device, vulkanSwapChain.getNumberSwapChainImages());
        pathTracing.init(device, layouts);
        denoiseStage.init(device, vulkanSwapChain.getNumberSwapChainImages());
    }

    updateUniforms(scene, camera, settings);
    updateAllDescriptorSets();

    const uint32_t image_count = vulkanSwapChain.getNumberSwapChainImages();
    computedSky.init(device, graphics_command_pool.get(), image_count);
    skyCellsTable.init(
      device, graphics_command_pool.get(), "sky cells", vk::Extent2D{ kSkyCellsEdge, kSkyCellsHeight }, image_count);
    skyBox.init(device, graphics_command_pool.get(), image_count, computedSky.getTableView());
    // One raster sky pipeline serves both paths, so their depth buffers must share a format.
    if (rasterizer.getDepthFormat() != deferredRasterizer.getDepthFormat()) {
        vkFail("The forward and deferred depth formats differ; the sky has one raster pipeline.");
    }
    skyBox.createGraphicsPipelines(
      Kataglyphis::VulkanRendererInternals::Rasterizer::OFFSCREEN_FORMAT, rasterizer.getDepthFormat());
    ambientMaps.init(device, graphics_command_pool.get());
    if (Kataglyphis::Texture *cube_map = skyBox.getCubeMapTexture(); cube_map != nullptr) {
        (void)ambientMaps.bake(*cube_map, skyBox.getCubeFaceSize(), skyBox.getCubeFacesHash());
    }
    output.skyIsAnalytic = skyBox.usesAnalyticSky();

    registerBuiltInStages();

    // Anything depending on scene contents waits for finishModelLoad(), on the frame the model arrives.
    scene->setLoadTarget(loadTargetOf(*device));

    // Descriptors need valid contents before the first frame, while the model still loads.
    create_object_description_buffer();
    updateAllDescriptorSets();

    feedback = output;
}

void Kataglyphis::VulkanRenderer::updateUniforms(Scene *scene_data, Camera *camera_data, const RenderSettings &asked)
{
    const RenderSettings settings = drawnSettings(asked);
    const GUISceneSharedVars &sceneSettings = settings.scene;
    // The docks cover the image's edges, so aspect and centre come from the part the scene shows through.
    const auto &scene_viewport = settings.renderer.scene_viewport;
    const ViewportFraction viewport =
      sanitizeViewportFraction(scene_viewport.x0, scene_viewport.y0, scene_viewport.x1, scene_viewport.y1);
    // The output's: a scaled scene's rounded sides would stretch the image post fills the output with.
    const vk::Extent2D output_extent = outputExtent();
    float const aspect_ratio = viewportAspectRatio(output_extent.width, output_extent.height, viewport);

    // Clamped here: tests and config loads write the settings too. Readers use get_fov(), not the settings value.
    camera_data->set_fov(std::clamp(sceneSettings.camera_fov, kMinViewFov, kMaxViewFov));
    camera_data->set_movement_speed(cameraFlySpeed(sceneSettings.camera_fly_speed));

    globalUBO.view = camera_data->calculate_viewmatrix();
    const glm::mat4 projection =
      makeViewportRemap(viewport)
      * makeVulkanProjection(
        camera_data->get_fov(), aspect_ratio, camera_data->get_near_plane(), camera_data->get_far_plane());
    steadyProjection = projection;
    const int drawn_mode = drawnRenderMode(settings.renderer);
    // Everything that draws or traces the scene goes by this one, so the whole frame moves to its sample.
    const bool resolves = temporalResolves(settings.renderer, drawn_mode);
    const Kataglyphis::VulkanRendererInternals::TemporalSizes sizes{
        .scene = { sceneExtent().width, sceneExtent().height },
        .picture = { output_extent.width, output_extent.height },
    };
    globalUBO.projection = temporalStage.frameProjection(globalUBO.view, projection, sizes, resolves);
    const float mip_bias = resolves ? Kataglyphis::VulkanRendererInternals::temporalMipBias(sizes) : 0.0F;

    fillSceneUboCamera(sceneUBO, camera_data->get_camera_position(), camera_data->get_camera_direction());

    const glm::vec3 towards_sun(sceneSettings.directional_light_direction[0],
      sceneSettings.directional_light_direction[1],
      sceneSettings.directional_light_direction[2]);
    glm::vec4 sun_light(sceneSettings.directional_light_color[0],
      sceneSettings.directional_light_color[1],
      sceneSettings.directional_light_color[2],
      settings.edits.isSunOn() ? sceneSettings.directional_light_radiance : 0.0F);
    skyMode = pickedSkyMode(sceneSettings.skybox_enabled, sceneSettings.atmosphere_enabled);
    const bool computed_sky = skyMode == kSkyModeComputed;
    if (computed_sky) {
        const SkyInputs inputs{ .haze = sceneSettings.atmosphere_haze,
            .towardsSun = towards_sun,
            .light = glm::vec3(sun_light) * sun_light.w };
        skyBakePending |= computedSky.follow(inputs);
        // The setting is the sun over the air, which dims and reddens a low one and hides a set one.
        sun_light = glm::vec4(computedSky.sunlight(), 1.0F);
    }
    if (std::exchange(computedCubesBound, computed_sky) != computed_sky) { markSceneDescriptorsStale(); }
    fillSceneUboDirectionalLight(
      sceneUBO, towards_sun, glm::vec3(sun_light), sun_light.w, sceneSettings.directional_light_ambient);
    // Without soft edges the shadow maps take the sun for one without a size; a traced frame's rays never do.
    const bool sized_sun = sceneSettings.soft_shadow_edges || drawn_mode != 0;
    fillSceneUboSunDisk(sceneUBO, sized_sun ? sceneSettings.directional_light_angular_size : 0.0F);

    // Populate the settings into SceneUBO
    sceneUBO.pcfRadius = clampPcfRadius(sceneSettings.pcf_radius);
    sceneUBO.cascadedShadowIntensity = sceneSettings.cascaded_shadow_intensity;
    // The punctual_shadows stage's own condition, less the traced frames, which never read it.
    sceneUBO.punctualShadowCount = sceneSettings.punctual_shadows_enabled ? punctualShadows.slotCount() : 0U;

    // The scene rect's frustum, as Rust's: the docks are opaque, and the whole image's costs 1.6-1.7x the texel size.
    CascadeFitParams cascadeParams{
        .cameraView = globalUBO.view,
        .cameraFov = camera_data->get_fov(),
        .aspect = aspect_ratio,
        .nearPlane = camera_data->get_near_plane(),
        .farPlane = camera_data->get_far_plane(),
        .lightDir = glm::vec3(sceneUBO.dirLight.direction),
        .shadowDistance = sceneSettings.shadow_distance,
        .splitLambda = sceneSettings.cascade_split_lambda,
    };
    float depth_reach = 1.0F;
    // The world box lets the fit's near plane reach the nearest caster; an empty scene has none to reach.
    if (scene_data != nullptr) {
        const AABB sceneBounds = sceneWorldBounds(*scene_data);
        cascadeParams.hasSceneBounds = sceneBounds.isValid();
        cascadeParams.sceneMin = sceneBounds.min;
        cascadeParams.sceneMax = sceneBounds.max;
        depth_reach = Kataglyphis::VulkanRendererInternals::debugDepthReach(camera_data->get_camera_position(),
          glm::normalize(camera_data->get_camera_direction()),
          sceneBounds.min,
          sceneBounds.max);
    }
    fillSceneUboDebugView(sceneUBO, static_cast<std::uint8_t>(settings.renderer.debug_view), depth_reach);
    dirShadowMap.updateCascades(cascadeParams);

    // Inverses for the clouds compute shader (see GlobalUBO.hpp).
    globalUBO.inv_projection = glm::inverse(globalUBO.projection);
    globalUBO.inv_view = glm::inverse(globalUBO.view);

    const auto &cascadeData = dirShadowMap.getCascadeData();
    const size_t active_cascades = std::min(cascadeData.size(), static_cast<size_t>(CASCADE_COUNT));
    std::array<float, CASCADE_COUNT> cascadeSplitDepths{};
    std::array<glm::mat4, CASCADE_COUNT> cascadeViewProjMatrices{};
    std::array<float, CASCADE_COUNT> cascadeBiasScales{};
    for (size_t i = 0; i < active_cascades; ++i) {
        cascadeSplitDepths[i] = cascadeData[i].splitDepth;
        cascadeViewProjMatrices[i] = cascadeData[i].viewProjMatrix;
        cascadeBiasScales[i] = cascadeData[i].biasScale;
    }
    fillSceneUboCascades(sceneUBO,
      std::span<const float>(cascadeSplitDepths).first(active_cascades),
      std::span<const glm::mat4>(cascadeViewProjMatrices).first(active_cascades),
      sceneSettings.shadows_enabled);
    fillSceneUboCascadeBiasScales(sceneUBO, std::span<const float>(cascadeBiasScales).first(active_cascades));

    fillSceneUboClouds(sceneUBO,
      glm::vec3(
        sceneSettings.cloud_mesh_scale[0], sceneSettings.cloud_mesh_scale[1], sceneSettings.cloud_mesh_scale[2]),
      sceneSettings.cloud_density_multiplier,
      glm::vec3(
        sceneSettings.cloud_mesh_offset[0], sceneSettings.cloud_mesh_offset[1], sceneSettings.cloud_mesh_offset[2]),
      sceneSettings.cloud_coverage_threshold,
      sceneSettings.cloud_num_march_steps,
      sceneSettings.cloud_num_march_steps_to_light,
      sceneSettings.cloud_pillowness,
      sceneSettings.cloud_cirrus_effect,
      sceneSettings.cloud_powder_effect,
      // Clouds nobody draws stand still, or the picture would never count as unchanged.
      sceneSettings.clouds_enabled
        ? cloudWindOffset(
            glm::vec3(sceneSettings.cloud_wind[0], sceneSettings.cloud_wind[1], sceneSettings.cloud_wind[2]),
            settings.time_seconds)
        : glm::vec3(0.0F));
    fillSceneUboCloudAmbient(
      sceneUBO, sceneSettings.skybox_enabled, computed_sky ? computedSky.ambient() : skyBox.getCloudAmbient());
    fillSceneUboCloudShadow(sceneUBO, sceneSettings.clouds_enabled, sceneSettings.cloud_shadows);
    const glm::vec3 sun_travel(sceneUBO.dirLight.direction);
    // The computed sky's cubes are baked in the frame that first samples them.
    fillSceneUboAmbientMaps(sceneUBO,
      sceneSettings.skybox_enabled,
      computed_sky ? ambientMaps.canBakeComputedSky() : ambientMaps.baked(),
      ambientMaps.prefilteredTopMip(),
      computed_sky ? ComputedSky::bakedYaw(sun_travel) : skyBox.skyYaw(sun_travel),
      computed_sky ? glm::vec3(0.0F) : skyBox.groundLight(sun_travel, glm::vec3(sun_light) * sun_light.w));
    followSkyCells(
      drawn_mode == 2 && settings.renderer.pathTracingSampleSky
      && !Kataglyphis::VulkanRendererInternals::resolvePathTracingFurnace(settings.renderer.pathTracingFurnace).on);
    // By how far a depth lies above infinity's, 1 / distance, the lit fragments tell their surface's SSAO from another's.
    sceneUBO.screenOcclusion =
      glm::vec4(frameSsaoStrength(settings.renderer), -globalUBO.projection[2][2], contactReach(), mip_bias);

    // Last: the fog scatters the light set above. Only the path tracer's rays find the sun without the volume.
    const bool fog_is_shadowed = sceneSettings.fog_enabled && drawn_mode != 2 && active_cascades > 0
                                 && (sceneSettings.shadows_enabled || sceneUBO.cloudShadow.x > 0.5F);
    const AABB fog_box =
      scene_data != nullptr ? sceneRestBounds(*scene_data) : AABB{ glm::vec3(1.0F), glm::vec3(-1.0F) };
    sceneUBO.fog = fogParams(FogView{ .enabled = sceneSettings.fog_enabled,
      .density = sceneSettings.fog_density,
      .height = sceneSettings.fog_height,
      .glow = sceneSettings.fog_glow,
      .boxMin = fog_box.min,
      .boxMax = fog_box.max,
      .eye = camera_data->get_camera_position(),
      .view = globalUBO.view,
      .projection = projection,
      .reach = fog_is_shadowed ? cascadeSplitDepths[active_cascades - 1] : 0.0F,
      // A traced shadow takes all of the light.
      .shade = drawn_mode == 0 ? sceneUBO.cascadedShadowIntensity : 1.0F,
      .skyTop = glm::vec3(sceneUBO.cloudAmbientTop),
      .skyBottom = glm::vec3(sceneUBO.cloudAmbientBottom),
      .towardsSun = -sun_travel,
      .sun = glm::vec3(sun_light) * sun_light.w,
      .farAir = computed_sky ? computedSky.farAir(sceneSettings.atmosphere_distance) : FarAir{} });
}

// Only a frame whose paths can find light there reads the sky: none without ambient light or baked maps.
void Kataglyphis::VulkanRenderer::followSkyCells(bool samplesSky)
{
    if (!samplesSky || sceneUBO.dirLight.direction.w <= 0.0F || sceneUBO.iblParams.x <= 0.5F) {
        skyCells.rest();
        return;
    }
    if (skyMode == kSkyModeComputed) {
        skyCells.follow(
          { .computed = true, .revision = computedSky.revision() }, [this] { return computedSky.skyCells(); });
        return;
    }
    const glm::vec3 ground(sceneUBO.skyGround);
    skyCells.follow({ .ground = ground }, [this, &ground] { return skyBox.skyCells(ground); });
}

void Kataglyphis::VulkanRenderer::updateSceneExtent()
{
    const vk::Extent2D output_extent = outputExtent();
    const ScaledExtent scaled = renderScaleExtent(frameSettings.renderer, output_extent.width, output_extent.height);
    sceneTargetExtent = vk::Extent2D{ scaled.width, scaled.height };
}

bool Kataglyphis::VulkanRenderer::applyRenderScale()
{
    const vk::Extent2D output_extent = outputExtent();
    const ScaledExtent scaled = renderScaleExtent(frameSettings.renderer, output_extent.width, output_extent.height);
    if (vk::Extent2D{ scaled.width, scaled.height } == sceneTargetExtent) { return true; }
    // The old targets outlive the frames in flight, so for those frames both sets hold memory.
    return resizeStagesToOutput();
}

bool Kataglyphis::VulkanRenderer::resizeStagesToOutput()
{
    updateSceneExtent();
    const bool resized = recordAheadOfNextFrame([this](vk::CommandBuffer commands) {
        renderStages.resize(RenderStageResize{ .sceneExtent = sceneExtent(),
          .outputExtent = outputExtent(),
          .outputFormat = outputFormat(),
          .imageCount = vulkanSwapChain.getNumberSwapChainImages(),
          .commands = commands,
          .retire = targetRetireSink() });
    });
    markTargetDescriptorsStale();
    return resized;
}

bool Kataglyphis::VulkanRenderer::makeColorTable(const LoadedColorTable &table)
{
    // Post fetches it unfiltered, so it needs no sampler.
    auto made = Kataglyphis::VulkanRendererInternals::createVolumeTexture(device,
      graphics_command_pool.get(),
      "color table",
      { table.size, table.size, table.size },
      vk::Format::eR32G32B32A32Sfloat,
      std::as_bytes(std::span(table.texels)));
    if (made == nullptr) { return false; }
    if (colorTable != nullptr) { colorTable->cleanUp(); }
    colorTable = std::move(made);
    // One colour is the stand-in for no table.
    colorTableSize = table.size > 1 ? table.size : 0;
    output.gradesColors = colorTableSize != 0;
    return true;
}

bool Kataglyphis::VulkanRenderer::setColorTable(const LoadedColorTable &table)
{
    if (!table.ok || !waitForDeviceIdleOrEndRun("Failed to wait for the device before a new colour table!")) {
        return false;
    }
    if (!makeColorTable(table)) { return false; }
    updatePostDescriptorSets();
    return true;
}

void Kataglyphis::VulkanRenderer::createSceneColor()
{
    if (sceneColor.getImage()) { retireInto(targetRetireSink(), std::move(sceneColor)); }
    Kataglyphis::VulkanRendererInternals::createColorAttachment(sceneColor,
      device,
      sceneExtent(),
      Kataglyphis::VulkanRendererInternals::Rasterizer::OFFSCREEN_FORMAT,
      vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eStorage
        | vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eTransferSrc,
      "scene hdr");
}

vk::Extent2D Kataglyphis::VulkanRenderer::wantedPictureExtent() const
{ return temporalResolvesFrame() ? outputExtent() : sceneExtent(); }

void Kataglyphis::VulkanRenderer::createPictureTarget(vk::CommandBuffer commands)
{
    if (upscaled.getImage()) { retireInto(targetRetireSink(), std::move(upscaled)); }
    pictureTargetExtent = wantedPictureExtent();
    if (pictureTargetExtent == sceneExtent()) { return; }
    Kataglyphis::VulkanRendererInternals::createColorAttachment(upscaled,
      device,
      pictureTargetExtent,
      Kataglyphis::VulkanRendererInternals::Rasterizer::OFFSCREEN_FORMAT,
      vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst
        | vk::ImageUsageFlagBits::eTransferSrc,
      "upscaled hdr");
    // The resolve takes it from the layout post leaves it in.
    const std::array<vk::Image, 1> images = { upscaled.getImage() };
    Kataglyphis::VulkanRendererInternals::recordClearToShaderRead(
      commands, images, vk::ClearColorValue{ std::array<float, 4>{ 0.0F, 0.0F, 0.0F, 0.0F } });
}

bool Kataglyphis::VulkanRenderer::ensurePictureTarget()
{
    if (pictureTargetExtent == wantedPictureExtent()) { return true; }
    const bool resized = recordAheadOfNextFrame([this](vk::CommandBuffer commands) {
        createPictureTarget(commands);
        bloomStage.recreateFrameResources(targetRetireSink(), commands, pictureExtent());
    });
    markTargetDescriptorsStale();
    return resized;
}

bool Kataglyphis::VulkanRenderer::rasterPathTargetsMatch() const
{
    const bool forward = frameSettings.renderer.rasterizationMode
                         == Kataglyphis::VulkanRendererInternals::FrontendShared::RasterizationMode::Forward;
    return rasterizer.hasFrameTargets() == forward && deferredRasterizer.hasFrameTargets() == !forward
           && (!forward
               || (rasterizer.getSamples() == forwardSamples()
                   && rasterizer.getColorSampleUses() == colorSampleUses()));
}

vk::SampleCountFlagBits Kataglyphis::VulkanRenderer::forwardSamples() const
{
    // A traced frame skips the raster pass, so its targets hold no more than the resize and the next raster frame need.
    if (frameSettings.renderer.rasterizationMode
          != Kataglyphis::VulkanRendererInternals::FrontendShared::RasterizationMode::Forward
        || drawnRenderMode() != 0) {
        return vk::SampleCountFlagBits::e1;
    }
    return forwardSampleCount(
      Kataglyphis::VulkanRendererInternals::FrontendShared::msaaSamples(frameSettings.renderer.msaaMode),
      device->getLimits());
}

Kataglyphis::VulkanRendererInternals::ColorSampleUses Kataglyphis::VulkanRenderer::colorSampleUses() const
{
    if (forwardSamples() == vk::SampleCountFlagBits::e1) { return {}; }
    // Read at every scale, so that one which auto scale moves over 1 makes no new targets.
    return { .read =
               temporalResolves(frameSettings.renderer, drawnRenderMode()) && samplesCanBeRead(device->getLimits()),
        .inHalves = occlusionCullingRuns() || glassIsDrawnLast() };
}

bool Kataglyphis::VulkanRenderer::temporalReadsSamples() const
{
    return temporalResolvesFrame() && sceneExtent() != outputExtent()
           && static_cast<bool>(rasterizer.getColorSamplesImageView());
}

bool Kataglyphis::VulkanRenderer::allocateRasterPathTargets()
{
    if (rasterPathTargetsMatch()) { return false; }
    // The other path's go first, so the two never hold memory at once.
    if (frameSettings.renderer.rasterizationMode
        == Kataglyphis::VulkanRendererInternals::FrontendShared::RasterizationMode::Forward) {
        deferredRasterizer.releaseFrameTargets();
        rasterizer.createFrameTargets(sceneExtent(), ssaoDrawsFrame(), forwardSamples(), colorSampleUses());
    } else {
        rasterizer.releaseFrameTargets();
        deferredRasterizer.createFrameTargets(sceneExtent());
    }
    return true;
}

bool Kataglyphis::VulkanRenderer::ensureRasterPathTargets()
{
    const bool refused =
      frameSettings.renderer.msaaMode != Kataglyphis::VulkanRendererInternals::FrontendShared::MsaaMode::Off
      && forwardSampleCount(4, device->getLimits()) == vk::SampleCountFlagBits::e1;
    if (refused && !msaaRefused) {
        spdlog::warn("This device cannot multisample the forward pass; it takes 1 sample.");
    }
    msaaRefused = refused;
    if (rasterPathTargetsMatch()) { return true; }
    // A frame in flight may still read the targets this frees; a mode switch is rare enough for a stall.
    if (!waitForDeviceIdleOrEndRun("Failed to wait for the device before switching the raster path's targets!")) {
        return false;
    }
    std::ignore = allocateRasterPathTargets();
    updateGBufferDescriptorSets();
    return true;
}

bool Kataglyphis::VulkanRenderer::ensureFeatureTargets()
{
    bool ready = ensureTracedTargets();
    ensureDenoiseTargets();
    ensureTracedOcclusionTargets();
    ready = ensureTemporalTargets() && ready;
    ensureFogVolume();
    ensureWireframe();
    updateSkyVisibility();
    ready = ensureCloudTargets() && ready;
    ensureSsaoTargets();
    ensureReflectionTargets();
    ensureSceneBehind();
    ensureOcclusionCulling();
    return ensurePictureTarget() && ready;
}

bool Kataglyphis::VulkanRenderer::occlusionCullingRuns() const
{
    return frameSettings.renderer.occlusion_culling_enabled && occlusionCuller.supported() && drawnRenderMode() == 0
           && scene != nullptr;
}

void Kataglyphis::VulkanRenderer::ensureOcclusionCulling()
{
    output.offersOcclusionCulling = occlusionCuller.supported();
    std::shared_ptr<void> replaced;
    if (occlusionCullingRuns()) {
        using Kataglyphis::VulkanRendererInternals::FrontendShared::RasterizationMode;
        if (frameSettings.renderer.rasterizationMode == RasterizationMode::Forward) {
            rasterizer.createIndirectPipelines();
        } else {
            deferredRasterizer.createIndirectPipelines();
        }
        replaced = occlusionCuller.prepare(*scene, sceneExtent(), sceneChanges);
    } else {
        replaced = occlusionCuller.release();
        occlusionCounts.reset();
    }
    if (replaced) { retireInto(targetRetireSink(), std::move(replaced)); }
}

bool Kataglyphis::VulkanRenderer::tracedDepthNeeded() const { return tracesRays() && drawnRenderMode() != 0; }

bool Kataglyphis::VulkanRenderer::pathTracingHistoryNeeded() const { return tracesRays() && drawnRenderMode() == 2; }

bool Kataglyphis::VulkanRenderer::ensureTracedTargets()
{
    const bool has_depth = static_cast<bool>(tracedDepth.getImage());
    const bool has_history = static_cast<bool>(pathTracingAccumulation.getImage());
    const bool depth_needed = tracedDepthNeeded();
    const bool history_needed = pathTracingHistoryNeeded();
    if (depth_needed == has_depth && history_needed == has_history) { return true; }
    // A ray-traced frame binds the history's binding too, so each image's set is rewritten before it records.
    markTargetDescriptorsStale();
    if (has_depth && !depth_needed) { retireInto(targetRetireSink(), std::move(tracedDepth)); }
    if (has_history && !history_needed) { retireInto(targetRetireSink(), std::move(pathTracingAccumulation)); }
    const bool makes_depth = depth_needed && !has_depth;
    const bool makes_history = history_needed && !has_history;
    if (!makes_depth && !makes_history) { return true; }
    return recordAheadOfNextFrame([&](vk::CommandBuffer commands) {
        if (makes_depth) { createTracedDepthResources(commands); }
        // A new history starts the mean over.
        if (makes_history) { createPathTracingAccumulationResources(commands); }
    });
}

void Kataglyphis::VulkanRenderer::ensureDenoiseTargets()
{
    if (!tracesRays()) { return; }
    const bool asked = frameSettings.renderer.pathTracingDenoise && drawnRenderMode() == 2;
    const bool wanted = asked && denoiseStage.fits(sceneExtent());
    if (asked && !wanted && !denoiserTooLarge) {
        spdlog::warn("The denoiser's pictures do not fit this device at {}x{}; the raw mean shows.",
          sceneExtent().width,
          sceneExtent().height);
    }
    denoiserTooLarge = asked && !wanted;
    if (wanted == denoiseStage.hasTargets()) { return; }
    // The path tracer's set binds them either way; each image's is rewritten before it records.
    markTargetDescriptorsStale();
    if (wanted) {
        denoiseStage.createTargets(sceneExtent());
        // The new pictures hold nothing of a mean that outlived the last ones, as one does under the ray tracer.
        pathTracingAccumulatedSamples = 0;
        return;
    }
    retireInto(targetRetireSink(), denoiseStage.takePictures());
}

auto Kataglyphis::VulkanRenderer::tracedShares() const -> TracedShares
{
    const auto &vars = frameSettings.renderer;
    // The rays start from the G-buffer's depth, and a traced mode finds its shadows itself.
    const bool deferred =
      drawnRenderMode() == 0
      && vars.rasterizationMode == Kataglyphis::VulkanRendererInternals::FrontendShared::RasterizationMode::Deferred;
    // The kernel asks the hardware's structures, which a scene with a compute BVH lacks.
    const bool traceable = device->rayTraversal() == RayTraversal::Hardware && asManager.hasTLAS();
    if (!deferred || !traceable || !tracedOcclusionStage.fits(sceneExtent())) { return {}; }
    return { .sun = vars.traced_shadows && frameSettings.scene.shadows_enabled,
        .sky = vars.traced_ao && frameSsaoStrength(vars) > 0.0F };
}

bool Kataglyphis::VulkanRenderer::tracesScene(bool tracingOwnsFrame) const
{ return (tracingOwnsFrame && device->rayTraversal() == RayTraversal::Hardware) || frameShares.any(); }

void Kataglyphis::VulkanRenderer::ensureTracedOcclusionTargets()
{
    output.offersTracedOcclusion = device->rayTraversal() == RayTraversal::Hardware;
    const bool wanted = tracedShares().any();
    if (wanted == tracedOcclusionStage.hasTargets()) { return; }
    if (wanted) {
        tracedOcclusionStage.createTargets(sceneExtent());
        return;
    }
    // Each deferred frame binds the shares anew, so no set names these after the frames in flight.
    retireInto(targetRetireSink(), tracedOcclusionStage.takePictures());
}

bool Kataglyphis::VulkanRenderer::ensureTemporalTargets()
{
    const bool wanted = temporalResolves(frameSettings.renderer, drawnRenderMode());
    if (wanted == temporalStage.hasTargets()) { return true; }
    if (wanted) {
        return recordAheadOfNextFrame(
          [this](vk::CommandBuffer commands) { temporalStage.createTargets(commands, outputExtent()); });
    }
    // The frames in flight may still read the pictures.
    retireInto(targetRetireSink(), temporalStage.takeMean());
    retireInto(targetRetireSink(), temporalStage.takeMotion());
    return true;
}

void Kataglyphis::VulkanRenderer::ensureFogVolume()
{
    if (sceneUBO.fog.air.w <= 0.0F || fogStage.hasVolume()) { return; }
    fogStage.createVolume(graphics_command_pool.get());
    // Each image's sets take it before the next frame that binds them; those in flight go on with the placeholder.
    markSceneDescriptorsStale();
}

void Kataglyphis::VulkanRenderer::ensureWireframe()
{
    using Kataglyphis::VulkanRendererInternals::DebugView;
    if (frameSettings.renderer.debug_view != DebugView::Wireframe || wireframePass.hasEdges()) { return; }
    wireframePass.createEdges(graphics_command_pool.get(), *scene);
}

bool Kataglyphis::VulkanRenderer::bindSkyVisibility(const BakedSkyVisibility &baked)
{
    auto made = Kataglyphis::VulkanRendererInternals::createVolumeTexture(device,
      graphics_command_pool.get(),
      "sky visibility",
      { baked.width, baked.height, baked.depth },
      vk::Format::eR8G8B8A8Snorm,
      std::as_bytes(std::span(baked.texels)));
    if (made == nullptr) { return false; }
    // Clamped, as a wall at the grid's edge must not see what the opposite one does.
    made->createTextureSampler(device, vk::Filter::eLinear, vk::SamplerAddressMode::eClampToEdge);
    if (skyVisibility != nullptr) {
        retireBehindFramesInFlight(
          [retired = std::shared_ptr<Texture>(std::move(skyVisibility))] { retired->cleanUp(); });
    }
    skyVisibility = std::move(made);
    return true;
}

void Kataglyphis::VulkanRenderer::updateSkyVisibility()
{
    sceneUBO.skyVisibility = {};
    if (!frameSettings.scene.sky_visibility_enabled || scene == nullptr) { return; }
    std::shared_ptr<SkyVisibilityBake> const bake = scene->startSkyVisibilityBake();
    if (bake != skyVisibilityBake) {
        // Another scene: the grid of the last one is read no more.
        skyVisibilityBake = bake;
        skyVisibilityBound = false;
    }
    if (bake == nullptr) { return; }
    if (const std::optional<BakedSkyVisibility> baked = bake->poll(); baked.has_value() && !baked->texels.empty()) {
        skyVisibilityBound = bindSkyVisibility(*baked);
        if (skyVisibilityBound) {
            spdlog::info("Sky visibility: {} x {} x {} texels", baked->width, baked->height, baked->depth);
        }
        // Each image's set takes it before the next frame that binds it; those in flight go on with the last one.
        markSceneDescriptorsStale();
    }
    if (skyVisibilityBound) { sceneUBO.skyVisibility = bake->gridRows(scene->getModelMatrix(0)); }
}

bool Kataglyphis::VulkanRenderer::ensureCloudTargets()
{
    const bool wanted = frameSettings.scene.clouds_enabled;
    const bool half_wanted = wanted && frameSettings.scene.cloud_half_resolution;
    const bool has_output = clouds.getCloudOutputTexture() != nullptr;
    const bool has_half = clouds.getCloudHalfTexture() != nullptr;
    // Post and the bloom read the clouds, or the HDR target in their place, through per-image sets.
    if (wanted != has_output) { markTargetDescriptorsStale(); }
    if (has_output && !wanted) { retireInto(targetRetireSink(), clouds.takeOutput()); }
    // Only the clouds' own sets name it, which every frame writes for itself.
    if (has_half && !half_wanted) { retireInto(targetRetireSink(), clouds.takeHalfTarget()); }
    const bool makes_output = wanted && !has_output;
    const bool makes_half = half_wanted && !has_half;
    if (!makes_output && !makes_half) { return true; }
    return recordAheadOfNextFrame([&](vk::CommandBuffer commands) {
        if (makes_output) { clouds.createOutput(commands); }
        if (makes_half) { clouds.createHalfTarget(commands); }
    });
}

bool Kataglyphis::VulkanRenderer::ssaoDrawsFrame() const
{
    // SSAO runs inside the raster pass, which a traced frame skips.
    return ssaoRuns() && drawnRenderMode() == 0;
}

bool Kataglyphis::VulkanRenderer::ssaoRuns() const
{
    // Rays find the sky's share without the depth's horizons, but not for the layered meshes that forward's shader draws.
    const bool darkens = frameSsaoStrength(frameSettings.renderer) > 0.0F
                         && (!tracedShares().sky || VulkanRendererInternals::sceneHasLayeredMesh(scene));
    return darkens || contactReach() > 0.0F;
}

float Kataglyphis::VulkanRenderer::contactReach() const
{
    const GUISceneSharedVars &scene_vars = frameSettings.scene;
    if (!scene_vars.shadows_enabled || !std::isfinite(scene_vars.contact_shadow_length)) { return 0.0F; }
    // Rays to the sun meet what touches the surface too.
    if (tracedShares().sun) { return 0.0F; }
    return std::clamp(scene_vars.contact_shadow_length, kMinUnitSetting, kMaxUnitSetting);
}

bool Kataglyphis::VulkanRenderer::forwardDepthIsPrepass() const
{
    // The prepass holds the forward pass's opaque and MASK depth at one sample; above that the pass draws its own.
    return frameSettings.renderer.rasterizationMode
             == Kataglyphis::VulkanRendererInternals::FrontendShared::RasterizationMode::Forward
           && ssaoDrawsFrame() && forwardSamples() == vk::SampleCountFlagBits::e1;
}

bool Kataglyphis::VulkanRenderer::bentNormalsDrawFrame() const
{
    // Rays find how much of the sky is hidden and not where, so no lit pass bends its normal beside them.
    return frameSettings.renderer.bent_normals && bindsHiddenWay(device->materialTextureIndexing())
           && frameSsaoStrength(frameSettings.renderer) > 0.0F && !tracedShares().sky && ssaoDrawsFrame();
}

float Kataglyphis::VulkanRenderer::reflectionsRoughness() const
{
    const bool deferred = frameSettings.renderer.rasterizationMode
                          == Kataglyphis::VulkanRendererInternals::FrontendShared::RasterizationMode::Deferred;
    if (!deferred || drawnRenderMode() != 0 || !reflectionStage.supported()) { return 0.0F; }
    return frameReflectionRoughness(frameSettings.renderer);
}

void Kataglyphis::VulkanRenderer::ensureReflectionTargets()
{
    output.offersReflections = reflectionStage.supported();
    output.offersBentNormals = bindsHiddenWay(device->materialTextureIndexing());
    const bool wanted = reflectionsRoughness() > 0.0F;
    if (wanted == reflectionStage.hasTargets()) { return; }
    if (wanted) {
        reflectionStage.createTargets(sceneExtent());
        return;
    }
    retireInto(targetRetireSink(), reflectionStage.takePictures());
}

void Kataglyphis::VulkanRenderer::ensureSsaoTargets()
{
    const bool wanted = ssaoDrawsFrame();
    const bool bent = bentNormalsDrawFrame();
    if (wanted != ssaoStage.hasTargets() || bent != ssaoStage.hasWay()) {
        if (ssaoStage.hasTargets()) { retireInto(targetRetireSink(), ssaoStage.takeTargets()); }
        if (wanted) { ssaoStage.createTargets(sceneExtent(), bent); }
        // Each image's lit passes take the occlusion, or white in its place, before the next frame that binds them.
        markTargetDescriptorsStale();
    }
    const bool prepass_wanted = wanted && rasterizer.hasFrameTargets();
    if (prepass_wanted == rasterizer.hasPrepassDepth()) { return; }
    if (prepass_wanted) {
        rasterizer.createPrepassDepth();
    } else {
        retireInto(targetRetireSink(), rasterizer.takePrepassDepth());
    }
}

bool Kataglyphis::VulkanRenderer::glassIsDrawnLast() const
{
    // A debug view shows the pane itself, among the opaque surfaces.
    return drawnRenderMode() == 0 && !showsDebugView() && VulkanRendererInternals::sceneHasGlass(scene);
}

void Kataglyphis::VulkanRenderer::ensureSceneBehind()
{
    const bool wanted = glassIsDrawnLast();
    if (wanted == sceneBehindStage.hasTargets()) { return; }
    if (wanted) {
        sceneBehindStage.createTargets(sceneExtent());
    } else {
        retireInto(targetRetireSink(), sceneBehindStage.takeTargets());
    }
    markTargetDescriptorsStale();
}

auto Kataglyphis::VulkanRenderer::supportsHardwareRaytracing() const -> bool
{ return device && device->supportsHardwareAcceleratedRRT(); }

auto Kataglyphis::VulkanRenderer::tracesRays() const -> bool
{ return device && device->rayTraversal() != RayTraversal::None; }

auto Kataglyphis::VulkanRenderer::sceneTraceable() const -> bool
{
    switch (device->rayTraversal()) {
    case RayTraversal::Hardware:
        return asManager.hasTLAS();
    case RayTraversal::ComputeBvh:
        return Kataglyphis::VulkanRendererInternals::ComputeBvh::holds(*scene);
    case RayTraversal::None:
    default:
        return false;
    }
}

void Kataglyphis::VulkanRenderer::finishModelLoad()
{
    // A replace drains nothing: the models it took out wait for the frames in flight, as the refresh's buffers do.
    for (std::shared_ptr<Kataglyphis::Model> &replaced : scene->takeReplacedModels()) {
        retireBehindFramesInFlight([model = std::move(replaced)]() mutable { model.reset(); });
    }
    refreshAfterSceneChange(true);
}

void Kataglyphis::VulkanRenderer::refreshAfterSceneChange(bool rebuildBottomLevel)
{
    // The rebuild below writes the current transforms, and its buffers need not match what was queued.
    pendingLightRows.clear();
    tlasUpdatePending = false;
    // Frames before new geometry drew another scene: about 240 sky-only frames once outweighed six of Dinosaurs.
    if (rebuildBottomLevel) { gpuTiming.restart(output.gpuTimings); }
    // A new scene adapts from the manual EV, as OxidANT's upload_scene resets it, not from the last scene's.
    if (rebuildBottomLevel) { exposureStage.requestReset(manualExposureEv(frameSettings.renderer)); }
    // Nor does the new scene fade in over the last one's mean.
    if (rebuildBottomLevel) { temporalStage.restart(); }
    if (rebuildBottomLevel) { occlusionCuller.sceneChanged(); }
    if (rebuildBottomLevel) { heldCullingView.forgetScene(); }
    // Its edges are other ones; ensureWireframe makes them while the view shows them.
    if (rebuildBottomLevel && wireframePass.hasEdges()) { retireInto(targetRetireSink(), wireframePass.takeEdges()); }
    // Skipping any step leaves the model invisible or traced through stale descriptors.
    rebuildObjectDescriptions();

    if (device->supportsHardwareAcceleratedRRT()) {
        if (rebuildBottomLevel) {
            asManager.createASForScene(device, graphics_command_pool.get(), scene);
        } else {
            asManager.createTLAS(device, graphics_command_pool.get(), scene);
        }
    }
    // The traced world changed, so history from the half-loaded scene must not stay in the mean.
    if (sceneTraceable()) { pathTracingAccumulatedSamples = 0; }
    if (Kataglyphis::VulkanRendererInternals::ASManager::Retired structures = asManager.takeRetired();
      !structures.empty()) {
        retireBehindFramesInFlight(
          [logical = device->getLogicalDevice(),
            retired = std::make_shared<Kataglyphis::VulkanRendererInternals::ASManager::Retired>(
              std::move(structures))] { retired->release(logical); });
    }

    // A frame in flight may still use any image's sets; each is rewritten once its image's last frame is done.
    markSceneDescriptorsStale();
}

void Kataglyphis::VulkanRenderer::updateStateDueToUserInput(const RenderSettings &settings, RendererFeedback &feedback)
{
    frameSettings = drawnSettings(settings);
    scene->setLevelChains(frameSettings.renderer.lod_enabled);
    output.publishedModelIndex.reset();
    output.publishedSun.reset();
    output.publishedShadowDistance.reset();
    output.publishedFov.reset();
    output.publishedFlySpeed.reset();
    output.publishedView.reset();
    const GUISceneSharedVars &sceneSettings = settings.scene;

    // Before the poll: a model's upload takes rings, and the fills done by now give theirs back.
    uploadQueue->collect();
    // Polled first, so the rest of the frame sees a model on the frame it arrives.
    bool published_load = false;
    const bool load_was_pending = scene->isModelLoadPending();
    if (scene->pollRestore(device, graphics_command_pool.get())) {
        // The scene as it was, on this device: no load landed, so nothing is published and the camera stays.
        finishModelLoad();
    } else if (!holdUploadForItsNotice(settings.renderer)
               && scene->pollModelLoad(device, graphics_command_pool.get())) {
        finishModelLoad();
        // A pick this frame starts its own parse below; this model draws until that one lands.
        publishLoadedModel();
        published_load = true;
    } else if (load_was_pending && !scene->isModelLoadPending() && scene->getLoadedModelPath().empty()) {
        // A failed load leaves no model, so no credit may outlive the scene it named; a failed replace keeps both.
        output.loadedModelCredit.clear();
        output.editable.reset();
        // A scene that did not come back after a lost device takes its views along.
        if (!output.loadedModelPath.empty()) { openViews(); }
        output.loadedModelPath.clear();
        output.animationClips.clear();
    }
    if (const std::optional<ModelLoadFailure> failure = scene->takeModelLoadFailure(); failure.has_value()) {
        reportModelLoadFailure(*failure);
        // The view belongs to the scene that did not come.
        pendingView.reset();
    }
    handleDroppedFiles();

    handleShaderHotReloadRequest(settings.renderer);
    // The editor's Restart accumulation: the next path-traced frame starts the mean over.
    if (settings.renderer.pathTracingRestartRequested) { pathTracingAccumulatedSamples = 0; }
    handleScreenshotRequest(settings.renderer);
    if (settings.renderer.hdr_save_requested) { hdrSave.request(); }
    if (!ensureRasterPathTargets() || !ensureFeatureTargets() || !applyRenderScale()) {
        feedback = output;
        return;
    }
    handleSurfaceChange(settings.renderer);

    handleShadowResolutionChange(sceneSettings);
    // The load just published resets the inspector, so its pending transform belongs to the replaced model.
    if (!published_load) { handleModelTransformChange(sceneSettings); }
    // Its clock too: the new model starts at its first clip's start, where applyRendererFeedback puts the editor's.
    poseScene(published_load ? AnimationClock{} : sceneSettings.animation);
    // The editor's values belong to the replaced model too.
    takeEdits(published_load ? SceneEdits{} : settings.edits);
    handleModelReloadRequest(sceneSettings);
    publishLoadProgress();
    handleFrameSceneRequest(sceneSettings);
    if (pendingView.has_value() && !scene->isModelLoadPending()) { showView(*std::exchange(pendingView, {})); }
    handleViewRequest(settings);
    advanceFlight(settings);

    // Last: the loads above decide whether a TLAS exists, and with it what this frame draws.
    output.tracingReady = sceneTraceable();
    output.skyIsAnalytic = skyBox.usesAnalyticSky();
    if (const auto now = std::chrono::steady_clock::now();
      !lastMemoryRead.has_value() || now - *lastMemoryRead >= std::chrono::seconds(1)) {
        lastMemoryRead = now;
        output.memory = readMemoryUse();
    }
    std::ignore = ensureFeatureTargets();
    feedback = output;
}

void Kataglyphis::VulkanRenderer::publishLoadedModel()
{
    // sceneConfig::getModelMatrix() is the identity, and both loads place the model with it.
    output.publishedModelIndex =
      sceneConfig::modelIndexOf(sceneConfig::getAvailableModelPaths(), scene->getLoadedModelPath());
    output.loadedModelPath = scene->getLoadedModelPath();
    const std::span<const AnimationClip> clips = scene->getLoadedModelClips();
    output.animationClips.assign(clips.begin(), clips.end());
    // The Sun is a glTF's first directional light, which no longer reaches the punctual-light rows.
    output.publishedSun.reset();
    // A glTF light points the way it shines; the editor stores the way towards it.
    if (const auto sun = scene->getLoadedModelSun(); sun.has_value()) {
        output.publishedSun = Kataglyphis::VulkanRendererInternals::FrontendShared::PublishedSun{
            { -sun->direction.x, -sun->direction.y, -sun->direction.z }, { sun->color.r, sun->color.g, sun->color.b }
        };
    }
    const SceneMetadata metadata = scene->getLoadedModelMetadata();
    output.loadedModelCredit = metadata.credit;
    output.editable = scene->getLoadedModelEditable();
    const CameraPose &fixed = camera->fixed_pose();
    const SceneFraming framing = frameScene(metadata, fixed);
    // As Rust, every load starts at its start view, so no flown camera or its orbit carries over (owner, 2026-12-05).
    const CameraPose start = startView(framing, fixed);
    camera->apply_pose(start);
    output.publishedShadowDistance = start.shadowDistance;
    output.publishedFov = start.fov;
    output.publishedFlySpeed = start.movementSpeed;
    camera->set_orbit(orbitReach(start, metadata.bounds));
    camera->set_auto_orbit(autoOrbit(framing));
    openViews();
}

void Kataglyphis::VulkanRenderer::handleShaderHotReloadRequest(
  const Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars &rendererSettings)
{
    if (rendererSettings.shader_hot_reload_triggered) { shaderHotReload(); }
}

std::vector<vk::PresentModeKHR> Kataglyphis::VulkanRenderer::offeredPresentModes() const
{ return device->getSwapchainDetails().presentation_mode; }

void Kataglyphis::VulkanRenderer::handleSurfaceChange(
  const Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars &rendererSettings)
{
    // frameSettings already holds the new choices, which recreateSwapChain() reads.
    if (rendererSettings.vsync != vulkanSwapChain.vsyncRequested()
        || rendererSettings.hdr != vulkanSwapChain.hdrRequested() || vulkanSwapChain.displayChanged()) {
        recreateSwapChain();
    }
}

void Kataglyphis::VulkanRenderer::reinitShadowMapForCurrentSettings()
{
    const GUISceneSharedVars &sceneSettings = frameSettings.scene;

    dirShadowMap.cleanUp();

    const uint32_t shadow_res = shadowResolutionForIndex(sceneSettings.shadow_map_res_index);

    // Clamp to the SceneUBO's CASCADE_COUNT and to maxMultiviewViewCount, which bounds the shadow pass's viewMask.
    const auto device_view_limit = device->getMaxMultiviewViewCount();
    const auto cascade_count = clampCascadeCount(static_cast<uint32_t>(sceneSettings.num_shadow_cascades),
      static_cast<uint32_t>(CASCADE_COUNT),
      device_view_limit);
    if (cascade_count == device_view_limit && device_view_limit < static_cast<uint32_t>(CASCADE_COUNT)) {
        spdlog::warn("Device maxMultiviewViewCount ({}) is the binding constraint on cascade count; clamping to {}.",
          device_view_limit,
          cascade_count);
    }
    dirShadowMap.init(device,
      shadow_res,
      shadow_res,
      cascade_count,
      sharedRenderDescriptors.getLayout(),
      vulkanSwapChain.getNumberSwapChainImages(),
      graphics_command_pool.get(),
      drawTextureLayout.getLayout());
    dirShadowMap.createGraphicsPipeline();

    // The pipeline was seeded from stale cascadeData; re-seed every image once updateUniforms() has run.
    lightMatricesNeedFullReseed = true;
}

void Kataglyphis::VulkanRenderer::reinitPunctualShadows()
{
    punctualShadows.cleanUp();
    punctualShadows.init(device,
      sharedRenderDescriptors.getLayout(),
      vulkanSwapChain.getNumberSwapChainImages(),
      drawTextureLayout.getLayout());
    punctualShadows.createGraphicsPipeline();
    punctualShadows.setSlots(punctualShadowSlots);
}

void Kataglyphis::VulkanRenderer::applyPunctualShadowSlots(std::vector<glm::vec4> &packedLights)
{
    const AABB bounds = sceneWorldBounds(*scene);
    punctualShadowSlots = assignPunctualShadowSlots(packedLights, bounds.min, bounds.max);
    punctualShadows.setSlots(punctualShadowSlots);
    // A reallocated cube array waits for the frames still sampling it, as the refresh's buffers do.
    if (Kataglyphis::PunctualShadowMaps::Retired cubes = punctualShadows.takeRetired(); !cubes.empty()) {
        retireBehindFramesInFlight([logical = device->getLogicalDevice(),
                                     retired = std::make_shared<Kataglyphis::PunctualShadowMaps::Retired>(
                                       std::move(cubes))] { retired->release(logical); });
    }
}

void Kataglyphis::VulkanRenderer::handleShadowResolutionChange(const GUISceneSharedVars &sceneSettings)
{
    if (sceneSettings.shadow_resolution_changed) {
        if (!waitForDeviceIdleOrEndRun("Failed to wait for the device before a shadow-resolution change!")) { return; }

        reinitShadowMapForCurrentSettings();
        ++sceneChanges;

        // We must recreate descriptor sets that depend on the shadow map
        updateTexturesInSharedRenderDescriptorSet();
    }
}

void Kataglyphis::VulkanRenderer::handleModelTransformChange(const GUISceneSharedVars &sceneSettings)
{
    if (sceneSettings.model_transform_changed) {
        const glm::mat4 modelMatrix = makeGuiModelTransform(std::span<const float, 3>(sceneSettings.model_position),
          std::span<const float, 3>(sceneSettings.model_rotation));

        // Model 0 is the loaded one, also when no library row lists it; additional models keep their own matrix.
        if (scene->getModelCount() > 0) {
            scene->update_model_matrix(modelMatrix, 0);
            // The traced world moved: no descriptor changes to reset the mean, so it restarts here.
            pathTracingAccumulatedSamples = 0;
            ++sceneChanges;
            if (queueTransformUpdate()) { return; }
            // No drain: the refresh retires the light buffer, cubes and TLAS the frames in flight still read.
            refreshAfterSceneChange(false);
        }
    }
}

void Kataglyphis::VulkanRenderer::poseScene(const AnimationClock &clock)
{
    const ScenePoseChange change = scene->pose(clock);
    if (!change.meshes && !change.lights) { return; }
    posePending |= change.meshes;
    // The traced world moved: no descriptor changes to reset the mean, so it restarts here.
    pathTracingAccumulatedSamples = 0;
    ++sceneChanges;
    // A mesh's winding is part of its object description, which only the refresh uploads; a clip rarely mirrors one.
    if (change.windings || !queueLightUpdate()) { refreshAfterSceneChange(false); }
}

void Kataglyphis::VulkanRenderer::takeEdits(const SceneEdits &edits)
{
    const EditChange change = scene->edit(edits);
    if (!change.materials && !change.lights) { return; }
    // As a moved scene: no descriptor changes to reset the mean, and no key to redraw the shadows by.
    pathTracingAccumulatedSamples = 0;
    ++sceneChanges;
    if (change.lights && !queueLightUpdate()) { refreshAfterSceneChange(false); }
}

bool Kataglyphis::VulkanRenderer::queueTransformUpdate()
{
    // No TLAS to update also takes the refresh, whose createTLAS builds one again.
    const bool traced = device->supportsHardwareAcceleratedRRT();
    if (traced && !asManager.canUpdateTLAS(scene)) { return false; }
    if (!queueLightUpdate()) { return false; }
    tlasUpdatePending = traced;
    return true;
}

bool Kataglyphis::VulkanRenderer::queueLightUpdate()
{
    std::vector<glm::vec4> rows = scene->packPunctualLights();
    if (rows.size() != punctualLightRowCount || rows.size() * sizeof(glm::vec4) > Kataglyphis::kMaxInlineUpdateBytes
        || !punctualLightBuffer.getBuffer()) {
        return false;
    }
    const AABB bounds = sceneWorldBounds(*scene);
    std::vector<Kataglyphis::PunctualShadowSlot> slots = assignPunctualShadowSlots(rows, bounds.min, bounds.max);
    if (!punctualShadows.keepsCubeArray(slots)) { return false; }

    punctualShadowSlots = std::move(slots);
    punctualShadows.setSlots(punctualShadowSlots);
    // A clip that moves meshes alone leaves the rows as they are, on the device or queued for it.
    if (rows == cpuLightRows) { return true; }
    // The binner reads the moved lights from this frame on, as the frame's command buffer writes them first.
    cpuLightRows = rows;
    pendingLightRows = std::move(rows);
    return true;
}

void Kataglyphis::VulkanRenderer::recordTransformUpdate(vk::CommandBuffer commandBuffer)
{
    if (!pendingLightRows.empty()) {
        const vk::PipelineStageFlags2 readers = kLightRowReaders | device->tracingStages();
        // The frames before this one read the rows this update overwrites.
        Kataglyphis::recordMemoryBarrier(commandBuffer,
          readers,
          vk::AccessFlagBits2::eNone,
          vk::PipelineStageFlagBits2::eTransfer,
          vk::AccessFlagBits2::eTransferWrite);
        commandBuffer.updateBuffer(
          punctualLightBuffer.getBuffer(), 0, pendingLightRows.size() * sizeof(glm::vec4), pendingLightRows.data());
        Kataglyphis::recordMemoryBarrier(commandBuffer,
          vk::PipelineStageFlagBits2::eTransfer,
          vk::AccessFlagBits2::eTransferWrite,
          readers,
          vk::AccessFlagBits2::eShaderStorageRead);
    }
    recordMaterialEdits(commandBuffer);
    if (tlasUpdatePending && !asManager.recordTLASUpdate(commandBuffer, scene)) {
        spdlog::error("The TLAS could not be updated in place; ray and path tracing keep the old transforms.");
    }
}

void Kataglyphis::VulkanRenderer::recordMaterialEdits(vk::CommandBuffer commandBuffer)
{
    const auto &models = scene->get_model_list();
    if (std::ranges::none_of(models, [](const auto &model) { return model->hasMaterialEdits(); })) { return; }
    const vk::PipelineStageFlags2 readers = kMaterialReaders | device->tracingStages();
    // The frames before this one read the materials this update overwrites.
    Kataglyphis::recordMemoryBarrier(commandBuffer,
      readers,
      vk::AccessFlagBits2::eNone,
      vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eTransferWrite);
    for (const std::shared_ptr<Model> &model : models) { model->recordMaterialEdits(commandBuffer); }
    Kataglyphis::recordMemoryBarrier(commandBuffer,
      vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eTransferWrite,
      readers,
      vk::AccessFlagBits2::eShaderStorageRead);
}

vk::Result Kataglyphis::VulkanRenderer::waitForDeviceIdle()
{
    ++deviceIdleWaits;
    const vk::Result idle = Kataglyphis::waitDeviceIdle(device->getLogicalDevice());
    if (idle == vk::Result::eSuccess) {
        frameSerials.markIdle();
        std::ignore = sceneRetireQueue.releaseCompleted(frameSerials.completed());
    }
    return idle;
}

bool Kataglyphis::VulkanRenderer::waitForDeviceIdleOrEndRun(const char *message)
{
    vk::Result idle = waitForDeviceIdle();
    if (device_loss_simulated) { idle = vk::Result::eErrorDeviceLost; }
    if (idle != vk::Result::eSuccess) {
        endRunOnVulkanError(message, idle);
        return false;
    }
    return true;
}

void Kataglyphis::VulkanRenderer::retireBehindFramesInFlight(std::function<void()> release)
{ sceneRetireQueue.retire(frameSerials.submitted(), std::move(release)); }

auto Kataglyphis::VulkanRenderer::targetRetireSink() -> RetireSink
{
    return [this](std::function<void()> release) {
        // After a drain the new targets may take the old ones' memory.
        if (frameSerials.completed() >= frameSerials.submitted()) {
            release();
        } else {
            retireBehindFramesInFlight(std::move(release));
        }
    };
}

bool Kataglyphis::VulkanRenderer::recordAheadOfNextFrame(const std::function<void(vk::CommandBuffer)> &record)
{
    namespace single_use = Kataglyphis::VulkanRendererInternals::CommandBufferManager;
    const vk::Device logical = device->getLogicalDevice();
    const vk::CommandPool pool = graphics_command_pool.get();
    vk::CommandBuffer commands = single_use::beginCommandBuffer(logical, pool);
    if (!commands) {
        endRunOnVulkanError("No command buffer for the new targets' first layouts!", vk::Result::eErrorOutOfHostMemory);
        return false;
    }
    record(commands);
    if (frameSerials.completed() >= frameSerials.submitted()) {
        // clang-format off: BuildIntegrity reads a submit's result off the call's own line.
        const bool finished = single_use::endAndSubmitCommandBuffer(logical, pool, device->getGraphicsQueue(), commands);
        // clang-format on
        if (!finished) {
            endRunOnVulkanError("Failed to give the new targets their first layouts!", vk::Result::eErrorUnknown);
        }
        return finished;
    }
    const vk::CommandBuffer submitted = commands;
    const vk::Result result =
      single_use::endAndSubmitWithoutWaiting(logical, pool, device->getGraphicsQueue(), commands);
    if (result != vk::Result::eSuccess) {
        endRunOnVulkanError("Failed to submit the new targets' first layouts!", result);
        return false;
    }
    sceneRetireQueue.retire(
      frameSerials.markUnfenced(), [logical, pool, submitted] { logical.freeCommandBuffers(pool, 1, &submitted); });
    return true;
}

void Kataglyphis::VulkanRenderer::releaseRetiredSceneResources()
{
    if (sceneRetireQueue.size() == 0) { return; }
    pollInFlightFences();
    std::ignore = sceneRetireQueue.releaseCompleted(frameSerials.completed());
}

void Kataglyphis::VulkanRenderer::pollInFlightFences()
{
    for (std::size_t slot = 0; slot < frameSync.inFlightFenceCount(); ++slot) {
        const vk::Fence fence = frameSync.inFlightFenceAt(slot);
        if (fence && Kataglyphis::fenceStatus(device->getLogicalDevice(), fence) == vk::Result::eSuccess) {
            frameSerials.markSlotComplete(slot);
        }
    }
}

void Kataglyphis::VulkanRenderer::markTargetDescriptorsStale()
{ targetDescriptorsStale.assign(vulkanSwapChain.getNumberSwapChainImages(), 1); }

void Kataglyphis::VulkanRenderer::markSceneDescriptorsStale()
{
    sceneDescriptorsStale.assign(vulkanSwapChain.getNumberSwapChainImages(), 1);
    ++sceneChanges;
}

void Kataglyphis::VulkanRenderer::refreshStaleSceneDescriptors(uint32_t image_index)
{
    if (image_index < targetDescriptorsStale.size() && targetDescriptorsStale[image_index] != 0) {
        targetDescriptorsStale[image_index] = 0;
        writePostDescriptorsForImage(image_index);
        writeGBufferDescriptorsForImage(image_index);
        writeOcclusionForImage(image_index);
        writeSceneBehindForImage(image_index);
        if (sceneTraceable()) { writeRaytracingDescriptorsForImage(image_index); }
    }
    if (image_index >= sceneDescriptorsStale.size() || sceneDescriptorsStale[image_index] == 0) { return; }
    sceneDescriptorsStale[image_index] = 0;
    writeObjectDescriptionDescriptorsForImage(image_index);
    writeTexturesForImage(image_index);
    if (sceneTraceable()) { writeRaytracingDescriptorsForImage(image_index); }
}

void Kataglyphis::VulkanRenderer::handleModelReloadRequest(const GUISceneSharedVars &sceneSettings)
{
    if (sceneSettings.model_reload_requested) {
        const auto model_paths = sceneConfig::getAvailableModelPaths();
        const int sel = sceneSettings.selected_model_index;
        if (sel >= 0 && sel < static_cast<int>(model_paths.size())) {
            // The worker parses while the scene draws; pollModelLoad replaces it, or keeps it when the load fails.
            beginModelReplace(model_paths[static_cast<size_t>(sel)]);
        }
    }
}

void Kataglyphis::VulkanRenderer::beginModelReplace(std::string modelPath)
{
    output.notice.clear();
    scene->beginModelReplaceAsync(std::move(modelPath));
}

void Kataglyphis::VulkanRenderer::reportModelLoadFailure(const ModelLoadFailure &failure)
{
    // Rust opens no startup model its notes call missing, so those notes stay where C++ tried the file anyway.
    if (!failure.replacesScene && !output.notice.empty()) { return; }
    setNotice(loadFailedText(failure.modelPath, failure.error), NoticeKind::Error);
}

bool Kataglyphis::VulkanRenderer::holdUploadForItsNotice(
  const Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars &rendererSettings)
{
    // One update publishes the stage; the next one's frame draws and presents it.
    constexpr int kNoticeFrames = 2;
    // The editor's menu bar takes the top of the window, so a hidden editor has the scene there and shows no stage.
    const bool editor_shown = rendererSettings.scene_viewport.y0 > 0.0F;
    if (!editor_shown || !scene->isModelParsed() || uploadNoticeFrames == kNoticeFrames) {
        uploadNoticeFrames = 0;
        return false;
    }
    ++uploadNoticeFrames;
    return true;
}

void Kataglyphis::VulkanRenderer::publishLoadProgress()
{
    const std::string_view loading = scene->pendingModelLoadPath();
    const bool uploads = uploadNoticeFrames > 0 && scene->isModelParsed();
    if (loading == loadProgressPath && uploads == loadProgressUploads) { return; }
    loadProgressPath = std::string(loading);
    loadProgressUploads = uploads;
    if (loading.empty()) {
        output.loadProgress.clear();
    } else {
        output.loadProgress = uploads ? loadUploadingText(loadProgressPath) : loadParsingText(loadProgressPath);
    }
}

void Kataglyphis::VulkanRenderer::handleFrameSceneRequest(const GUISceneSharedVars &sceneSettings)
{
    // Rust's FrameScene does nothing before a scene has a start view.
    if (!sceneSettings.frame_scene_requested || scene->getLoadedModelPath().empty() || scene->getModelCount() == 0) {
        return;
    }
    const CameraPose &fixed = camera->fixed_pose();
    const CameraPose start = startView(frameScene(scene->getLoadedModelMetadata(), fixed), fixed);
    camera->apply_pose(start);
    camera->set_orbit(orbitReach(start, scene->getLoadedModelMetadata().bounds));
    // The user asked for the start view, so it stays still, as Rust's frame_scene.
    camera->set_auto_orbit(false);
    // Rust's apply_framing leaves the shadow distance the user's.
    output.publishedFov = start.fov;
    output.publishedFlySpeed = start.movementSpeed;
}

void Kataglyphis::VulkanRenderer::keepViewsIn(const std::filesystem::path &folder)
{
    viewBook = ViewBook(folder);
    openViews();
}

Kataglyphis::HeldViews Kataglyphis::VulkanRenderer::takeViews()
{ return HeldViews{ .book = std::exchange(viewBook, ViewBook{}), .pending = std::exchange(pendingView, {}) }; }

void Kataglyphis::VulkanRenderer::adoptViews(HeldViews views)
{
    viewBook = std::move(views.book);
    pendingView = std::move(views.pending);
}

void Kataglyphis::VulkanRenderer::openViews()
{
    output.loadedModelName = sceneName(scene->getLoadedModelPath());
    publishViews(viewBook.openScene(output.loadedModelName));
}

void Kataglyphis::VulkanRenderer::publishViews(const std::string &problem)
{
    output.savedViews = viewBook.views();
    if (problem.empty()) { return; }
    spdlog::error("{}", problem);
    setNotice(problem, NoticeKind::Error);
}

void Kataglyphis::VulkanRenderer::placeCamera(const ViewCamera &view)
{
    CameraPose pose = camera->fixed_pose();
    pose.eye = glm::vec3(view.eye[0], view.eye[1], view.eye[2]);
    pose.yaw = view.yaw;
    pose.pitch = view.pitch;
    pose.fov = view.fov;
    pose.nearPlane = view.nearPlane;
    pose.farPlane = view.farPlane;
    // No part of a view, so it stays the user's.
    pose.movementSpeed = camera->get_movement_speed();
    camera->apply_pose(pose);
    camera->set_orbit(orbitReach(pose, scene->getLoadedModelMetadata().bounds));
}

void Kataglyphis::VulkanRenderer::showView(const SavedView &view)
{
    viewBook.endFlight();
    camera->set_auto_orbit(false);
    SavedView shown = view;
    // A file may look straight up or down, where the view matrix has no up axis; Rust stops there too.
    shown.camera.pitch = std::clamp(shown.camera.pitch, -Frontend::kPitchLimitDegrees, Frontend::kPitchLimitDegrees);
    placeCamera(shown.camera);
    output.publishedView = std::move(shown);
}

namespace {
// Where the camera stands, with the Camera tab's field of view: its slider moves before updateUniforms sets the lens.
auto viewFrom(const Camera &camera, float fov) -> Kataglyphis::ViewCamera
{
    const glm::vec3 eye = camera.get_camera_position();
    return Kataglyphis::ViewCamera{ .eye = { eye.x, eye.y, eye.z },
        .yaw = camera.get_yaw(),
        .pitch = camera.get_pitch(),
        .fov = fov,
        .nearPlane = camera.get_near_plane(),
        .farPlane = camera.get_far_plane() };
}
}// namespace

void Kataglyphis::VulkanRenderer::handleViewRequest(const RenderSettings &settings)
{
    const ViewRequest &request = settings.scene.view_request;
    const auto row = static_cast<std::size_t>(std::max(request.row, 0));
    const ViewCamera now = viewFrom(*camera, settings.scene.camera_fov);
    switch (request.action) {
    case ViewAction::None:
        break;
    case ViewAction::Show:
        if (row < output.savedViews.size()) { showView(output.savedViews[row]); }
        break;
    case ViewAction::Remove:
        publishViews(viewBook.remove(row));
        break;
    case ViewAction::Save: {
        const auto &sun = settings.scene.directional_light_direction;
        publishViews(viewBook.add(now, { sun[0], sun[1], sun[2] }, viewModeOf(settings.renderer)));
        break;
    }
    case ViewAction::ToggleFlight:
        viewBook.toggleFlight(now);
        if (viewBook.isFlying()) { camera->set_auto_orbit(false); }
        break;
    }
}

void Kataglyphis::VulkanRenderer::advanceFlight(const RenderSettings &settings)
{
    // Before it moves anything: a held key that is not flying yet, or a look that stands still, ends the flight too.
    if (window->is_steering()) { viewBook.endFlight(); }
    const ViewCamera now = viewFrom(*camera, settings.scene.camera_fov);
    if (const std::optional<ViewCamera> next = viewBook.fly(settings.time_seconds, now); next.has_value()) {
        placeCamera(*next);
        // The flight steers the camera alone; the sun and the mode stay.
        output.publishedView = SavedView{ .name = {}, .camera = *next, .towardSun = {}, .mode = {} };
    }
    output.fliesThroughViews = viewBook.isFlying();
}

void Kataglyphis::VulkanRenderer::simulateMissingTlasForTesting()
{
    if (!waitForDeviceIdleOrEndRun("Failed to wait for the device before dropping the TLAS!")) { return; }
    asManager.simulateMissingTlasForTesting();
    asManager.takeRetired().release(device->getLogicalDevice());
}

void Kataglyphis::VulkanRenderer::simulateFailedAmbientBakeForTesting()
{
    if (!waitForDeviceIdleOrEndRun("Failed to wait for the device before the failed bake!")) { return; }
    ambientMaps.cleanUp();
    ambientMaps.init(device, graphics_command_pool.get());
    // A cube without a view, as SkyBox::uploadCubeMapFaces leaves one it could not fill.
    Kataglyphis::Texture unuploaded;
    (void)ambientMaps.bake(unuploaded, 0);
    skyBakePending = true;
    updateAllDescriptorSets();
}

void Kataglyphis::VulkanRenderer::shaderHotReload()
{
    // Every pipeline a frame in flight still executes is replaced.
    if (!waitForDeviceIdleOrEndRun("Failed to wait for the device before a shader hot reload!")) { return; }
    renderStages.shaderHotReload();
}

// Must reach every SPIR-V-loading stage (BuildIntegrity.EverySpirvLoadingSubsystemImplementsShaderHotReload).
void Kataglyphis::VulkanRenderer::registerBuiltInStages()
{
    using Kataglyphis::VulkanRendererInternals::FrontendShared::GpuTimedPass;
    std::array<RenderStage, 18> built_in{};

    // Before every pass that draws or traces the posed meshes.
    built_in[11].name = "pose";
    built_in[11].order = RenderStageOrder::Pose;
    built_in[11].timedPass = GpuTimedPass::Pose;
    built_in[11].labelColor = std::array{ 0.30F, 0.75F, 0.70F, 1.0F };
    built_in[11].enabled = [this](const RenderStageFrame &frame) {
        return posePending || (posedBlasStale && tracesScene(frame.tracingOwnsFrame));
    };
    built_in[11].record = [this](const RenderStageFrame &frame) { recordPoseStage(frame); };
    built_in[11].resize = [this](
                            const RenderStageResize &resize) { posePass.recreateFrameResources(resize.imageCount); };
    built_in[11].shaderHotReload = [this] {
        posePass.shaderHotReload();
        // A paused clip would keep showing what the old kernel wrote.
        posePending = true;
    };

    built_in[12].name = "sky_bake";
    built_in[12].order = RenderStageOrder::SkyBake;
    built_in[12].labelColor = std::array{ 0.35F, 0.60F, 0.95F, 1.0F };
    built_in[12].enabled = [this](const RenderStageFrame &) { return skyBakeDue() || skyCells.uploadDue(); };
    built_in[12].record = [this](const RenderStageFrame &frame) { recordSkyBakeStage(frame); };

    built_in[0].name = "shadow_cascades";
    built_in[0].order = RenderStageOrder::ShadowCascades;
    built_in[0].timedPass = GpuTimedPass::ShadowCascades;
    built_in[0].labelColor = std::array{ 0.55F, 0.35F, 0.10F, 1.0F };
    // RT and PT shadow by rays, so only a ray-traced frame's fog reads the maps; a debug view reads where they lie.
    built_in[0].enabled = [this](const RenderStageFrame &frame) {
        return frameSettings.scene.shadows_enabled && !showsDebugView()
               && (!frame.tracingOwnsFrame || sceneUBO.fog.air.w > 0.0F);
    };
    built_in[0].record = [this](const RenderStageFrame &frame) { recordShadowStage(frame); };
    built_in[0].recordSkipped = [this](const RenderStageFrame &frame) {
        vk::CommandBuffer commandBuffer = frame.commandBuffer;
        dirShadowMap.recordSkippedPass(commandBuffer);
        output.visibility.shadow_casters_drawn = 0;
        output.visibility.shadow_casters_total = 0;
    };
    built_in[0].shaderHotReload = [this] { dirShadowMap.shaderHotReload(); };

    built_in[5].name = "punctual_shadows";
    built_in[5].order = RenderStageOrder::PunctualShadows;
    built_in[5].timedPass = GpuTimedPass::PunctualShadows;
    built_in[5].labelColor = std::array{ 0.75F, 0.45F, 0.15F, 1.0F };
    // Every frame while enabled: lights and casters can move; traced frames shadow the lights by rays.
    built_in[5].enabled = [this](const RenderStageFrame &frame) {
        return frameSettings.scene.punctual_shadows_enabled && !frame.tracingOwnsFrame
               && punctualShadows.slotCount() > 0;
    };
    built_in[5].record = [this](const RenderStageFrame &frame) { recordPunctualShadowStage(frame); };
    built_in[5].recordSkipped = [this](const RenderStageFrame &frame) {
        punctualShadows.recordSkippedPass(frame.commandBuffer);
    };
    built_in[5].shaderHotReload = [this] { punctualShadows.shaderHotReload(); };

    built_in[10].name = "cloud_shadow";
    built_in[10].order = RenderStageOrder::CloudShadow;
    built_in[10].timedPass = GpuTimedPass::CloudShadow;
    built_in[10].labelColor = std::array{ 0.60F, 0.65F, 0.80F, 1.0F };
    // Traced frames too, which dim the sun by the same map; a still sun over still clouds keeps the last bake.
    built_in[10].enabled = [this](const RenderStageFrame &) {
        return frameSettings.scene.clouds_enabled && frameSettings.scene.cloud_shadows
               && clouds.shadowBakeNeeded(Kataglyphis::makeCloudShadowKey(sceneUBO));
    };
    built_in[10].record = [this](const RenderStageFrame &frame) { recordCloudShadowStage(frame); };

    // After both shadow maps it reads, and before the main stage, whose passes read it.
    built_in[14].name = "fog_volume";
    built_in[14].order = RenderStageOrder::FogVolume;
    built_in[14].timedPass = GpuTimedPass::FogVolume;
    built_in[14].labelColor = std::array{ 0.75F, 0.78F, 0.72F, 1.0F };
    built_in[14].enabled = [this](const RenderStageFrame &) { return sceneUBO.fog.air.w > 0.0F; };
    built_in[14].record = [this](const RenderStageFrame &frame) { recordFogStage(frame); };
    built_in[14].shaderHotReload = [this] { fogStage.shaderHotReload(sharedRenderDescriptors.getLayout()); };

    built_in[1].name = "main";
    built_in[1].order = RenderStageOrder::Main;
    built_in[1].timedPass = GpuTimedPass::Main;
    built_in[1].record = [this](const RenderStageFrame &frame) { recordMainStage(frame); };
    // The scene colour, the drawn raster path's targets and the traced ones follow the new scene extent.
    built_in[1].resize = [this](const RenderStageResize &resize) {
        createSceneColor();
        createPictureTarget(resize.commands);
        rasterizer.recreateFrameResources(resize.retire, resize.sceneExtent, resize.imageCount);
        deferredRasterizer.recreateFrameResources(resize.retire, resize.sceneExtent);
        occlusionCuller.recreateFrameResources(resize.retire, resize.sceneExtent, resize.imageCount);
        ssaoStage.recreateFrameResources(resize.retire, resize.sceneExtent, resize.imageCount);
        sceneBehindStage.recreateFrameResources(resize.retire, resize.sceneExtent, resize.imageCount);
        // The accumulation history is extent-sized; recreating it also resets the frame counter. Released stay so.
        const bool keep_history = std::exchange(keepPathTracingHistory, false);
        if (tracedDepth.getImage()) {
            // F12's shot hands the screen's history back instead, so the screen's mean goes on.
            if (!keep_history && pathTracingHistoryNeeded()) {
                createPathTracingAccumulationResources(resize.commands);
            }
            createTracedDepthResources(resize.commands);
        }
        debugLinePass.recreateFrameResources(resize.imageCount);
        tracedOcclusionStage.recreateFrameResources(resize.retire, resize.sceneExtent, resize.imageCount);
        reflectionStage.recreateFrameResources(resize.retire, resize.sceneExtent, resize.imageCount);
        if (tracesRays()) { denoiseStage.recreateFrameResources(resize.retire, resize.sceneExtent, resize.imageCount); }
    };
    built_in[1].shaderHotReload = [this] {
        rasterizer.shaderHotReload(materialPassLayouts());
        deferredRasterizer.shaderHotReload(deferredGeometryLayouts(), deferredLightingLayouts());
        // It culls inside both raster paths.
        occlusionCuller.shaderHotReload();
        rasterizer.depthResolve().shaderHotReload();
        wireframePass.shaderHotReload(materialPassLayouts());
        debugLinePass.shaderHotReload();
        // SSAO records inside the raster paths, before their lighting.
        ssaoStage.shaderHotReload();
        sceneBehindStage.shaderHotReload();
        tracedOcclusionStage.shaderHotReload(sharedRenderDescriptors.getLayout());
        reflectionStage.shaderHotReload(deferredLightingLayouts());
        // The sky draws inside the main stage's passes.
        skyBox.shaderHotReload();
        if (Kataglyphis::Texture *cube_map = skyBox.getCubeMapTexture(); cube_map != nullptr) {
            ambientMaps.shaderHotReload(*cube_map, skyBox.getCubeFaceSize(), skyBox.getCubeFacesHash());
            skyBakePending = true;
        }
        if (tracesRays()) {
            std::array<vk::DescriptorSetLayout, 2> const layouts = { sharedRenderDescriptors.getLayout(),
                raytracingDescriptors.getLayout() };
            if (device->rayTraversal() == RayTraversal::Hardware) {
                raytracingStage.shaderHotReload(layouts);
            } else {
                raytracingComputeStage.shaderHotReload(layouts);
            }
            pathTracing.shaderHotReload(layouts);
            denoiseStage.shaderHotReload();
            // A reloaded kernel is another estimator: averaging its samples into the old mean biases it.
            pathTracingAccumulatedSamples = 0;
        }
    };

    built_in[2].name = "clouds";
    built_in[2].order = RenderStageOrder::Clouds;
    built_in[2].timedPass = GpuTimedPass::Clouds;
    built_in[2].labelColor = std::array{ 0.80F, 0.85F, 0.95F, 1.0F };
    built_in[2].enabled = [this](const RenderStageFrame &) { return frameSettings.scene.clouds_enabled; };
    built_in[2].record = [this](const RenderStageFrame &frame) { recordCloudsStage(frame); };
    built_in[2].resize = [this](const RenderStageResize &resize) {
        clouds.recreateFrameResources(resize.retire, resize.commands, resize.sceneExtent, resize.imageCount);
    };
    built_in[2].shaderHotReload = [this] { clouds.shaderHotReload(sharedRenderDescriptors.getLayout()); };

    built_in[4].name = "cloud_upsample";
    built_in[4].order = RenderStageOrder::CloudUpsample;
    built_in[4].timedPass = GpuTimedPass::CloudUpsample;
    built_in[4].labelColor = std::array{ 0.70F, 0.75F, 0.95F, 1.0F };
    built_in[4].enabled = [this](const RenderStageFrame &) {
        return frameSettings.scene.clouds_enabled && frameSettings.scene.cloud_half_resolution;
    };
    built_in[4].record = [this](const RenderStageFrame &frame) { recordCloudUpsampleStage(frame); };

    // After the clouds, which it takes in, and before everything that reads the picture as the display will show it.
    built_in[13].name = "temporal";
    built_in[13].order = RenderStageOrder::Temporal;
    built_in[13].timedPass = GpuTimedPass::Temporal;
    built_in[13].labelColor = std::array{ 0.40F, 0.80F, 0.90F, 1.0F };
    built_in[13].enabled = [this](const RenderStageFrame &) { return temporalResolvesFrame(); };
    built_in[13].record = [this](const RenderStageFrame &frame) { recordTemporalStage(frame); };
    built_in[13].resize = [this](const RenderStageResize &resize) {
        temporalStage.recreateFrameResources(resize.retire, resize.commands, resize.outputExtent, resize.imageCount);
    };
    built_in[13].shaderHotReload = [this] {
        temporalStage.motion().shaderHotReload();
        temporalStage.shaderHotReload();
    };

    // After the temporal stage, whose mean must not hold what moves, and before the exposure that meters it.
    built_in[16].name = "particles";
    built_in[16].order = RenderStageOrder::Particles;
    built_in[16].timedPass = GpuTimedPass::Particles;
    built_in[16].labelColor = std::array{ 0.95F, 0.55F, 0.20F, 1.0F };
    built_in[16].enabled = [this](const RenderStageFrame &) { return particlesDrawFrame(); };
    built_in[16].record = [this](const RenderStageFrame &frame) { recordParticleStage(frame); };
    built_in[16].resize = [this](const RenderStageResize &resize) {
        particleStage.recreateFrameResources(resize.imageCount);
    };
    built_in[16].shaderHotReload = [this] { particleStage.shaderHotReload(); };

    // After the clouds, as Rust's histogram row: it meters the HDR target the scene passes left.
    built_in[7].name = "histogram";
    built_in[7].order = RenderStageOrder::Histogram;
    built_in[7].timedPass = GpuTimedPass::Histogram;
    built_in[7].labelColor = std::array{ 0.95F, 0.85F, 0.30F, 1.0F };
    built_in[7].enabled = [this](const RenderStageFrame &) { return frameSettings.renderer.auto_exposure; };
    built_in[7].record = [this](const RenderStageFrame &frame) {
        exposureStage.recordHistogram(frame.commandBuffer, frame.imageIndex, pictureExtent());
    };
    // A new image count needs a parameter buffer and a set per image; the HDR targets are bound with post's.
    built_in[7].resize = [this](const RenderStageResize &resize) {
        exposureStage.recreateFrameResources(resize.imageCount);
    };
    built_in[7].shaderHotReload = [this] { exposureStage.shaderHotReload(); };

    // Every frame: manual exposure writes the same buffer, so post always reads the EV from it.
    built_in[8].name = "exposure_reduce";
    built_in[8].order = RenderStageOrder::ExposureReduce;
    built_in[8].timedPass = GpuTimedPass::ExposureReduce;
    built_in[8].labelColor = std::array{ 0.95F, 0.75F, 0.25F, 1.0F };
    // But no debug view is exposed, and the exposure it left adapted is the one it comes back to.
    built_in[8].enabled = [this](const RenderStageFrame &) { return !showsDebugView(); };
    built_in[8].record = [this](const RenderStageFrame &frame) {
        exposureStage.recordReduce(frame.commandBuffer, frame.imageIndex, exposureFrameParams());
    };
    // Its clock goes on, or the first exposed frame would adapt over all the time the view was on.
    built_in[8].recordSkipped = [this](const RenderStageFrame &) { lastExposureSeconds = frameSettings.time_seconds; };

    // After the reduce, whose EV the bright pass exposes by, and the clouds, which it composites first.
    built_in[9].name = "bloom";
    built_in[9].order = RenderStageOrder::Bloom;
    built_in[9].timedPass = GpuTimedPass::Bloom;
    built_in[9].labelColor = std::array{ 0.95F, 0.60F, 0.85F, 1.0F };
    built_in[9].enabled = [this](
                            const RenderStageFrame &) { return frameBloomStrength(frameSettings.renderer) > 0.0F; };
    built_in[9].record = [this](const RenderStageFrame &frame) {
        const bool clouds_apart = frameSettings.scene.clouds_enabled && !temporalResolvesFrame();
        bloomStage.recordCommands(frame.commandBuffer, frame.imageIndex, clouds_apart);
    };
    // The half-resolution targets follow the picture's extent, the bright pass's sets the swapchain's image count.
    built_in[9].resize = [this](const RenderStageResize &resize) {
        bloomStage.recreateFrameResources(resize.retire, resize.commands, pictureExtent());
    };
    built_in[9].shaderHotReload = [this] { bloomStage.shaderHotReload(); };

    // Before post: the line itself goes into whichever pass draws the editor.
    built_in[17].name = "outline";
    built_in[17].order = RenderStageOrder::Outline;
    built_in[17].labelColor = std::array{ 0.42F, 0.94F, 0.68F, 1.0F };
    built_in[17].enabled = [this](const RenderStageFrame &frame) { return outlineDrawsFrame(frame); };
    built_in[17].record = [this](const RenderStageFrame &frame) { recordOutlineStage(frame); };
    built_in[17].recordSkipped = [this](const RenderStageFrame &frame) {
        // F12's shot comes between two frames that show the part.
        if (frame.drawsEditor && outlinePass.hasPictures()) {
            retireInto(targetRetireSink(), outlinePass.takePictures());
        }
    };
    built_in[17].resize = [this](const RenderStageResize &resize) {
        outlinePass.recreateFrameResources(resize.imageCount);
        if (outlinePass.hasPictures()) { retireInto(resize.retire, outlinePass.takePictures()); }
    };
    built_in[17].shaderHotReload = [this] { outlinePass.shaderHotReload(materialPassLayouts()); };

    built_in[3].name = "post";
    built_in[3].order = RenderStageOrder::Post;
    built_in[3].timedPass = GpuTimedPass::Post;
    built_in[3].labelColor = std::array{ 0.35F, 0.80F, 0.40F, 1.0F };
    built_in[3].record = [this](const RenderStageFrame &frame) { recordPostStage(frame); };
    built_in[3].shaderHotReload = [this] {
        std::array<vk::DescriptorSetLayout, 1> const descriptor_set_layouts_post = { postDescriptors.getLayout() };
        postStage.shaderHotReload(descriptor_set_layouts_post);
    };

    built_in[6].name = "fxaa";
    built_in[6].order = RenderStageOrder::Fxaa;
    built_in[6].timedPass = GpuTimedPass::Fxaa;
    built_in[6].labelColor = std::array{ 0.55F, 0.85F, 0.55F, 1.0F };
    built_in[6].enabled = [this](const RenderStageFrame &frame) { return fxaaFiltersFrame(frame); };
    built_in[6].record = [this](const RenderStageFrame &frame) {
        fxaaStage.recordCommands(frame.commandBuffer, tonemapTarget(frame));
    };
    // The intermediate follows the output's extent, never the render scale's.
    built_in[6].resize = [this](const RenderStageResize &resize) {
        fxaaStage.recreateFrameResources(resize.outputExtent, resize.outputFormat);
    };
    built_in[6].shaderHotReload = [this] { fxaaStage.shaderHotReload(); };

    built_in[15].name = "hdr_present";
    built_in[15].order = RenderStageOrder::HdrPresent;
    built_in[15].labelColor = std::array{ 0.95F, 0.95F, 0.60F, 1.0F };
    built_in[15].enabled = [](const RenderStageFrame &frame) { return frame.outputFormat == kHdrSurfaceFormat; };
    built_in[15].record = [this](const RenderStageFrame &frame) {
        const auto &display = frameSettings.renderer;
        hdrPresentStage.recordCommands(frame.commandBuffer,
          frame.imageIndex,
          outputTargetOf(frame, outlinePass.line()),
          Kataglyphis::VulkanRendererInternals::hdrShown(display.hdr_paper_white, display.hdr_peak).surfaceWhite);
    };
    built_in[15].resize = [this](const RenderStageResize &resize) {
        hdrPresentStage.recreateFrameResources(resize.outputExtent, resize.outputFormat, resize.imageCount);
    };
    built_in[15].shaderHotReload = [this] { hdrPresentStage.shaderHotReload(); };

    for (RenderStage &stage : built_in) {
        if (renderStages.add(std::move(stage)) != RenderStageRegistry::AddResult::Added) {
            vkFail("A built-in render stage was refused by the stage registry.");
        }
    }
}

bool Kataglyphis::VulkanRenderer::removeRenderStage(std::string_view name)
{
    if (!waitForDeviceIdleOrEndRun("Failed to wait for the device before removing a render stage!")) { return false; }
    return renderStages.remove(name);
}

bool Kataglyphis::VulkanRenderer::recordCommandsUnsubmittedForBenchmark()
{
    constexpr uint32_t image_index = 0;
    if (command_buffers.empty() || frameSync.imagesInFlightFenceCount() == 0) { return false; }
    if (!ensureRasterPathTargets() || !ensureFeatureTargets()) { return false; }
    // The buffer's last submit must have finished before it is reset.
    if (frameSync.imageInFlightFence(image_index)
        && device->getLogicalDevice().waitForFences(1, &frameSync.imageInFlightFence(image_index), VK_TRUE, UINT64_MAX)
             != vk::Result::eSuccess) {
        return false;
    }
    vk::CommandBuffer commandBuffer = command_buffers[image_index];
    vk::CommandBufferBeginInfo begin_info{};
    begin_info.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
    if (Kataglyphis::resetCommandBuffer(commandBuffer) != vk::Result::eSuccess
        || commandBuffer.begin(&begin_info) != vk::Result::eSuccess) {
        return false;
    }
    const bool recorded = record_commands(image_index);
    const bool ended = Kataglyphis::endCommandBuffer(commandBuffer) == vk::Result::eSuccess;
    // None of these queries reach the GPU, so the next readback must not read them.
    gpuTiming.clearPassRecordedMask(image_index);
    // Nor does a cloud-shadow bake recorded here, or a mean.
    clouds.shadowBakeDropped();
    occlusionCuller.frameDropped();
    particleStage.frameDropped();
    temporalStage.restart();
    return recorded && ended;
}

void Kataglyphis::VulkanRenderer::drawFrame(const RenderSettings &settings, RendererFeedback &feedback)
{
    frameSettings = drawnSettings(settings);
    drawFrameImpl();
    // After the present, so the frame F12 was pressed in is on screen before the shot holds the next one up.
    if (std::exchange(screenshotQueued, false)) { renderScreenshot(); }
    if (hdrSave.isPending()) { writeHdrSave(); }
    feedback = output;
}

void Kataglyphis::VulkanRenderer::drawFrameImpl()
{
    const auto end_imgui_frame_if_needed = []() -> void {
        ImGuiContext const *imgui_context = ImGui::GetCurrentContext();
        if (imgui_context != nullptr && imgui_context->WithinFrameScope) { ImGui::EndFrame(); }
    };

    const auto abort_frame_with_fatal_error = [&](const char *message, vk::Result error_code) -> void {
        endRunOnVulkanError(message, error_code);
        abandonUnsubmittedCaptures();
        end_imgui_frame_if_needed();
    };

    // Recoverable post-acquire returns: recreateSwapChain() retires the signaled, never-waited acquire semaphore.
    const auto abort_frame_after_acquire = [&](const char *message,
                                             spdlog::level::level_enum level = spdlog::level::err) -> void {
        spdlog::log(level, message);
        abandonUnsubmittedCaptures();
        end_imgui_frame_if_needed();
        recreateSwapChain();
    };
    // A drop recreates the swapchain like any recovery, so a streak of drops that never passes ends the run.
    const auto drop_frame_after_acquire = [&](const char *message) -> void {
        abort_frame_after_acquire(message);
        ++consecutive_dropped_frames;
        if (consecutive_dropped_frames >= kMaxConsecutiveDroppedFrames) {
            spdlog::error(fmt::format("{} frames in a row were dropped; ending the run.", consecutive_dropped_frames));
            fatal_frame_error = true;
            if (window != nullptr && window->get_window() != nullptr) {
                glfwSetWindowShouldClose(window->get_window(), GLFW_TRUE);
            }
        }
    };

    // Reset, begin and end fail only out of memory, which may pass, so the frame is dropped and the next one tries again.
    const auto command_buffer_failed = [](const char *call, vk::Result error_code) -> std::string {
        return fmt::format("Failed to {} the frame's command buffer (vk::Result={}); dropping this frame.",
          call,
          static_cast<int>(error_code));
    };

    if (frameSync.frameSyncCount() == 0) {
        spdlog::error("No synchronization frames available; skipping draw frame.");
        end_imgui_frame_if_needed();
        return;
    }

    // Before a resize, which recreates the targets that exist: drawFrame's settings may name the other raster path.
    if (!ensureRasterPathTargets() || !ensureFeatureTargets()) {
        end_imgui_frame_if_needed();
        return;
    }
    // drawFrame's settings may carry another scale than updateStateDueToUserInput's, as a test's do.
    if (!applyRenderScale()) {
        end_imgui_frame_if_needed();
        return;
    }

    // Checked last: checkChangedFramebufferSize() clears the flag, so a blocked recreate would lose the resize.
    if (frameSync.frameSyncCount() > 0 && !frameSync.inFlightFencesEmpty() && checkChangedFramebufferSize()) {
        if (!recreateSwapChain()) {
            end_imgui_frame_if_needed();
            return;
        }
    }

    if (frameSync.currentFrame() >= frameSync.inFlightFenceCount()
        || frameSync.currentFrame() >= frameSync.imageAvailableCount()) {
        spdlog::error(fmt::format("Frame synchronization index out of range: {}", frameSync.currentFrame()));
        end_imgui_frame_if_needed();
        return;
    }

    if (!frameSync.inFlightFence() || !frameSync.imageAvailableSemaphore()) {
        spdlog::error(fmt::format("Synchronization handles are invalid for frame {}.", frameSync.currentFrame()));
        fatal_frame_error = true;
        if (window != nullptr && window->get_window() != nullptr) {
            glfwSetWindowShouldClose(window->get_window(), GLFW_TRUE);
        }
        end_imgui_frame_if_needed();
        return;
    }

    vk::Result result = device->getLogicalDevice().waitForFences(
      1, &frameSync.inFlightFence(), VK_TRUE, std::numeric_limits<uint64_t>::max());
    if (device_loss_simulated) { result = vk::Result::eErrorDeviceLost; }
    if (result != vk::Result::eSuccess) {
        abort_frame_with_fatal_error("Failed to wait for fences!", result);
        return;
    }
    frameSerials.markSlotComplete(frameSync.currentFrame());
    releaseRetiredSceneResources();
    // Before this frame records: a BLAS compaction submits ahead of it, and finished builds give their scratch back.
    asManager.collect(scene);
    // Reset for this frame's submit below, so the copies it guarded are marked finished first.
    frameCapture.fenceWaited(frameSync.inFlightFence());
    hdrCapture.fenceWaited(frameSync.inFlightFence());
    hdrSave.fenceWaited(frameSync.inFlightFence());
    bloomCapture.fenceWaited(frameSync.inFlightFence());

    uint32_t image_index = 0;
    // The enhanced overload asserts on eErrorOutOfDateKHR, which this frame recovers from.
    result = device->getLogicalDevice().acquireNextImageKHR(vulkanSwapChain.getSwapChain(),
      std::numeric_limits<uint64_t>::max(),
      frameSync.imageAvailableSemaphore(),
      nullptr,
      &image_index);

    if (result == vk::Result::eErrorOutOfDateKHR) {
        // What every resize brings.
        abort_frame_after_acquire("Swapchain out of date at acquire; recreating.", spdlog::level::info);
        return;
    }

    // eSuboptimalKHR still signaled the semaphore, so render and present; the present path recreates afterwards.
    if (result != vk::Result::eSuccess && result != vk::Result::eSuboptimalKHR) {
        abort_frame_with_fatal_error("Failed to acquire next image!", result);
        return;
    }

    if (image_index >= frameSync.imagesInFlightFenceCount() || image_index >= command_buffers.size()) {
        abort_frame_after_acquire(fmt::format("Swapchain image index out of range: {}", image_index).c_str());
        return;
    }

    if (image_index >= frameSync.renderFinishedCount() || !frameSync.renderFinishedSemaphore(image_index)) {
        abort_frame_after_acquire(
          fmt::format("Render-finished semaphore missing for swapchain image {}.", image_index).c_str());
        return;
    }

    if (frameSync.imageInFlightFence(image_index)) {
        result =
          device->getLogicalDevice().waitForFences(1, &frameSync.imageInFlightFence(image_index), VK_TRUE, UINT64_MAX);
        if (result != vk::Result::eSuccess) {
            abort_frame_with_fatal_error("Failed to wait for image in-flight fence!", result);
            return;
        }
    }

    // The fence wait above means this image's queries are complete, so the readback never stalls.
    gpuTiming.readTimings(*device, image_index, output.gpuTimings);
    if (const std::optional<float> ev = exposureStage.readDisplayedEv(image_index)) { output.exposureEv = *ev; }
    if (const auto counts = occlusionCuller.readCounts(image_index); counts.has_value()) { occlusionCounts = counts; }

    frameSync.imageInFlightFence(image_index) = frameSync.inFlightFence();

    result = Kataglyphis::resetCommandBuffer(command_buffers[image_index]);
    if (result != vk::Result::eSuccess) {
        drop_frame_after_acquire(command_buffer_failed("reset", result).c_str());
        return;
    }

    vk::CommandBufferBeginInfo buffer_begin_info{};
    buffer_begin_info.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
    result = command_buffers[image_index].begin(&buffer_begin_info);
    if (result != vk::Result::eSuccess) {
        drop_frame_after_acquire(command_buffer_failed("begin", result).c_str());
        return;
    }

    recordTransformUpdate(command_buffers[image_index]);

    if (!update_uniform_buffers(image_index)) {
        // End recording first: recreateSwapChain() must not free a buffer still recording.
        std::ignore = Kataglyphis::endCommandBuffer(command_buffers[image_index]);
        drop_frame_after_acquire("Failed to update uniform buffers; dropping this frame.");
        return;
    }

    const bool raytracing_available = device->supportsHardwareAcceleratedRRT();
    // The mode this frame draws, not the GUI's pick: without a TLAS a ray- or path-tracing pick still draws raster.
    const char *const render_mode =
      Kataglyphis::VulkanRendererInternals::FrontendShared::renderModeLogName(drawnRenderMode());

    if (!record_commands(image_index)) {
        std::ignore = Kataglyphis::endCommandBuffer(command_buffers[image_index]);
        drop_frame_after_acquire("record_commands failed; dropping this frame.");
        return;
    }

    result = Kataglyphis::endCommandBuffer(command_buffers[image_index]);
    if (result != vk::Result::eSuccess) {
        drop_frame_after_acquire(command_buffer_failed("end", result).c_str());
        return;
    }

    const vk::SemaphoreSubmitInfo wait_info = Kataglyphis::buildSemaphoreSubmitInfo(
      frameSync.imageAvailableSemaphore(), Kataglyphis::kSwapchainAcquireWaitStage);
    const vk::SemaphoreSubmitInfo signal_info = Kataglyphis::buildSemaphoreSubmitInfo(
      frameSync.renderFinishedSemaphore(image_index), Kataglyphis::kRenderFinishedSignalStage);
    const vk::CommandBufferSubmitInfo command_buffer_info{ command_buffers[image_index] };

    vk::SubmitInfo2 submit_info{};
    submit_info.waitSemaphoreInfoCount = 1;
    submit_info.pWaitSemaphoreInfos = &wait_info;
    submit_info.commandBufferInfoCount = 1;
    submit_info.pCommandBufferInfos = &command_buffer_info;
    submit_info.signalSemaphoreInfoCount = 1;
    submit_info.pSignalSemaphoreInfos = &signal_info;

    result = device->getLogicalDevice().resetFences(1, &frameSync.inFlightFence());
    if (result != vk::Result::eSuccess) {
        abort_frame_with_fatal_error("Failed to reset fences!", result);
        return;
    }

    result = device->getGraphicsQueue().submit2(1, &submit_info, frameSync.inFlightFence());
    if (result != vk::Result::eSuccess) {
        spdlog::error(
          fmt::format("Queue submit context: frame={}, imageIndex={}, renderMode={}, supportsRRT={}, cmdBufferIndex={}",
            frameSync.currentFrame(),
            image_index,
            render_mode,
            raytracing_available,
            image_index));
        abort_frame_with_fatal_error("Failed to submit command buffer to queue!", result);
        return;
    }
    breadcrumbs.markSubmitted(image_index);
    clouds.shadowBakeSubmitted();
    occlusionCuller.frameSubmitted();
    particleStage.frameSubmitted();
    std::ignore = frameSerials.markSubmitted(frameSync.currentFrame());
    consecutive_dropped_frames = 0;
    // Submitted: the frames after this one see the moved transforms and the posed vertices in place.
    pendingLightRows.clear();
    for (const std::shared_ptr<Model> &model : scene->get_model_list()) { model->materialEditsSubmitted(); }
    tlasUpdatePending = false;
    posedBlasStale = (posedBlasStale || posePending) && !tracesScene(raytracingOwnsFrame(image_index));
    posePending = false;
    // A frame that showed another sky left the computed one as it was.
    skyBakePending = skyBakePending && !skyBakeDue();
    skyCells.frameSubmitted();

    // takeCapturedFrame() waits on this frame's in-flight fence.
    frameCapture.bindSubmitFence(frameSync.inFlightFence());
    hdrCapture.bindSubmitFence(frameSync.inFlightFence());
    hdrSave.bindSubmitFence(frameSync.inFlightFence());
    bloomCapture.bindSubmitFence(frameSync.inFlightFence());
    exposureStage.bindCaptureFence(frameSync.inFlightFence());

    vk::PresentInfoKHR present_info{};
    present_info.waitSemaphoreCount = 1;
    present_info.pWaitSemaphores = &frameSync.renderFinishedSemaphore(image_index);
    present_info.swapchainCount = 1;
    const vk::SwapchainKHR swapchain = vulkanSwapChain.getSwapChain();
    present_info.pSwapchains = &swapchain;
    present_info.pImageIndices = &image_index;

    result = device->getPresentationQueue().presentKHR(&present_info);

    if (result == vk::Result::eErrorOutOfDateKHR || result == vk::Result::eSuboptimalKHR) {
        if (!recreateSwapChain()) { return; }
    } else if (result != vk::Result::eSuccess) {
        abort_frame_with_fatal_error("Failed to present image!", result);
        return;
    }

    frameSync.advanceFrame();
}

bool Kataglyphis::VulkanRenderer::checkChangedFramebufferSize()
{
    if (window == nullptr) { return false; }

    if (window->framebuffer_size_has_changed()) {
        window->reset_framebuffer_has_changed();
        return true;
    }

    return false;
}

void Kataglyphis::VulkanRenderer::reprovisionPerImageResources()
{
    cleanUpUBOs();
    create_uniform_buffers();

    cleanUpDescriptorResources();
    initDescriptorResources();

    // After initDescriptorResources(): the shadow map is per image and caches the shared layout just replaced.
    reinitShadowMapForCurrentSettings();
    reinitPunctualShadows();

    if (tracesRays()) {
        raytracingDescriptors.cleanUp();
        createRaytracingDescriptorResources();
        computeBvh.recreateFrameResources(vulkanSwapChain.getNumberSwapChainImages());
        sceneEmitters.recreateFrameResources(vulkanSwapChain.getNumberSwapChainImages());
    }

    computedSky.createFrameResources(vulkanSwapChain.getNumberSwapChainImages());
    skyCellsTable.createFrameResources(vulkanSwapChain.getNumberSwapChainImages());
    skyBox.createFrameResources(vulkanSwapChain.getNumberSwapChainImages());
}

bool Kataglyphis::VulkanRenderer::recreateSwapChain()
{
    int width = 0, height = 0;
    glfwGetFramebufferSize(window->get_window(), &width, &height);
    while (width == 0 || height == 0) {
        glfwGetFramebufferSize(window->get_window(), &width, &height);
        glfwWaitEvents();
    }

    // Nothing is rebuilt on a failed device, and a loss seen first here logs the trails before they are reset.
    if (!waitForDeviceIdleOrEndRun("Failed to wait for the device before recreating the swapchain!")) { return false; }

    // createSynchronization() recreates every fence; after waitIdle the captured pixels stay readable.
    frameCapture.invalidateFence();
    hdrCapture.invalidateFence();
    hdrSave.invalidateFence();
    bloomCapture.invalidateFence();
    exposureStage.invalidateCaptureFence();

    uint32_t oldImageCount = vulkanSwapChain.getNumberSwapChainImages();

    // No framebuffers to rebuild: every pass names its swapchain image view at vkCmdBeginRendering.
    vulkanSwapChain.recreate(device, device->getSurface(), frameSettings.renderer.vsync, frameSettings.renderer.hdr);
    output.offersHdr = vulkanSwapChain.offersHdr();

    // The query pool and the breadcrumb trails are sized per swapchain image.
    gpuTiming.create(*device, vulkanSwapChain.getNumberSwapChainImages(), output.gpuTimings);
    breadcrumbs.create(device, vulkanSwapChain.getNumberSwapChainImages());

    uint32_t newImageCount = vulkanSwapChain.getNumberSwapChainImages();

    if (!resizeStagesToOutput()) { return false; }

    // A new image count re-provisions every per-image resource, not just the descriptor pools.
    if (newImageCount != oldImageCount) { reprovisionPerImageResources(); }

    updateAllDescriptorSets();

    create_command_buffers();
    return createSynchronization();
}

bool Kataglyphis::VulkanRenderer::update_uniform_buffers(uint32_t image_index)
{
    if (image_index >= globalUBOMapped.size() || image_index >= sceneUBOMapped.size()) {
        spdlog::error(fmt::format("Uniform buffer index out of range: {}", image_index));
        return false;
    }

    // Here, not in updateUniforms: drawFrame may rescale or recreate after it, and the grid must match this frame.
    updateTileLights(image_index);
    // Nor may the lighting read shares whose pictures the frame lacks.
    frameShares = tracedOcclusionStage.hasTargets() ? tracedShares() : TracedShares{};
    sceneUBO.sunDisk.y = frameShares.sun ? 1.0F : 0.0F;
    sceneUBO.sunDisk.z = frameShares.sky ? 1.0F : 0.0F;
    sceneUBO.sunDisk.w = ssaoStage.hasWay() && bentNormalsDrawFrame() ? 1.0F : 0.0F;
    sceneUBO.debugView.z = reflectionStage.hasTargets() ? reflectionsRoughness() : 0.0F;
    updateDebugLines(image_index);
    prepareParticles(image_index);
    std::memcpy(globalUBOMapped[image_index], &globalUBO, sizeof(VulkanRendererInternals::GlobalUBO));
    std::memcpy(sceneUBOMapped[image_index], &sceneUBO, sizeof(VulkanRendererInternals::SceneUBO));
    skyBox.uploadUniforms(image_index,
      makeSkyUniforms(globalUBO.projection,
        globalUBO.view,
        glm::vec3(sceneUBO.dirLight.direction),
        sceneUBO.dirLight.color,
        sceneUBO.sunDisk.x,
        skyMode,
        skyBox.skyYaw(glm::vec3(sceneUBO.dirLight.direction)),
        sceneUBO.fog));

    if (lightMatricesNeedFullReseed) {
        // After a shadow re-init every image is stale; cascadeData is fresh here, as updateUniforms() already ran.
        for (uint32_t i = 0; i < vulkanSwapChain.getNumberSwapChainImages(); i++) {
            dirShadowMap.uploadLightMatrices(i);
        }
        lightMatricesNeedFullReseed = false;
    } else {
        // Must land in the same image's buffers as the sceneUBO sample matrices.
        dirShadowMap.uploadLightMatrices(image_index);
    }
    punctualShadows.uploadFaceMatrices(image_index);
    return true;
}

void Kataglyphis::VulkanRenderer::updateDebugLines(uint32_t image_index)
{
    using namespace Kataglyphis::VulkanRendererInternals;
    const std::uint8_t sets = frameSettings.renderer.debug_lines;
    const glm::mat4 view_projection = globalUBO.projection * globalUBO.view;
    cullingViewProjection = heldCullingView.ofFrame(sets, view_projection);
    if (sets == 0 || scene == nullptr) {
        debugLinePass.setLines(image_index, {});
        return;
    }
    const AABB scene_bounds = sceneWorldBounds(*scene);
    std::vector<DebugBox> mesh_boxes;
    if (hasLines(sets, DebugLineSet::Boxes)) {
        for (uint32_t m = 0; m < scene->getModelCount(); ++m) {
            const glm::mat4 model = scene->getModelMatrix(m);
            for (uint32_t k = 0; k < scene->getMeshCount(m); ++k) {
                const Mesh *mesh = scene->findMesh(m, k);
                if (mesh == nullptr) { continue; }
                // Culling tests each place of a shared mesh by itself.
                const std::span<const glm::mat4> places = mesh->getInstances().places;
                for (std::size_t place = 0; place < std::max<std::size_t>(places.size(), 1); ++place) {
                    const glm::mat4 placed = places.empty() ? model : model * places[place];
                    const AABB bounds = transformAABB(placed, mesh->getOwnBounds());
                    mesh_boxes.push_back({ bounds.min, bounds.max });
                }
            }
        }
    }
    std::vector<glm::mat4> cascades;
    if (frameSettings.scene.shadows_enabled) {
        for (const CascadeData &cascade : dirShadowMap.getCascadeData()) { cascades.push_back(cascade.viewProjMatrix); }
    }
    // Auto exposure's is the last one the GPU told; a debug view has none.
    const float manual = manualExposureEv(frameSettings.renderer);
    const float picture = frameSettings.renderer.auto_exposure ? output.exposureEv.value_or(manual) : manual;
    debugLinePass.setLines(image_index,
      debugLineEnds(DebugLineFrame{ .sets = sets,
        .viewProjection = view_projection,
        .culling = cullingViewProjection,
        .exposureEv = showsDebugView() ? 0.0F : picture,
        .sceneBox = { scene_bounds.min, scene_bounds.max },
        .meshBoxes = mesh_boxes,
        // The first row is the lights' number.
        .lightRows = std::span<const glm::vec4>(cpuLightRows).subspan(cpuLightRows.empty() ? 0U : 1U),
        .cascades = cascades }));
}

void Kataglyphis::VulkanRenderer::updateUBODescriptorSets()
{
    for (uint32_t i = 0; i < vulkanSwapChain.getNumberSwapChainImages(); i++) {
        sharedRenderDescriptors.writeBuffer(i, globalUBO_BINDING, globalUBOBuffer[i].getBuffer(), sizeof(globalUBO));
        sharedRenderDescriptors.writeBuffer(i, sceneUBO_BINDING, sceneUBOBuffer[i].getBuffer(), sizeof(sceneUBO));
        writeTileLightDescriptorsForImage(i);
    }
}

void Kataglyphis::VulkanRenderer::createTileLightBuffers(uint32_t image_index)
{
    constexpr vk::DeviceSize placeholderBytes = sizeof(uint32_t);
    TileLightBuffers &buffers = tileLightBuffers[image_index];
    const vk::MemoryPropertyFlags hostVisible =
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
    buffers.grid.create(device,
      debug::ObjectName("tile light grid", image_index),
      placeholderBytes,
      vk::BufferUsageFlagBits::eStorageBuffer,
      hostVisible);
    buffers.indices.create(device,
      debug::ObjectName("tile light indices", image_index),
      placeholderBytes,
      vk::BufferUsageFlagBits::eStorageBuffer,
      hostVisible);
    buffers.gridBytes = placeholderBytes;
    buffers.indexBytes = placeholderBytes;
}

void Kataglyphis::VulkanRenderer::writeTileLightDescriptorsForImage(uint32_t image_index)
{
    if (image_index >= tileLightBuffers.size() || image_index >= sharedRenderDescriptors.sets().size()) { return; }
    TileLightBuffers &buffers = tileLightBuffers[image_index];
    sharedRenderDescriptors.writeBuffer(image_index, TILE_LIGHT_GRID_BINDING, buffers.grid.getBuffer(), VK_WHOLE_SIZE);
    sharedRenderDescriptors.writeBuffer(
      image_index, TILE_LIGHT_INDICES_BINDING, buffers.indices.getBuffer(), VK_WHOLE_SIZE);
}

void Kataglyphis::VulkanRenderer::updateTileLights(uint32_t image_index)
{
    sceneUBO.lightTiles = glm::uvec4(0U);
    const bool raster = drawnRenderMode() == 0;
    if (!raster || untiledPunctualLightsForTesting || cpuLightRows.size() <= 1U
        || image_index >= tileLightBuffers.size()) {
        tileLights.clear();
        return;
    }
    const vk::Extent2D extent = sceneExtent();
    const TileLightCounts tiles = tileLights.bin(globalUBO.view,
      globalUBO.projection,
      extent.width,
      extent.height,
      std::span<const glm::vec4>(cpuLightRows).subspan(1));
    if (tiles.tilesX == 0U) { return; }

    // This image's last frame finished at its fence, so its buffers and set may be replaced here.
    TileLightBuffers &buffers = tileLightBuffers[image_index];
    const std::span<const uint32_t> grid = tileLights.grid();
    const std::span<const uint32_t> indices = tileLights.indices();
    const vk::DeviceSize gridBytes = grid.size_bytes();
    const vk::DeviceSize indexBytes = indices.size_bytes();
    const vk::MemoryPropertyFlags hostVisible =
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
    bool grown = false;
    if (gridBytes > buffers.gridBytes) {
        buffers.gridBytes = std::bit_ceil(gridBytes);
        buffers.grid.create(device,
          debug::ObjectName("tile light grid", image_index),
          buffers.gridBytes,
          vk::BufferUsageFlagBits::eStorageBuffer,
          hostVisible);
        grown = true;
    }
    if (indexBytes > buffers.indexBytes) {
        buffers.indexBytes = std::bit_ceil(indexBytes);
        buffers.indices.create(device,
          debug::ObjectName("tile light indices", image_index),
          buffers.indexBytes,
          vk::BufferUsageFlagBits::eStorageBuffer,
          hostVisible);
        grown = true;
    }
    if (grown) { writeTileLightDescriptorsForImage(image_index); }
    void *gridMapped = buffers.grid.getMappedData();
    void *indicesMapped = buffers.indices.getMappedData();
    if (gridMapped == nullptr || indicesMapped == nullptr) { return; }
    if (tileListsBlankedForTesting) {
        std::memset(gridMapped, 0, static_cast<std::size_t>(gridBytes));
    } else {
        std::memcpy(gridMapped, grid.data(), static_cast<std::size_t>(gridBytes));
    }
    std::memcpy(indicesMapped, indices.data(), static_cast<std::size_t>(indexBytes));
    sceneUBO.lightTiles = glm::uvec4(tiles.tilesX, tiles.tilesY, 0U, 0U);
}

std::optional<uint32_t> Kataglyphis::VulkanRenderer::addModel(const std::string &modelPath,
  const glm::mat4 &modelMatrix)
{
    if (!scene || !device) { return std::nullopt; }

    // Synchronous for its golden callers: a drain, the load, then the refresh.
    if (!waitForDeviceIdleOrEndRun("Failed to wait for the device before adding a model!")) { return std::nullopt; }

    const std::optional<uint32_t> index =
      scene->loadAdditionalModel(device, graphics_command_pool.get(), modelPath, modelMatrix);
    if (!index.has_value()) { return std::nullopt; }

    // New geometry needs its BLAS too, or ray and path tracing never see it.
    refreshAfterSceneChange(true);
    return index;
}

void Kataglyphis::VulkanRenderer::updateAllDescriptorSets()
{
    updateUBODescriptorSets();
    updatePostDescriptorSets();
    updateGBufferDescriptorSets();
    updateObjectDescriptionDescriptorSets();
    updateTexturesInSharedRenderDescriptorSet();
    if (sceneTraceable()) { updateRaytracingDescriptorSets(); }
    // Every set was just written whole.
    sceneDescriptorsStale.clear();
    targetDescriptorsStale.clear();
}

void Kataglyphis::VulkanRenderer::cleanUpDescriptorResources()
{
    sharedRenderDescriptors.cleanUp();
    drawTextureLayout.cleanUp();
    emptySetLayout.cleanUp();
    postDescriptors.cleanUp();
    gbufferDescriptors.cleanUp();
}

void Kataglyphis::VulkanRenderer::initDescriptorResources()
{
    createSharedRenderDescriptorResources();
    create_post_descriptor_resources();
    create_gbuffer_descriptor_resources();
}

void Kataglyphis::VulkanRenderer::writeRaytracingDescriptorsForImage(uint32_t image_index)
{
    // The compute passes' top level is each frame's own, bound by bindTraceTopLevel.
    if (device->rayTraversal() == RayTraversal::Hardware) {
        raytracingDescriptors.writeAccelerationStructure(image_index, TLAS_BINDING, asManager.getTLAS());
    }
    raytracingDescriptors.writeImage(
      image_index, OUT_IMAGE_BINDING, sceneColor.getImageView(), vk::ImageLayout::eGeneral);
    // The ray tracer reads no history, so the target it writes, in the layout it writes it in, fills that binding.
    Texture &history = pathTracingAccumulation.getImage() ? pathTracingAccumulation : sceneColor;
    raytracingDescriptors.writeImage(
      image_index, ACCUMULATION_IMAGE_BINDING, history.getImageView(), vk::ImageLayout::eGeneral);
    // Only while a traced mode draws; ensureTracedTargets marks the sets stale once it exists.
    if (tracedDepth.getImage()) {
        raytracingDescriptors.writeImage(
          image_index, TRACED_DEPTH_IMAGE_BINDING, tracedDepth.getImageView(), vk::ImageLayout::eGeneral);
    }
    raytracingDescriptors.writeBuffer(image_index, DENOISE_TRACED_BINDING, denoiseStage.tracedBuffer(), vk::WholeSize);
    // Uploaded once and left read-only, as the drawn sky samples it; a scene to trace exists only after skyBox.init().
    if (Kataglyphis::Texture *cube_map = skyBox.getCubeMapTexture(); cube_map != nullptr) {
        raytracingDescriptors.writeImage(image_index,
          SKYBOX_CUBEMAP_BINDING,
          cube_map->getImageView(),
          vk::ImageLayout::eShaderReadOnlyOptimal,
          cube_map->getSampler());
    }
    if (const vk::ImageView sky_table = computedSky.getTableView()) {
        raytracingDescriptors.writeImage(
          image_index, SKY_VIEW_BINDING, sky_table, vk::ImageLayout::eShaderReadOnlyOptimal);
    }
    if (const vk::ImageView cells = skyCellsTable.getView()) {
        raytracingDescriptors.writeImage(
          image_index, SKY_CELLS_BINDING, cells, vk::ImageLayout::eShaderReadOnlyOptimal);
    }
}

bool Kataglyphis::VulkanRenderer::bindTraceTopLevel(uint32_t image_index)
{
    if (!computeBvh.build(image_index, *scene)) { return false; }
    raytracingDescriptors.writeBuffer(image_index, TRACE_NODES_BINDING, computeBvh.nodes(image_index), vk::WholeSize);
    raytracingDescriptors.writeBuffer(
      image_index, TRACE_INSTANCES_BINDING, computeBvh.instances(image_index), vk::WholeSize);
    return true;
}

std::vector<uint32_t> Kataglyphis::VulkanRenderer::firstInstancesOfMeshes() const
{
    if (device->rayTraversal() == RayTraversal::Hardware) { return asManager.firstInstances(scene); }
    // The parse for the compute pass bakes every copy of a mesh, so each stands at one place.
    std::vector<uint32_t> firsts;
    for (const std::shared_ptr<Kataglyphis::Model> &model : scene->get_model_list()) {
        firsts.insert(firsts.end(),
          model->getMeshCount(),
          model->hasTraceMeshes() ? 0U : Kataglyphis::VulkanRendererInternals::kNoInstance);
    }
    return firsts;
}

bool Kataglyphis::VulkanRenderer::bindSceneEmitters(uint32_t image_index)
{
    using Kataglyphis::VulkanRendererInternals::SceneEmitters;
    const auto &renderer_settings = frameSettings.renderer;
    const bool draws =
      renderer_settings.pathTracingSampleEmitters && SceneEmitters::holds(*scene)
      && !Kataglyphis::VulkanRendererInternals::resolvePathTracingFurnace(renderer_settings.pathTracingFurnace).on;
    const std::vector<uint32_t> firsts = draws ? firstInstancesOfMeshes() : std::vector<uint32_t>{};
    if (!sceneEmitters.build(image_index, *scene, firsts)) { return false; }
    raytracingDescriptors.writeBuffer(
      image_index, EMITTER_PLACES_BINDING, sceneEmitters.placeBuffer(image_index), vk::WholeSize);
    raytracingDescriptors.writeBuffer(
      image_index, EMITTER_OBJECTS_BINDING, sceneEmitters.objectBuffer(image_index), vk::WholeSize);
    raytracingDescriptors.writeBuffer(
      image_index, EMITTER_CELLS_BINDING, sceneEmitters.cellBuffer(image_index), vk::WholeSize);
    return true;
}

bool Kataglyphis::VulkanRenderer::record_commands(uint32_t image_index,
  const Kataglyphis::VulkanRendererInternals::OutputTarget *offscreen)
{
    if (image_index >= command_buffers.size() || image_index >= sharedRenderDescriptors.sets().size()
        || image_index >= postDescriptors.sets().size()) {
        spdlog::error(fmt::format("Command recording index out of range: {}", image_index));
        return false;
    }

    vk::CommandBuffer &commandBuffer = command_buffers[image_index];
    // A bake or a copy an earlier, dropped recording noted must not count when this one is submitted.
    clouds.shadowBakeDropped();
    occlusionCuller.frameDropped();
    particleStage.frameDropped();
    // Every caller has waited for this image's last frame, so its sets are free to rewrite.
    refreshStaleSceneDescriptors(image_index);
    // Nor does any frame in flight walk its top level, which follows the models and the pose of this one.
    if (device->rayTraversal() == RayTraversal::ComputeBvh && raytracingOwnsFrame(image_index)
        && !bindTraceTopLevel(image_index)) {
        spdlog::error("The scene's BVH could not be built, so this frame cannot be traced.");
        return false;
    }
    if (drawnRenderMode() == 2 && raytracingOwnsFrame(image_index) && !bindSceneEmitters(image_index)) {
        spdlog::error("The scene's glowing surfaces have no buffer, so this frame cannot be path traced.");
        return false;
    }

    // Per-pass GPU timing: the query slice must be reset outside any render pass.
    gpuTiming.beginFrame(commandBuffer, image_index);
    // Every label recorded from here on leaves a breadcrumb, so a device loss can name the scope it hit.
    breadcrumbs.beginRecording(commandBuffer, image_index);
    const Kataglyphis::debug::ScopedCmdLabelObserver breadcrumb_trail(&breadcrumbs);

    Texture &swap_chain_image = vulkanSwapChain.getSwapChainImage(image_index);
    const RenderStageFrame frame{
        .commandBuffer = commandBuffer,
        .imageIndex = image_index,
        .sceneExtent = sceneExtent(),
        .outputExtent = offscreen != nullptr ? offscreen->extent : vulkanSwapChain.getSwapChainExtent(),
        .outputImage = offscreen != nullptr ? offscreen->image : swap_chain_image.getImage(),
        .outputImageView = offscreen != nullptr ? offscreen->view : swap_chain_image.getImageView(),
        .outputFormat = outputFormat(),
        .outputLayout = offscreen != nullptr ? offscreen->finalLayout : vk::ImageLayout::ePresentSrcKHR,
        .drawsEditor = offscreen == nullptr || offscreen->drawsEditor,
        .tracingOwnsFrame = raytracingOwnsFrame(image_index),
    };

    // Every pass records through the registry, in RenderStageOrder; the bracket labels and times each one.
    outlinePass.beginFrame();
    renderStages.recordFrame(frame, [&](const RenderStage &stage, bool begin) {
        if (begin && stage.labelColor.has_value()) {
            Kataglyphis::debug::beginCmdLabel(commandBuffer, stage.name.c_str(), *stage.labelColor);
        } else if (begin) {
            // An unlabelled stage such as main still leaves a breadcrumb, so the labels inside it keep their parent.
            breadcrumbs.beginScope(commandBuffer, stage.name);
        }
        if (stage.timedPass.has_value()) { gpuTiming.writeTimestamp(commandBuffer, *stage.timedPass, begin); }
        if (!begin && stage.labelColor.has_value()) {
            Kataglyphis::debug::endCmdLabel(commandBuffer);
        } else if (!begin) {
            breadcrumbs.endScope(commandBuffer);
        }
    });

    // The captures are the tests' and the tools' frames on screen; the shot copies its own target.
    if (offscreen != nullptr) {
        gpuTiming.endFrame(image_index);
        breadcrumbs.endRecording();
        return true;
    }

    // Capture copies from the ePresentSrcKHR image and restores that layout before the present.
    if (frameCapture.isArmed()) {
        frameCapture.record(device, commandBuffer, vulkanSwapChain, image_index, device_lost_detected);
    }
    // The scene radiance post just read, still RGBA16F: a value past fp16's range shows here, not in the 8-bit frame.
    for (FrameCapture *const capture : { &hdrCapture, &hdrSave }) {
        if (!capture->isArmed()) { continue; }
        capture->recordImage(device,
          commandBuffer,
          picture().getImage(),
          pictureExtent(),
          Kataglyphis::VulkanRendererInternals::Rasterizer::OFFSCREEN_FORMAT,
          vk::ImageLayout::eShaderReadOnlyOptimal,
          vk::PipelineStageFlagBits2::eFragmentShader,
          device_lost_detected);
    }
    // The glow post just added, still RGBA16F; without a bloom pass this frame it is the last one's, or black.
    if (bloomCapture.isArmed()) {
        bloomCapture.recordImage(device,
          commandBuffer,
          bloomStage.getOutput().getImage(),
          bloomStage.getExtent(),
          Kataglyphis::VulkanRendererInternals::BloomStage::kFormat,
          vk::ImageLayout::eShaderReadOnlyOptimal,
          vk::PipelineStageFlagBits2::eFragmentShader,
          device_lost_detected);
    }

    gpuTiming.endFrame(image_index);
    breadcrumbs.endRecording();

    return true;
}

void Kataglyphis::VulkanRenderer::endRunOnVulkanError(const char *message, vk::Result errorCode)
{
    spdlog::error(fmt::format("{} (vk::Result={})", message, static_cast<int>(errorCode)));
    fatal_frame_error = true;
    if (errorCode == vk::Result::eErrorDeviceLost) {
        device_lost_detected = true;
        reportDeviceLossOnce();
    }
    if (window != nullptr && window->get_window() != nullptr) {
        closed_window = closed_window || glfwWindowShouldClose(window->get_window()) == GLFW_FALSE;
        glfwSetWindowShouldClose(window->get_window(), GLFW_TRUE);
    }
}

void Kataglyphis::VulkanRenderer::reportDeviceLossOnce()
{
    if (!device_lost_detected || device_loss_reported) { return; }
    device_loss_reported = true;
    for (const std::string &line : breadcrumbs.reportDeviceLoss(device_loss_simulated)) { spdlog::error(line); }
}

void Kataglyphis::VulkanRenderer::recordShadowStage(const RenderStageFrame &frame)
{
    const std::array<vk::DescriptorSet, 1> rasterizer_descriptor_sets = {
        sharedRenderDescriptors.sets()[frame.imageIndex]
    };
    vk::CommandBuffer commandBuffer = frame.commandBuffer;
    dirShadowMap.recordCommands(commandBuffer,
      frame.imageIndex,
      scene,
      rasterizer_descriptor_sets,
      frameSettings.renderer.frustum_culling_enabled);
    output.visibility.shadow_casters_drawn = dirShadowMap.getCastersDrawn();
    output.visibility.shadow_casters_total = dirShadowMap.getCastersConsidered();
}

void Kataglyphis::VulkanRenderer::recordPunctualShadowStage(const RenderStageFrame &frame)
{
    punctualShadows.recordCommands(frame.commandBuffer,
      frame.imageIndex,
      scene,
      sharedRenderDescriptors.sets()[frame.imageIndex],
      frameSettings.renderer.frustum_culling_enabled);
}

auto Kataglyphis::VulkanRenderer::cameraFrustum() const -> std::optional<FrustumPlanes>
{
    // From globalUBO, like the shaders; the shadow pass must not use it, as off-screen geometry casts into view.
    if (!frameSettings.renderer.frustum_culling_enabled) { return std::nullopt; }
    return extractFrustumPlanes(cullingViewProjection);
}

auto Kataglyphis::VulkanRenderer::levelView() const -> std::optional<Kataglyphis::VulkanRendererInternals::LodView>
{
    if (!frameSettings.renderer.lod_enabled) { return std::nullopt; }
    return Kataglyphis::VulkanRendererInternals::lodView(
      glm::vec3(sceneUBO.cam_pos), globalUBO.projection, sceneExtent().height);
}

void Kataglyphis::VulkanRenderer::recordMainStage(const RenderStageFrame &frame)
{
    const GUISceneSharedVars &sceneSettings = frameSettings.scene;
    vk::CommandBuffer commandBuffer = frame.commandBuffer;
    const uint32_t image_index = frame.imageIndex;
    const std::array<vk::DescriptorSet, 1> rasterizer_descriptor_sets = { sharedRenderDescriptors.sets()[image_index] };

    const std::optional<FrustumPlanes> camera_frustum = cameraFrustum();

    if (!frame.tracingOwnsFrame) {
        recordRasterPass(commandBuffer, image_index, rasterizer_descriptor_sets, camera_frustum);
    } else {
        output.visibility.meshes_drawn = 0;
        output.visibility.meshes_total = 0;
        output.visibility.occlusion_drawn = 0;
        output.visibility.occlusion_considered = 0;
        output.visibility.prepass_drawn = 0;
        output.visibility.mesh_draw_calls = 0;
        output.visibility.mesh_triangles = 0;
    }

    recordRaytracingOrPathTracing(commandBuffer, image_index, sceneSettings.clouds_enabled);
}

void Kataglyphis::VulkanRenderer::recordSkyBakeStage(const RenderStageFrame &frame)
{
    if (skyBakeDue()) {
        computedSky.recordUpload(frame.commandBuffer, frame.imageIndex);
        ambientMaps.recordComputedSkyBake(frame.commandBuffer, computedSky.getTableView());
    }
    if (skyCells.uploadDue()) { skyCellsTable.recordUpload(frame.commandBuffer, frame.imageIndex, skyCells.cells()); }
}

// Before the main stage, whose lit passes read the map; both barriers name every pass that samples it.
void Kataglyphis::VulkanRenderer::recordCloudShadowStage(const RenderStageFrame &frame)
{
    vk::CommandBuffer commandBuffer = frame.commandBuffer;
    const std::array<vk::DescriptorSet, 1> shared_descriptor_sets = {
        sharedRenderDescriptors.sets()[frame.imageIndex]
    };
    const vk::Image shadow_map = clouds.getCloudShadowTexture()->getImage();
    // The raster passes read it in fragments, the path tracer in compute, the ray tracer in its closest hits.
    vk::PipelineStageFlags2 readers =
      vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader;
    readers |= device->tracingStages();

    // Cross-frame WAR on the single map, which an earlier frame's lighting sampled.
    recordGeneralImageBarrier(commandBuffer,
      shadow_map,
      readers,
      vk::PipelineStageFlagBits2::eComputeShader,
      vk::AccessFlagBits2::eNone,
      vk::AccessFlagBits2::eShaderStorageWrite);

    clouds.recordShadowBakeCommands(commandBuffer, shared_descriptor_sets, Kataglyphis::makeCloudShadowKey(sceneUBO));

    // This frame's lighting samples the bake; nothing else orders the compute write before it.
    recordGeneralImageBarrier(commandBuffer,
      shadow_map,
      vk::PipelineStageFlagBits2::eComputeShader,
      readers,
      vk::AccessFlagBits2::eShaderStorageWrite,
      vk::AccessFlagBits2::eShaderSampledRead);
}

// Before the main stage: both barriers name every pass that samples the volume.
void Kataglyphis::VulkanRenderer::recordFogStage(const RenderStageFrame &frame)
{
    const vk::Image volume = fogStage.boundVolume().getImage();
    // The raster passes and the sky read it in fragments, the particles in vertices, the ray tracer where its rays start.
    vk::PipelineStageFlags2 readers =
      vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eVertexShader;
    if (tracesRays()) { readers |= device->tracingStages(); }

    // Cross-frame WAR on the single volume, which an earlier frame's passes sampled.
    recordGeneralImageBarrier(frame.commandBuffer,
      volume,
      readers,
      vk::PipelineStageFlagBits2::eComputeShader,
      vk::AccessFlagBits2::eNone,
      vk::AccessFlagBits2::eShaderStorageWrite);

    fogStage.recordCommands(frame.commandBuffer, sharedRenderDescriptors.sets()[frame.imageIndex]);

    recordGeneralImageBarrier(frame.commandBuffer,
      volume,
      vk::PipelineStageFlagBits2::eComputeShader,
      readers,
      vk::AccessFlagBits2::eShaderStorageWrite,
      vk::AccessFlagBits2::eShaderSampledRead);
}

// After the main stage: the march stops at the depth it just wrote.
void Kataglyphis::VulkanRenderer::recordCloudsStage(const RenderStageFrame &frame)
{
    vk::CommandBuffer commandBuffer = frame.commandBuffer;
    const std::array<vk::DescriptorSet, 1> rasterizer_descriptor_sets = {
        sharedRenderDescriptors.sets()[frame.imageIndex]
    };

    const bool half_resolution = frameSettings.scene.cloud_half_resolution;
    // Cross-frame WAR on the march's single target: post reads the full one, the upsample the half one.
    recordGeneralImageBarrier(commandBuffer,
      half_resolution ? clouds.getCloudHalfTexture()->getImage() : clouds.getCloudOutputTexture()->getImage(),
      half_resolution ? vk::PipelineStageFlagBits2::eComputeShader : vk::PipelineStageFlagBits2::eFragmentShader,
      vk::PipelineStageFlagBits2::eComputeShader,
      vk::AccessFlagBits2::eNone,
      vk::AccessFlagBits2::eShaderStorageWrite);

    // A raster depth buffer reaches this read through its pass's closing barrier; traced depth does not.
    if (frame.tracingOwnsFrame) {
        recordGeneralImageBarrier(commandBuffer,
          tracedDepth.getImage(),
          device->tracingStages(),
          vk::PipelineStageFlagBits2::eComputeShader,
          vk::AccessFlagBits2::eShaderStorageWrite,
          vk::AccessFlagBits2::eShaderSampledRead);
    }

    clouds.recordComputeCommands(commandBuffer, rasterizer_descriptor_sets, frame.imageIndex, drawnSceneDepth());

    if (half_resolution) {
        // The upsample stage reads the half march next.
        recordGeneralImageBarrier(commandBuffer,
          clouds.getCloudHalfTexture()->getImage(),
          vk::PipelineStageFlagBits2::eComputeShader,
          vk::PipelineStageFlagBits2::eComputeShader,
          vk::AccessFlagBits2::eShaderStorageWrite,
          vk::AccessFlagBits2::eShaderSampledRead);
        return;
    }
    // The post pass samples the clouds; nothing else orders this compute write before it.
    recordGeneralImageBarrier(commandBuffer,
      clouds.getCloudOutputTexture()->getImage(),
      vk::PipelineStageFlagBits2::eComputeShader,
      vk::PipelineStageFlagBits2::eFragmentShader,
      vk::AccessFlagBits2::eShaderStorageWrite,
      vk::AccessFlagBits2::eShaderSampledRead);
}

// After the half-resolution march: the full-size target post composites, filled by depth.
void Kataglyphis::VulkanRenderer::recordCloudUpsampleStage(const RenderStageFrame &frame)
{
    vk::CommandBuffer commandBuffer = frame.commandBuffer;
    const std::array<vk::DescriptorSet, 1> rasterizer_descriptor_sets = {
        sharedRenderDescriptors.sets()[frame.imageIndex]
    };

    // Cross-frame WAR on the single cloudOutputTexture, which the previous frame's post sampled.
    recordGeneralImageBarrier(commandBuffer,
      clouds.getCloudOutputTexture()->getImage(),
      vk::PipelineStageFlagBits2::eFragmentShader,
      vk::PipelineStageFlagBits2::eComputeShader,
      vk::AccessFlagBits2::eNone,
      vk::AccessFlagBits2::eShaderStorageWrite);

    clouds.recordUpsampleCommands(commandBuffer, rasterizer_descriptor_sets, frame.imageIndex, drawnSceneDepth());

    // The post pass samples the clouds; nothing else orders this compute write before it.
    recordGeneralImageBarrier(commandBuffer,
      clouds.getCloudOutputTexture()->getImage(),
      vk::PipelineStageFlagBits2::eComputeShader,
      vk::PipelineStageFlagBits2::eFragmentShader,
      vk::AccessFlagBits2::eShaderStorageWrite,
      vk::AccessFlagBits2::eShaderSampledRead);
}

bool Kataglyphis::VulkanRenderer::temporalResolvesFrame() const
{ return temporalStage.ready() && temporalResolves(frameSettings.renderer, drawnRenderMode()); }

auto Kataglyphis::VulkanRenderer::temporalScene() const -> Kataglyphis::VulkanRendererInternals::TemporalScene
{
    return Kataglyphis::VulkanRendererInternals::TemporalScene{
        .uniforms = Kataglyphis::VulkanRendererInternals::sceneUniformBytes(sceneUBO),
        .renderMode = drawnRenderMode(),
        .rasterPath = static_cast<int>(frameSettings.renderer.rasterizationMode),
        .samples = static_cast<std::uint32_t>(forwardSamples()),
        .ssaoRadius = frameSsaoRadius(frameSettings.renderer),
        .clouds = frameSettings.scene.clouds_enabled,
        .cloudsAtHalfResolution = frameSettings.scene.cloud_half_resolution,
        .skyMode = skyMode,
        .skyRevision = computedSky.revision(),
        .debugLines = frameSettings.renderer.debug_lines,
        .levels = frameSettings.renderer.lod_enabled,
        .changes = sceneChanges,
    };
}

auto Kataglyphis::VulkanRenderer::drawnSceneDepth() -> Kataglyphis::Clouds::SceneDepth
{
    const auto sampled = vk::ImageLayout::eShaderReadOnlyOptimal;
    if (drawnRenderMode() != 0) { return { .view = tracedDepth.getImageView(), .layout = vk::ImageLayout::eGeneral }; }
    if (frameSettings.renderer.rasterizationMode
        == Kataglyphis::VulkanRendererInternals::FrontendShared::RasterizationMode::Deferred) {
        return { .view = deferredRasterizer.getDepthBufferImageView(), .layout = sampled };
    }
    // Over SSAO's prepass the forward pass draws over that depth (recordRasterPass) and leaves its own unwritten.
    if (forwardDepthIsPrepass() && rasterizer.hasPrepassDepth()) {
        return { .view = rasterizer.getPrepassDepthImageView(), .layout = sampled };
    }
    return {
        .view = rasterizer.getDepthImageView(), .layout = sampled, .spread = rasterizer.getDepthSpreadImageView()
    };
}

void Kataglyphis::VulkanRenderer::recordTemporalStage(const RenderStageFrame &frame)
{
    vk::CommandBuffer commandBuffer = frame.commandBuffer;
    // A raster depth buffer reaches this read through its pass's closing barrier; traced depth does not.
    if (frame.tracingOwnsFrame) {
        recordGeneralImageBarrier(commandBuffer,
          tracedDepth.getImage(),
          device->tracingStages(),
          vk::PipelineStageFlagBits2::eFragmentShader,
          vk::AccessFlagBits2::eShaderStorageWrite,
          vk::AccessFlagBits2::eShaderSampledRead);
    }
    const Kataglyphis::Clouds::SceneDepth depth = drawnSceneDepth();
    const auto [cloud_view, cloud_layout] = cloudBinding();
    const std::optional<FrustumPlanes> camera_frustum = cameraFrustum();
    const auto lod = levelView();
    temporalStage.recordCommands(commandBuffer,
      frame.imageIndex,
      Kataglyphis::VulkanRendererInternals::TemporalPictures{ .sceneView = sceneColor.getImageView(),
        .sceneExtent = sceneExtent(),
        .samplesView = temporalReadsSamples() ? rasterizer.getColorSamplesImageView() : vk::ImageView{},
        .resolved = picture().getImage(),
        .depthView = depth.view,
        .depthLayout = depth.layout,
        .cloudView = cloud_view,
        .cloudLayout = cloud_layout,
        .clouded = frameSettings.scene.clouds_enabled,
        .exposure = exposureStage.exposureBuffer() },
      temporalScene(),
      Kataglyphis::VulkanRendererInternals::TemporalMeshes{ .scene = *scene,
        .frustum = camera_frustum,
        .lod = lod,
        .viewProjection = globalUBO.projection * globalUBO.view,
        .posed = posePending });
}

bool Kataglyphis::VulkanRenderer::particlesDrawFrame() const
{ return frameSettings.particles.count > 0 && !showsDebugView(); }

void Kataglyphis::VulkanRenderer::prepareParticles(uint32_t image_index)
{
    const vk::Extent2D picture_extent = pictureExtent();
    const vk::Extent2D depth_extent = sceneExtent();
    particleStage.prepare(image_index,
      frameSettings.particles,
      Kataglyphis::VulkanRendererInternals::ParticleView{ .view = globalUBO.view,
        .lens = steadyProjection,
        .depthLens = globalUBO.projection,
        .picture = { picture_extent.width, picture_extent.height },
        .depth = { depth_extent.width, depth_extent.height },
        .fog = sceneUBO.fog },
      targetRetireSink());
}

void Kataglyphis::VulkanRenderer::recordParticleStage(const RenderStageFrame &frame)
{
    // A raster depth buffer reaches this read through its pass's closing barrier; traced depth does not.
    if (frame.tracingOwnsFrame) {
        recordGeneralImageBarrier(frame.commandBuffer,
          tracedDepth.getImage(),
          device->tracingStages(),
          vk::PipelineStageFlagBits2::eFragmentShader,
          vk::AccessFlagBits2::eShaderStorageWrite,
          vk::AccessFlagBits2::eShaderSampledRead);
    }
    const Kataglyphis::Clouds::SceneDepth depth = drawnSceneDepth();
    Kataglyphis::Texture &fog = fogStage.boundVolume();
    particleStage.recordCommands(frame.commandBuffer,
      frame.imageIndex,
      Kataglyphis::VulkanRendererInternals::ParticlePictures{ .picture = picture().getImage(),
        .pictureView = picture().getImageView(),
        .extent = pictureExtent(),
        .depthView = depth.view,
        .depthLayout = depth.layout,
        .fogView = fog.getImageView(),
        .fogSampler = fog.getSampler() });
}

bool Kataglyphis::VulkanRenderer::fxaaFiltersFrame(const RenderStageFrame &frame) const
{
    // The mean has smooth edges already; FXAA would only blur it.
    return !temporalResolvesFrame()
           && Kataglyphis::VulkanRendererInternals::FrontendShared::fxaaFilters(
             frameSettings.renderer.fxaaMode, frame.tracingOwnsFrame, fxaaStage.ready());
}

auto Kataglyphis::VulkanRenderer::tonemapTarget(const RenderStageFrame &frame) const
  -> Kataglyphis::VulkanRendererInternals::OutputTarget
{
    return frame.outputFormat == kHdrSurfaceFormat ? hdrPresentStage.sceneTarget()
                                                   : outputTargetOf(frame, outlinePass.line());
}

bool Kataglyphis::VulkanRenderer::outlineDrawsFrame(const RenderStageFrame &frame) const
{ return frame.drawsEditor && frameSettings.renderer.editor_scale > 0.0F && scene->pickedPart().has_value(); }

void Kataglyphis::VulkanRenderer::recordOutlineStage(const RenderStageFrame &frame)
{
    using namespace Kataglyphis::VulkanRendererInternals;
    const std::optional<PickedPart> picked = scene->pickedPart();
    Mesh *mesh = picked.has_value() ? scene->findMesh(0, picked->part) : nullptr;
    if (mesh == nullptr) { return; }
    // The steady lens: the temporal stage's jitter would shake the line.
    const glm::mat4 view_projection = steadyProjection * globalUBO.view;
    const float width = outlineWidth(frameSettings.renderer.editor_scale);
    const vk::Rect2D pixels = outlinePixels(picked->corners, view_projection, frame.outputExtent, width);
    if (pixels.extent.width == 0 || pixels.extent.height == 0) { return; }
    const std::array<vk::DescriptorSet, 1> material_sets = { sharedRenderDescriptors.sets()[frame.imageIndex] };
    constexpr ImVec4 kLine = Kataglyphis::Frontend::studio_palette::kAccent;
    outlinePass.recordSilhouette(frame.commandBuffer,
      frame.imageIndex,
      material_sets,
      OutlinePass::Part{ .mesh = mesh,
        // The first model's meshes come first in the object descriptions.
        .objectIndex = picked->part,
        .place = scene->pickedPlace(),
        .viewProjection = view_projection,
        // The tracers hold no simplified level.
        .lod = frame.tracingOwnsFrame ? std::nullopt : levelView(),
        .pixels = pixels,
        .width = width,
        .color = glm::vec4(kLine.x, kLine.y, kLine.z, kLine.w) },
      frame.outputExtent);
}

// No swapchain barrier before it: PostStage takes the image from the acquire, or renders into FXAA's intermediate.
void Kataglyphis::VulkanRenderer::recordPostStage(const RenderStageFrame &frame)
{
    const std::array<vk::DescriptorSet, 1> post_descriptor_sets = { postDescriptors.sets()[frame.imageIndex] };
    vk::CommandBuffer commandBuffer = frame.commandBuffer;
    const bool fxaa_filters = fxaaFiltersFrame(frame);
    const auto &display = frameSettings.renderer;
    const Kataglyphis::VulkanRendererInternals::PostFrameSettings post_settings{
        // The temporal stage's picture holds them already.
        .cloudsEnabled = frameSettings.scene.clouds_enabled && !temporalResolvesFrame(),
        .bloomStrength = frameBloomStrength(frameSettings.renderer),
        .sceneScaled = pictureExtent() != frame.outputExtent,
        .tonemapper = static_cast<uint32_t>(frameSettings.renderer.tonemapper),
        .dither = frameSettings.renderer.dither,
        .plain = showsDebugView(),
        .tableSize = colorTableSize,
        .tableStrength = frameTableStrength(frameSettings.renderer),
        .peak =
          frame.outputFormat == kHdrSurfaceFormat
            ? Kataglyphis::VulkanRendererInternals::hdrShown(display.hdr_paper_white, display.hdr_peak).peakOverWhite
            : 0.0F,
    };
    postStage.recordCommands(commandBuffer,
      tonemapTarget(frame),
      post_descriptor_sets,
      post_settings,
      fxaa_filters ? &fxaaStage.getIntermediate() : nullptr);
}

void Kataglyphis::VulkanRenderer::handleScreenshotRequest(
  const Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars &rendererSettings)
{
    if (!rendererSettings.screenshot_requested) { return; }
    if (!isCapturableSwapchainFormat(vulkanSwapChain.getSdrFormat())) {
        spdlog::warn("No screenshot: the output's format is not an 8-bit one a PNG holds.");
        return;
    }
    screenshotQueued = true;
}

void Kataglyphis::VulkanRenderer::renderScreenshot()
{
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> pixels = renderShot(vulkanSwapChain.getSdrFormat(), width, height);
    if (!pixels.empty()) { screenshotWriter.write(screenshotDirectory, std::move(pixels), width, height); }
}

std::vector<uint8_t>
  Kataglyphis::VulkanRenderer::renderShotForTesting(bool hdr, uint32_t &outWidth, uint32_t &outHeight)
{ return renderShot(hdr ? kHdrSurfaceFormat : editorFormat(), outWidth, outHeight); }

std::vector<uint8_t> Kataglyphis::VulkanRenderer::renderShot(vk::Format format, uint32_t &outWidth, uint32_t &outHeight)
{
    if (device_lost_detected || fatal_frame_error || command_buffers.empty()) {
        spdlog::warn("No screenshot: the frame it was asked in failed.");
        return {};
    }
    const int mode = drawnRenderMode();
    const Shot shot = shotOf(temporalResolves(frameSettings.renderer, mode),
      mode == 2 ? pathTracingAccumulatedSamples : 0,
      static_cast<std::uint32_t>(std::max(frameSettings.renderer.pathTracingSamplesPerPixel, 1)));
    if (shot.frames == 0) { return {}; }// The bridge failed, and logged why.
    // The shot resizes the scene targets the frames in flight read.
    if (!waitForDeviceIdleOrEndRun("Failed to wait for the device before a screenshot!")) { return {}; }
    const vk::Extent2D shot_extent{ shot.width, shot.height };
    Texture target;
    Kataglyphis::VulkanRendererInternals::createColorAttachment(target,
      device,
      shot_extent,
      format,
      vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc,
      "screenshot");

    // The screen's frame feedback and running means, which the shot's passes must leave as they are.
    const RendererFeedback screen_feedback = output;
    Kataglyphis::VulkanRendererInternals::TemporalStage::Mean screen_mean = temporalStage.takeMean();
    Kataglyphis::VulkanRendererInternals::DenoiseStage::Pictures screen_denoised = denoiseStage.takePictures();
    Kataglyphis::VulkanRendererInternals::TracedOcclusionStage::Pictures screen_shares =
      tracedOcclusionStage.takePictures();
    Texture screen_history = std::move(pathTracingAccumulation);
    const uint64_t screen_samples = pathTracingAccumulatedSamples;
    const auto screen_history_key = pathTracingLastHistory;

    screenshotOutputExtent = shot_extent;
    screenshotOutputFormat = format;
    bool rendered = resizeStagesToOutput();
    ensureDenoiseTargets();
    ensureTracedOcclusionTargets();
    rendered = ensureTemporalTargets() && rendered;
    rendered = ensurePictureTarget() && rendered;
    // The first frames' shares are noise that the ones after them steady.
    const std::uint32_t frames = tracedShares().any() ? std::max(shot.frames, kTracedOcclusionShotFrames) : shot.frames;
    // Rust's full_frame_camera: no dock covers an offscreen shot, so the projection is not centred on the free rect.
    RenderSettings shot_settings = frameSettings;
    shot_settings.renderer.scene_viewport = Kataglyphis::VulkanRendererInternals::FrontendShared::SceneViewport{};
    for (std::uint32_t frame = 1; rendered && frame <= frames; ++frame) {
        updateUniforms(scene, camera, shot_settings);
        rendered = submitScreenshot(target, frame == frames);
    }
    // The one wait the shot adds to its frame: its own readback.
    std::vector<uint8_t> pixels{};
    if (rendered) { pixels = screenshotCapture.take(device, device_lost_detected, outWidth, outHeight); }
    if (pixels.empty()) { spdlog::error("The screenshot did not render; nothing was saved."); }

    screenshotOutputExtent.reset();
    // The shot's, whose last frame was waited for.
    std::ignore = temporalStage.takeMean();
    denoiseStage.givePictures(std::move(screen_denoised));
    tracedOcclusionStage.givePictures(std::move(screen_shares));
    pathTracingAccumulation.cleanUp();
    pathTracingAccumulation = std::move(screen_history);
    keepPathTracingHistory = static_cast<bool>(pathTracingAccumulation.getImage());
    // A failure has ended the run already.
    std::ignore = resizeStagesToOutput();
    keepPathTracingHistory = false;
    temporalStage.giveMean(std::move(screen_mean));
    pathTracingAccumulatedSamples = screen_samples;
    pathTracingLastHistory = screen_history_key;
    updateUniforms(scene, camera, frameSettings);
    output = screen_feedback;
    target.cleanUp();
    return pixels;
}

bool Kataglyphis::VulkanRenderer::submitScreenshot(Texture &target, bool keep)
{
    // Every slot is idle after the drain; the next frame on it rewrites what the shot wrote.
    constexpr uint32_t image_index = 0;
    vk::CommandBuffer commandBuffer = command_buffers[image_index];
    vk::CommandBufferBeginInfo begin_info{};
    begin_info.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
    if (Kataglyphis::resetCommandBuffer(commandBuffer) != vk::Result::eSuccess
        || commandBuffer.begin(&begin_info) != vk::Result::eSuccess) {
        return false;
    }
    const Kataglyphis::VulkanRendererInternals::OutputTarget shot{ .image = target.getImage(),
        .view = target.getImageView(),
        .extent = outputExtent(),
        .format = outputFormat(),
        .finalLayout = vk::ImageLayout::eTransferSrcOptimal,
        .drawsEditor = false };
    const bool recorded = update_uniform_buffers(image_index) && record_commands(image_index, &shot);
    if (recorded && keep) {
        screenshotCapture.recordOutput(
          device, commandBuffer, shot.image, shot.extent, shot.format, shot.finalLayout, device_lost_detected);
    }
    // The shot's queries never reach the profiler, which reads this slot again after the next frame on it.
    gpuTiming.clearPassRecordedMask(image_index);
    if (Kataglyphis::endCommandBuffer(commandBuffer) != vk::Result::eSuccess || !recorded) {
        screenshotCapture.abandonUnsubmitted();
        return false;
    }

    vk::UniqueFence fence = vkCheck(
      device->getLogicalDevice().createFenceUnique(vk::FenceCreateInfo{}), "Failed to create the screenshot's fence!");
    const vk::CommandBufferSubmitInfo command_buffer_info{ commandBuffer };
    vk::SubmitInfo2 submit_info{};
    submit_info.commandBufferInfoCount = 1;
    submit_info.pCommandBufferInfos = &command_buffer_info;
    if (const vk::Result submitted = device->getGraphicsQueue().submit2(1, &submit_info, fence.get());
      submitted != vk::Result::eSuccess) {
        screenshotCapture.abandonUnsubmitted();
        endRunOnVulkanError("Failed to submit the screenshot!", submitted);
        return false;
    }
    breadcrumbs.markSubmitted(image_index);
    clouds.shadowBakeSubmitted();
    occlusionCuller.frameSubmitted();
    particleStage.frameSubmitted();
    occlusionCuller.forgetCounts(image_index);
    // The shot's next frame records into the same command buffer, and the kept one's copy is read right after.
    const vk::Result waited =
      device->getLogicalDevice().waitForFences(1, &fence.get(), VK_TRUE, std::numeric_limits<uint64_t>::max());
    if (waited != vk::Result::eSuccess) {
        screenshotCapture.abandonUnsubmitted();
        endRunOnVulkanError("Failed to wait for a screenshot's frame!", waited);
        return false;
    }
    if (keep) {
        screenshotCapture.bindSubmitFence(fence.get());
        screenshotCapture.fenceWaited(fence.get());
    }
    return true;
}

void Kataglyphis::VulkanRenderer::abandonUnsubmittedCaptures()
{
    frameCapture.abandonUnsubmitted();
    hdrCapture.abandonUnsubmitted();
    // A dropped frame must not swallow the click.
    if (hdrSave.abandonUnsubmitted()) { hdrSave.request(); }
    bloomCapture.abandonUnsubmitted();
}

void Kataglyphis::VulkanRenderer::writeHdrSave()
{
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> texels = hdrSave.take(device, device_lost_detected, width, height);
    reportDeviceLossOnce();
    if (texels.empty()) {
        spdlog::error("The scene's light was not read back; no .hdr file was saved.");
        return;
    }
    screenshotWriter.writeHdr(screenshotDirectory, std::move(texels), width, height);
}

void Kataglyphis::VulkanRenderer::waitForScreenshots() { screenshotWriter.wait(); }

void Kataglyphis::VulkanRenderer::handleDroppedFiles()
{
    if (window == nullptr) { return; }
    // The last model of a drop wins, as one open after another does in Rust's viewer.
    std::optional<std::string> model;
    std::optional<std::string> refused;
    for (const std::filesystem::path &dropped : window->take_dropped_paths()) {
        std::optional<std::string> library = sceneConfig::libraryPathFor(dropped);
        if (!library.has_value()) {
            spdlog::warn("Ignoring the dropped {}: the system code page cannot name it.",
              Kataglyphis::Shared::utf8PathText(dropped));
            refused = loadFailedText(dropped, "the system code page cannot name it");
        } else if (!Kataglyphis::isSupportedModelPath(*library)) {
            spdlog::warn("Ignoring the dropped {}: not a .gltf, .glb or .obj file.", *library);
            refused = loadFailedText(*library, "not a .gltf, .glb or .obj file");
        } else {
            model = std::move(library);
        }
    }
    if (model.has_value()) {
        beginModelReplace(std::move(*model));
    } else if (refused.has_value()) {
        // Rust opens every drop, so one that is no model fails as a load does and says so.
        setNotice(std::move(*refused), NoticeKind::Error);
    }
}

void Kataglyphis::VulkanRenderer::recordRasterPass(vk::CommandBuffer &commandBuffer,
  uint32_t image_index,
  std::span<const vk::DescriptorSet> rasterizer_descriptor_sets,
  const std::optional<FrustumPlanes> &camera_frustum)
{
    using Kataglyphis::VulkanRendererInternals::FrontendShared::GpuTimedPass;
    const auto raster_mode = frameSettings.renderer.rasterizationMode;
    if (!rasterPathTargetsMatch()) {
        spdlog::error("recordRasterPass: the drawn raster path's targets are missing; drawing nothing.");
        return;
    }
    const bool wireframe =
      frameSettings.renderer.debug_view == Kataglyphis::VulkanRendererInternals::DebugView::Wireframe;
    // One for every pass below: the prepass, the faces and the edges over them must be of the same triangles.
    const auto lod = levelView();
    // Inside either path's pass with its depth attached, so Forward and DeferredLighting time it as Rust's do.
    const auto draw_sky = [&](vk::CommandBuffer passes) {
        // A debug view has no sky; the wireframe's edges go over the faces in its place.
        if (wireframe) {
            wireframePass.recordCommands(
              passes, *scene, rasterizer_descriptor_sets, camera_frustum, lod, rasterizer.getSamples());
        } else if (!showsDebugView()) {
            skyBox.recordRasterDraw(passes, image_index, rasterizer.getSamples());
        }
    };
    const auto draw_lines = [&](vk::CommandBuffer passes) {
        debugLinePass.recordCommands(passes, image_index, rasterizer.getSamples());
    };

    Kataglyphis::VulkanRendererInternals::OcclusionCuller *const culler =
      occlusionCullingRuns()
          && occlusionCuller.beginFrame(
            commandBuffer, image_index, *scene, globalUBO.projection * globalUBO.view, camera_frustum, lod)
        ? &occlusionCuller
        : nullptr;

    // Every opaque draw's set names the picture, so it is readable before the first of them.
    sceneBehindStage.beginFrame(commandBuffer, image_index);
    Kataglyphis::VulkanRendererInternals::SceneBehindStage *const behind =
      glassIsDrawnLast() && sceneBehindStage.hasTargets() ? &sceneBehindStage : nullptr;
    rasterizer.setSceneBehind(behind);
    deferredRasterizer.setSceneBehind(behind);

    // SSAO scales the ambient light and contact shadows the sun's, so both read a depth before the pass that lights.
    const bool ssao = ssaoDrawsFrame();
    const glm::vec4 sun_in_view(
      glm::normalize(glm::mat3(globalUBO.view) * -glm::vec3(sceneUBO.dirLight.direction)), contactReach());
    const bool forward =
      raster_mode == Kataglyphis::VulkanRendererInternals::FrontendShared::RasterizationMode::Forward;
    const auto record_ssao = [&](vk::CommandBuffer passes) {
        Kataglyphis::debug::ScopedCmdLabel const label(passes, "ssao", { 0.50F, 0.50F, 0.55F, 1.0F });
        gpuTiming.writeTimestamp(passes, GpuTimedPass::Ssao, true);
        if (forward) {
            rasterizer.recordDepthPrepass(passes, scene, rasterizer_descriptor_sets, camera_frustum, lod, culler);
        }
        ssaoStage.recordCommands(passes,
          image_index,
          forward ? rasterizer.getPrepassDepthImageView() : deferredRasterizer.getDepthBufferImageView(),
          globalUBO.projection,
          frameSsaoRadius(frameSettings.renderer),
          sun_in_view);
        gpuTiming.writeTimestamp(passes, GpuTimedPass::Ssao, false);
    };

    if (forward) {
        if (ssao) { record_ssao(commandBuffer); }
        Kataglyphis::debug::ScopedCmdLabel const label(commandBuffer, "forward", { 0.20F, 0.60F, 1.00F, 1.0F });
        gpuTiming.writeTimestamp(commandBuffer, GpuTimedPass::Forward, true);
        rasterizer.recordCommands(commandBuffer,
          image_index,
          sceneColor,
          scene,
          rasterizer_descriptor_sets,
          glm::vec3(sceneUBO.cam_pos),
          camera_frustum,
          lod,
          draw_sky,
          ssao && forwardDepthIsPrepass(),
          culler,
          frameSettings.scene.clouds_enabled || temporalResolvesFrame() || particlesDrawFrame(),
          wireframe,
          temporalReadsSamples(),
          draw_lines);
        gpuTiming.writeTimestamp(commandBuffer, GpuTimedPass::Forward, false);
    } else {
        Kataglyphis::debug::ScopedCmdLabel const label(commandBuffer, "deferred", { 0.20F, 0.40F, 0.80F, 1.0F });
        const std::array<vk::DescriptorSet, 2> deferred_sets = { sharedRenderDescriptors.sets()[image_index],
            gbufferDescriptors.sets()[image_index] };
        // Before the pass that binds the set; it names whichever shares this frame's lighting reads.
        gbufferDescriptors.writeBuffer(
          image_index, GBUFFER_OCCLUSION_BINDING, tracedOcclusionStage.sharesBuffer(), vk::WholeSize);
        // Empty without reflections, as the uniforms tell the shader too.
        std::function<void(vk::CommandBuffer)> mirror_lit;
        if (sceneUBO.debugView.z > 0.0F) {
            mirror_lit = [&](vk::CommandBuffer passes) {
                Kataglyphis::debug::ScopedCmdLabel const mirrors(passes, "reflections", { 0.35F, 0.70F, 0.75F, 1.0F });
                gpuTiming.writeTimestamp(passes, GpuTimedPass::Reflections, true);
                reflectionStage.recordCommands(
                  passes, image_index, deferred_sets, deferredRasterizer.getDepthBufferImageView(), sceneColor);
                gpuTiming.writeTimestamp(passes, GpuTimedPass::Reflections, false);
            };
        }
        gpuTiming.writeTimestamp(commandBuffer, GpuTimedPass::GBuffer, true);
        deferredRasterizer.recordCommands(
          commandBuffer,
          sceneColor,
          scene,
          deferred_sets,
          glm::vec3(sceneUBO.cam_pos),
          camera_frustum,
          lod,
          [this](vk::CommandBuffer passes) { gpuTiming.writeTimestamp(passes, GpuTimedPass::GBuffer, false); },
          draw_sky,
          [&](vk::CommandBuffer passes) {
              if (frameShares.any()) { recordTracedOcclusion(passes, image_index); }
              if (ssao) { record_ssao(passes); }
              gpuTiming.writeTimestamp(passes, GpuTimedPass::DeferredLighting, true);
          },
          culler,
          wireframe,
          draw_lines,
          mirror_lit);
        gpuTiming.writeTimestamp(commandBuffer, GpuTimedPass::DeferredLighting, false);
    }

    // Publish only the path that recorded: the inactive one still holds pre-switch numbers.
    const unsigned int cpu_drawn = forward ? rasterizer.getMeshesDrawn() : deferredRasterizer.getMeshesDrawn();
    const std::uint64_t cpu_triangles =
      forward ? rasterizer.getTrianglesDrawn() : deferredRasterizer.getTrianglesDrawn();
    // The GPU's own count comes a swapchain cycle late; until the first, the last numbers stand.
    if (culler == nullptr || occlusionCounts.has_value()) {
        const auto gpu = culler != nullptr ? *occlusionCounts : Kataglyphis::VulkanRendererInternals::CullCounts{};
        output.visibility.meshes_drawn = cpu_drawn + gpu.drawn + gpu.rest;
        output.visibility.mesh_triangles = cpu_triangles + gpu.triangles;
        output.visibility.occlusion_drawn = gpu.drawn + gpu.rest;
        output.visibility.occlusion_considered = gpu.considered;
        // A multisampled forward pass alone draws the rest.
        output.visibility.prepass_drawn = forward && ssao ? rasterizer.getPrepassMeshesDrawn() + gpu.drawn : 0U;
    }
    output.visibility.meshes_total =
      forward ? rasterizer.getMeshesConsidered() : deferredRasterizer.getMeshesConsidered();
    output.visibility.mesh_draw_calls = forward ? rasterizer.getDrawCalls() : deferredRasterizer.getDrawCalls();
}

void Kataglyphis::VulkanRenderer::recordTracedOcclusion(vk::CommandBuffer commandBuffer, uint32_t image_index)
{
    using Kataglyphis::VulkanRendererInternals::FrontendShared::GpuTimedPass;
    using Kataglyphis::VulkanRendererInternals::TracedOcclusionStage;
    Kataglyphis::debug::ScopedCmdLabel const label(commandBuffer, "traced occlusion", { 0.70F, 0.35F, 0.60F, 1.0F });
    const glm::vec3 towards_sun = glm::normalize(-glm::vec3(sceneUBO.dirLight.direction));
    // The sun's size whether or not the maps' edges are soft: a ray needs no such choice.
    const float sun_radius = frameShares.sun ? sunTanRadius(frameSettings.scene.directional_light_angular_size) : -1.0F;
    gpuTiming.writeTimestamp(commandBuffer, GpuTimedPass::TracedOcclusion, true);
    tracedOcclusionStage.recordCommands(commandBuffer,
      image_index,
      sharedRenderDescriptors.sets()[image_index],
      deferredRasterizer.getDepthBufferImageView(),
      asManager.getTLAS(),
      TracedOcclusionStage::Frame{
        .query = { .sun = glm::vec4(towards_sun, sun_radius),
          .skyReach = frameShares.sky ? frameSsaoRadius(frameSettings.renderer) : 0.0F,
          .sceneChanges = sceneChanges },
        .viewProjection = steadyProjection * globalUBO.view,
        .farthestDepth = sceneUBO.screenOcclusion.y,
        .rays = frameTracedRays(frameSettings.renderer),
      });
    gpuTiming.writeTimestamp(commandBuffer, GpuTimedPass::TracedOcclusion, false);
}

bool Kataglyphis::VulkanRenderer::raytracingOwnsFrame(uint32_t image_index)
{ return image_index < raytracingDescriptors.sets().size() && drawnRenderMode() != 0; }

int Kataglyphis::VulkanRenderer::drawnRenderMode(
  const Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars &rendererSettings) const
{
    // Nothing to trace yet during the async model load, so the raster pass must still run.
    return Kataglyphis::VulkanRendererInternals::FrontendShared::drawnRenderMode(
      rendererSettings.raytracing, rendererSettings.pathTracing, sceneTraceable());
}

void Kataglyphis::VulkanRenderer::recordPoseStage(const RenderStageFrame &frame)
{
    if (posePending) { posePass.recordPose(frame.commandBuffer, frame.imageIndex, *scene); }
    // Only a frame whose rays meet the posed meshes brings their acceleration structures up to date.
    if (tracesScene(frame.tracingOwnsFrame) && !asManager.recordPoseUpdate(frame.commandBuffer, scene)) {
        spdlog::error("The posed meshes' BLAS could not be updated in place; ray and path tracing keep the old pose.");
    }
}

void Kataglyphis::VulkanRenderer::recordRaytracingOrPathTracing(vk::CommandBuffer &commandBuffer,
  uint32_t image_index,
  bool clouds_enabled)
{
    const Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars &rendererSettings =
      frameSettings.renderer;

    // Before the model loads the ray-tracing descriptor sets are unwritten.
    if (!raytracingOwnsFrame(image_index)) { return; }
    const int mode = drawnRenderMode();
    if (!tracedDepth.getImage() || (mode == 2 && !pathTracingAccumulation.getImage())) {
        spdlog::error("recordRaytracingOrPathTracing: the traced targets are missing; tracing nothing.");
        return;
    }

    const std::array<vk::DescriptorSet, 2> raytracing_descriptor_sets = { sharedRenderDescriptors.sets()[image_index],
        raytracingDescriptors.sets()[image_index] };

    // One traced-depth image across frames: the last frame's write and what read it, clouds and mean, come first.
    recordGeneralImageBarrier(commandBuffer,
      tracedDepth.getImage(),
      device->tracingStages() | vk::PipelineStageFlagBits2::eFragmentShader,
      device->tracingStages(),
      vk::AccessFlagBits2::eShaderStorageWrite,
      vk::AccessFlagBits2::eShaderStorageWrite);

    using Kataglyphis::VulkanRendererInternals::FrontendShared::GpuTimedPass;
    if (mode == 1) {
        Kataglyphis::debug::ScopedCmdLabel const label(commandBuffer, "raytracing", { 0.85F, 0.25F, 0.55F, 1.0F });
        gpuTiming.writeTimestamp(commandBuffer, GpuTimedPass::RayTrace, true);
        const Kataglyphis::VulkanRendererInternals::RayTracedSky sky{ .mode = skyMode,
            .yaw = skyBox.skyYaw(glm::vec3(sceneUBO.dirLight.direction)) };
        if (device->rayTraversal() == RayTraversal::Hardware) {
            raytracingStage.recordCommands(
              commandBuffer, sceneColor.getVulkanImage(), sceneExtent(), raytracing_descriptor_sets, sky);
        } else {
            const auto punctual_lights = cpuLightRows.empty() ? 0U : static_cast<uint32_t>(cpuLightRows.front().x);
            raytracingComputeStage.recordCommands(commandBuffer,
              sceneColor.getVulkanImage(),
              sceneExtent(),
              raytracing_descriptor_sets,
              Kataglyphis::rayTracedRaysPerPixel(sceneUBO.sunDisk.x > 0.0F,
                punctual_lights,
                Kataglyphis::SeeThrough{ .blends = VulkanRendererInternals::sceneHasBlendedMesh(scene),
                  .glass = VulkanRendererInternals::sceneHasGlass(scene) }),
              sky);
        }
        // The target's alpha is what the primary ray's surfaces cover, 0 where it missed: the sky fills the rest.
        skyBox.recordTracedDraw(
          commandBuffer, image_index, sceneColor.getImage(), sceneColor.getImageView(), sceneExtent());
        gpuTiming.writeTimestamp(commandBuffer, GpuTimedPass::RayTrace, false);
    } else if (mode == 2) {
        Kataglyphis::debug::ScopedCmdLabel const label(commandBuffer, "pathtracing", { 0.60F, 0.25F, 0.85F, 1.0F });

        // A camera, light, quality, furnace or cloud-shadow change restarts the running mean; the wind does not.
        const bool cloud_shadows = frameSettings.scene.clouds_enabled && frameSettings.scene.cloud_shadows;
        const std::optional<Kataglyphis::CloudShadowKey> cloud_shadow_shape =
          cloud_shadows ? std::optional(Kataglyphis::cloudShadowShape(Kataglyphis::makeCloudShadowKey(sceneUBO)))
                        : std::nullopt;
        const Kataglyphis::VulkanRendererInternals::PathTracingFurnace furnace =
          Kataglyphis::VulkanRendererInternals::resolvePathTracingFurnace(rendererSettings.pathTracingFurnace);
        const Kataglyphis::VulkanRendererInternals::PathTracingHistoryKey current_history =
          Kataglyphis::VulkanRendererInternals::makePathTracingHistoryKey(camera->calculate_viewmatrix(),
            globalUBO.projection,
            sceneUBO.dirLight,
            sceneUBO.sunDisk.x,
            rendererSettings.pathTracingSamplesPerPixel,
            rendererSettings.pathTracingMaxBounces,
            rendererSettings.pathTracingClampSample,
            rendererSettings.pathTracingLensRadius,
            rendererSettings.pathTracingFocusDistance,
            rendererSettings.pathTracingSampleSky,
            rendererSettings.pathTracingSampleEmitters,
            { .mode = skyMode, .revision = computedSky.revision() },
            furnace,
            denoiseStage.hasTargets(),
            sceneUBO.fog,
            cloud_shadow_shape);
        // A mean that something else reset, as another scene does, leaves the denoiser nothing to keep.
        const uint64_t last_samples = pathTracingAccumulatedSamples;
        const bool goes_on =
          last_samples > 0
          && Kataglyphis::VulkanRendererInternals::onlyTheCameraMoved(pathTracingLastHistory, current_history);
        if (current_history != pathTracingLastHistory) {
            pathTracingAccumulatedSamples = 0;
            pathTracingLastHistory = current_history;
        }
        if (pathTracingAccumulatedSamples == 0) {
            denoiseStage.startMean(globalUBO.projection * globalUBO.view, goes_on, last_samples);
        }

        const Kataglyphis::VulkanRendererInternals::PathTracingFrame frame{
            .accumulated = pathTracingAccumulatedSamples,
            .samples_per_pixel = Kataglyphis::referenceFrameSamples(
              static_cast<uint32_t>(std::max(rendererSettings.pathTracingSamplesPerPixel, 1)),
              pathTracingAccumulatedSamples,
              static_cast<uint32_t>(std::max(rendererSettings.pathTracingTargetSamples, 0))),
            .max_bounces = static_cast<uint32_t>(std::max(rendererSettings.pathTracingMaxBounces, 1)),
            .furnace = furnace,
            .keeps_depth = clouds_enabled || debugLinePass.lineCount(image_index) > 0 || particlesDrawFrame(),
            .sky_mode = skyMode,
            .skybox_yaw = skyBox.skyYaw(glm::vec3(sceneUBO.dirLight.direction)),
            .clamp_sample = std::max(rendererSettings.pathTracingClampSample, 0.0F),
            .lens_radius = std::max(rendererSettings.pathTracingLensRadius, 0.0F),
            .focus_distance = std::max(rendererSettings.pathTracingFocusDistance, 0.1F),
            .denoise = denoiseStage.stream(),
            .sky_table_edge = skyCells.edge(),
            .emitter_places = sceneEmitters.places(),
        };
        gpuTiming.writeTimestamp(commandBuffer, GpuTimedPass::PathTrace, true);
        pathTracing.recordCommands(commandBuffer,
          sceneColor.getVulkanImage(),
          pathTracingAccumulation.getVulkanImage(),
          sceneExtent(),
          raytracing_descriptor_sets,
          frame);
        if (frame.denoise != 0U) {
            denoiseStage.recordCommands(commandBuffer,
              image_index,
              sceneColor.getImage(),
              sceneColor.getImageView(),
              pathTracingAccumulatedSamples + frame.samples_per_pixel);
        }
        gpuTiming.writeTimestamp(commandBuffer, GpuTimedPass::PathTrace, false);
        pathTracingAccumulatedSamples += frame.samples_per_pixel;
        output.pathTracingAccumulatedSamples = pathTracingAccumulatedSamples;
    }
    recordTracedDebugLines(commandBuffer, image_index);
}

void Kataglyphis::VulkanRenderer::recordTracedDebugLines(vk::CommandBuffer commandBuffer, uint32_t image_index)
{
    if (debugLinePass.lineCount(image_index) == 0) { return; }
    Kataglyphis::debug::ScopedCmdLabel const label(commandBuffer, "debug lines", { 0.95F, 0.80F, 0.20F, 1.0F });
    recordGeneralImageBarrier(commandBuffer,
      tracedDepth.getImage(),
      device->tracingStages(),
      vk::PipelineStageFlagBits2::eFragmentShader,
      vk::AccessFlagBits2::eShaderStorageWrite,
      vk::AccessFlagBits2::eShaderSampledRead);
    debugLinePass.recordOverTrace(commandBuffer,
      image_index,
      sceneColor.getImage(),
      sceneColor.getImageView(),
      tracedDepth.getImageView(),
      sceneExtent());
}

auto Kataglyphis::VulkanRenderer::supportsFrameCapture() const -> bool
{ return device != nullptr && frameCapture.supportsCapture(vulkanSwapChain, device_lost_detected); }

void Kataglyphis::VulkanRenderer::requestFrameCapture()
{
    if (!supportsFrameCapture()) {
        spdlog::warn("Frame capture requested but the surface does not support eTransferSrc; ignoring.");
        return;
    }

    frameCapture.request();
}

auto Kataglyphis::VulkanRenderer::takeCapturedFrame(uint32_t &outWidth, uint32_t &outHeight) -> std::vector<uint8_t>
{
    std::vector<uint8_t> pixels = frameCapture.take(device, device_lost_detected, outWidth, outHeight);
    reportDeviceLossOnce();
    return pixels;
}

void Kataglyphis::VulkanRenderer::requestHdrCapture() { hdrCapture.request(); }

auto Kataglyphis::VulkanRenderer::sceneTargetFootprint() -> SceneTargetFootprint
{
    const vk::Device logical = device->getLogicalDevice();
    const auto group = [logical](std::span<Kataglyphis::Texture *const> targets) {
        SceneTargetGroup result{};
        for (Kataglyphis::Texture *target : targets) {
            if (!target || !target->getImage()) { continue; }
            ++result.images;
            result.bytes += logical.getImageMemoryRequirements(target->getImage()).size;
            // The image's own create() extent and format, never the allocator's rounded size.
            const vk::Extent2D pixels = target->getVulkanImage().getImageExtent();
            const vk::Format texel = target->getVulkanImage().getImageFormat();
            const auto samples = static_cast<vk::DeviceSize>(target->getVulkanImage().getImageSamples());
            result.pixelBytes += samples * pixels.width * pixels.height * texelBytes(texel);
        }
        return result;
    };
    SceneTargetFootprint footprint{};
    footprint.extent = sceneExtent();
    footprint.outputExtent = vulkanSwapChain.getSwapChainExtent();
    footprint.color = group(std::array{ &sceneColor, &upscaled });
    footprint.forward = group(rasterizer.frameTargetTextures());
    footprint.deferred = group(deferredRasterizer.frameTargetTextures());
    footprint.fxaa = group(std::array{ fxaaStage.intermediateTexture() });
    footprint.hdrOutput = group(hdrPresentStage.targetTextures());
    footprint.outline = group(outlinePass.targetTextures());
    if (tracesRays()) {
        footprint.traced = group(std::array{ &pathTracingAccumulation, &tracedDepth });
        footprint.denoiserBytes = denoiseStage.targetBytes();
    }
    footprint.tracedOcclusionBytes = tracedOcclusionStage.targetBytes();
    footprint.reflectionBytes = reflectionStage.targetBytes();
    const auto bloom = bloomStage.targetTextures();
    const auto ssao = ssaoStage.targetTextures();
    footprint.post = group(std::array{ bloom[0], bloom[1], ssao[0], ssao[1], ssao[2], ssao[3] });
    footprint.clouds = group(std::array{ clouds.getCloudOutputTexture(), clouds.getCloudHalfTexture() });
    footprint.temporal = group(temporalStage.targetTextures());
    footprint.glass = group(sceneBehindStage.targetTextures());
    footprint.cullingBytes = occlusionCuller.targetBytes();
    footprint.particleBytes = particleStage.bufferBytes();
    return footprint;
}

auto Kataglyphis::VulkanRenderer::readMemoryUse() -> Kataglyphis::VulkanRendererInternals::FrontendShared::GpuMemoryUse
{
    const VmaAllocator allocator = device->getVmaAllocator();
    // VMA asks the driver for the budget again once the frame index moves.
    vmaSetCurrentFrameIndex(allocator, ++memoryReads);
    std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> heaps{};
    vmaGetHeapBudgets(allocator, heaps.data());
    const VkPhysicalDeviceMemoryProperties *properties = nullptr;
    vmaGetMemoryProperties(allocator, &properties);
    Kataglyphis::VulkanRendererInternals::FrontendShared::GpuMemoryUse use{};
    use.passTargets = sceneTargetFootprint().totalBytes();
    for (std::uint32_t heap = 0; heap < properties->memoryHeapCount; ++heap) {
        const VmaBudget &budget = heaps[heap];
        use.inUse += budget.statistics.allocationBytes;
        use.reserved += budget.statistics.blockBytes;
        use.allocations += budget.statistics.allocationCount;
        use.blocks += budget.statistics.blockCount;
        // Without the extension VMA fills in a guess, 80 % of the heap, which the editor must not show as the driver's.
        const bool on_the_card = (properties->memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0U;
        if (!device->supportsMemoryBudget() || !on_the_card) { continue; }
        use.cardUse += budget.usage;
        use.cardBudget += budget.budget;
    }
    return use;
}

auto Kataglyphis::VulkanRenderer::takeCapturedHdrFrame(uint32_t &outWidth, uint32_t &outHeight) -> std::vector<uint8_t>
{
    std::vector<uint8_t> texels = hdrCapture.take(device, device_lost_detected, outWidth, outHeight);
    reportDeviceLossOnce();
    return texels;
}

auto Kataglyphis::VulkanRenderer::takeCapturedBloomFrame(uint32_t &outWidth, uint32_t &outHeight)
  -> std::vector<uint8_t>
{
    std::vector<uint8_t> texels = bloomCapture.take(device, device_lost_detected, outWidth, outHeight);
    reportDeviceLossOnce();
    return texels;
}

void Kataglyphis::VulkanRenderer::cleanUpUBOs()
{
    // Buffers are persistently mapped by VMA; unmapping happens on destruction.
    for (size_t i = 0; i < globalUBOBuffer.size(); i++) { globalUBOBuffer[i].cleanUp(); }
    for (size_t i = 0; i < sceneUBOBuffer.size(); i++) { sceneUBOBuffer[i].cleanUp(); }
    tileLightBuffers.clear();
    globalUBOBuffer.clear();
    globalUBOMapped.clear();
    sceneUBOBuffer.clear();
    sceneUBOMapped.clear();
}

Kataglyphis::VulkanRenderer::~VulkanRenderer()
{
    if (!device) { return; }
    // Nothing may still be in flight when the members release; on a lost device the wait returns at once.
    std::ignore = waitForDeviceIdle();// IDLE_RESULT_OK: teardown releases everything whatever the device's state
    std::ignore = sceneRetireQueue.releaseAll();
    gpuTiming.writeJsonIfRequested();
    // A shot taken in the last frame still reaches the disk.
    waitForScreenshots();
}

void Kataglyphis::VulkanRenderer::create_post_descriptor_resources()
{
    postDescriptors.addBinding(0, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment)
      .addBinding(1, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment)
      .addBinding(2, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eFragment)
      .addBinding(3, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment)
      .addBinding(4, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eFragment);

    if (!postDescriptors.create(device, "post", vulkanSwapChain.getNumberSwapChainImages())) {
        spdlog::error("Failed to create post descriptor resources!");
    }
}

void Kataglyphis::VulkanRenderer::updatePostDescriptorSets()
{
    if (postDescriptors.sets().size() < vulkanSwapChain.getNumberSwapChainImages()) {
        spdlog::error("Post descriptor sets are not available; skipping update.");
        return;
    }

    for (uint32_t i = 0; i < vulkanSwapChain.getNumberSwapChainImages(); i++) { writePostDescriptorsForImage(i); }
}

auto Kataglyphis::VulkanRenderer::cloudBinding() -> std::pair<vk::ImageView, vk::ImageLayout>
{
    // Without the clouds post and bloom read none, so the HDR target, in its layout there, fills their binding.
    Kataglyphis::Texture *const cloud_target = clouds.getCloudOutputTexture();
    if (cloud_target == nullptr) { return { sceneColor.getImageView(), vk::ImageLayout::eShaderReadOnlyOptimal }; }
    return { cloud_target->getImageView(), vk::ImageLayout::eGeneral };
}

void Kataglyphis::VulkanRenderer::writePostDescriptorsForImage(uint32_t i)
{
    postDescriptors.writeImage(
      i, 0, picture().getImageView(), vk::ImageLayout::eShaderReadOnlyOptimal, postStage.getOffscreenSampler());
    const auto [cloud_view, cloud_layout] = cloudBinding();
    // Post's clamped sampler: a render-scaled frame filters the clouds up with the scene.
    postDescriptors.writeImage(i, 1, cloud_view, cloud_layout, postStage.getOffscreenSampler());
    postDescriptors.writeBuffer(
      i, 2, exposureStage.exposureBuffer(), Kataglyphis::VulkanRendererInternals::ExposureStage::kExposureStateBytes);
    postDescriptors.writeImage(
      i, 3, bloomStage.getOutput().getImageView(), vk::ImageLayout::eShaderReadOnlyOptimal, bloomStage.getSampler());
    postDescriptors.writeImage(i, 4, colorTable->getImageView(), vk::ImageLayout::eShaderReadOnlyOptimal);
    // The histogram meters the same target post reads, and the bloom's bright pass thresholds it.
    exposureStage.bindHdrTarget(i, picture().getImageView());
    bloomStage.bindInputs(i, picture().getImageView(), cloud_view, cloud_layout);
}

auto Kataglyphis::VulkanRenderer::exposureFrameParams() -> Kataglyphis::VulkanRendererInternals::ExposureFrameParams
{
    using namespace Kataglyphis::VulkanRendererInternals::FrontendShared;
    const GUIRendererSharedVars &renderer_settings = frameSettings.renderer;
    // A clock that ran backwards or stood still holds the exposure; the reduce treats dt <= 0 so.
    const double delta = frameSettings.time_seconds - lastExposureSeconds;
    lastExposureSeconds = frameSettings.time_seconds;
    return Kataglyphis::VulkanRendererInternals::ExposureFrameParams{
        .deltaSeconds = std::isfinite(delta) ? static_cast<float>(std::max(delta, 0.0)) : 0.0F,
        .speed = sanitizePostSetting(renderer_settings.auto_exposure_speed,
          kMinAutoExposureSpeed,
          kMaxAutoExposureSpeed,
          kDefaultAutoExposureSpeed),
        .autoExposure = renderer_settings.auto_exposure,
        .manualEv = manualExposureEv(renderer_settings),
    };
}

void Kataglyphis::VulkanRenderer::createRaytracingDescriptorResources()
{
    vk::ShaderStageFlags raytracing_stages = vk::ShaderStageFlagBits::eCompute;
    vk::ShaderStageFlags sky_stages = vk::ShaderStageFlagBits::eCompute;
    // What the rays walk: the device's acceleration structure, or the top level of OxidANT's BVH.
    if (device->rayTraversal() == RayTraversal::Hardware) {
        raytracing_stages |= vk::ShaderStageFlagBits::eRaygenKHR | vk::ShaderStageFlagBits::eClosestHitKHR;
        // Behind glass, where no sky pass fills in.
        sky_stages |= vk::ShaderStageFlagBits::eRaygenKHR;
        raytracingDescriptors.addBinding(
          TLAS_BINDING, vk::DescriptorType::eAccelerationStructureKHR, 1, raytracing_stages);
    } else {
        raytracingDescriptors.addBinding(TRACE_NODES_BINDING, vk::DescriptorType::eStorageBuffer, 1, raytracing_stages)
          .addBinding(TRACE_INSTANCES_BINDING, vk::DescriptorType::eStorageBuffer, 1, raytracing_stages);
    }

    raytracingDescriptors.addBinding(OUT_IMAGE_BINDING, vk::DescriptorType::eStorageImage, 1, raytracing_stages)
      .addBinding(ACCUMULATION_IMAGE_BINDING, vk::DescriptorType::eStorageImage, 1, raytracing_stages)
      .addBinding(TRACED_DEPTH_IMAGE_BINDING, vk::DescriptorType::eStorageImage, 1, raytracing_stages)
      .addBinding(SKYBOX_CUBEMAP_BINDING, vk::DescriptorType::eCombinedImageSampler, 1, sky_stages)
      .addBinding(SKY_VIEW_BINDING, vk::DescriptorType::eSampledImage, 1, sky_stages)
      .addBinding(SKY_CELLS_BINDING, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eCompute)
      .addBinding(EMITTER_PLACES_BINDING, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eCompute)
      .addBinding(EMITTER_OBJECTS_BINDING, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eCompute)
      .addBinding(EMITTER_CELLS_BINDING, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eCompute)
      .addBinding(DENOISE_TRACED_BINDING, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eCompute);

    if (!raytracingDescriptors.create(device, "raytracing", vulkanSwapChain.getNumberSwapChainImages())) {
        spdlog::error("Failed to create raytracing descriptor resources!");
    }
}

void Kataglyphis::VulkanRenderer::createPathTracingAccumulationResources(vk::CommandBuffer commands)
{
    // Also the resize path: drop any previous image (and with it the history).
    if (pathTracingAccumulation.getImage()) { retireInto(targetRetireSink(), std::move(pathTracingAccumulation)); }
    Kataglyphis::VulkanRendererInternals::createColorAttachment(pathTracingAccumulation,
      device,
      sceneExtent(),
      vk::Format::eR32G32B32A32Sfloat,
      vk::ImageUsageFlagBits::eStorage,
      "path-tracing accumulation");

    // Storage images stay in eGeneral for their whole lifetime.
    pathTracingAccumulation.getVulkanImage().transitionImageLayout(
      commands, vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral, 1, vk::ImageAspectFlagBits::eColor);

    pathTracingAccumulatedSamples = 0;
}

void Kataglyphis::VulkanRenderer::createTracedDepthResources(vk::CommandBuffer commands)
{
    if (tracedDepth.getImage()) { retireInto(targetRetireSink(), std::move(tracedDepth)); }

    Kataglyphis::VulkanRendererInternals::createColorAttachment(tracedDepth,
      device,
      sceneExtent(),
      vk::Format::eR32Sfloat,
      vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled,
      "traced depth");

    // RT/PT write it as a storage image and the clouds sample it, so it stays in eGeneral.
    tracedDepth.getVulkanImage().transitionImageLayout(
      commands, vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral, 1, vk::ImageAspectFlagBits::eColor);
}

void Kataglyphis::VulkanRenderer::rebuildObjectDescriptions()
{
    // Frames in flight still read both, and an unfinished fill still writes them, so the release waits for the fill.
    retireBehindFramesInFlight([descriptions = std::make_shared<VulkanBuffer>(std::move(objectDescriptionBuffer)),
                                 lights = std::make_shared<VulkanBuffer>(std::move(punctualLightBuffer)),
                                 fill = std::exchange(objectDescriptionTicket, UploadTicket{})] {
        fill.wait();
        descriptions->cleanUp();
        lights->cleanUp();
    });
    create_object_description_buffer();
}

void Kataglyphis::VulkanRenderer::create_object_description_buffer()
{
    std::vector<ObjectDescription> objectDescriptions = scene->getObjectDescriptions();

    // Shaders add each model's texture offset to its model-local textureIDs.
    Kataglyphis::assignTextureOffsets(objectDescriptions,
      scene->getMeshCountPerModel(),
      scene->getTextureCountPerModel(),
      device->textureSlots().count);

    // Never empty: the count row is always there, so a scene without lights reads zero.
    std::vector<glm::vec4> packedLights = scene->packPunctualLights();
    applyPunctualShadowSlots(packedLights);
    punctualLightRowCount = packedLights.size();
    cpuLightRows = packedLights;

    // A scene without objects keeps one zero word, so no binding names a zero-byte buffer.
    constexpr vk::DeviceSize placeholderBytes = sizeof(uint32_t);
    const vk::DeviceSize descriptionBytes =
      objectDescriptions.empty() ? placeholderBytes : sizeof(ObjectDescription) * objectDescriptions.size();
    const vk::DeviceSize lightBytes = sizeof(glm::vec4) * packedLights.size();
    const vk::BufferUsageFlags bufferUsage =
      vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eStorageBuffer;
    objectDescriptionBuffer.create(device,
      "object descriptions",
      std::max(descriptionBytes, placeholderBytes),
      bufferUsage,
      vk::MemoryPropertyFlagBits::eDeviceLocal);
    punctualLightBuffer.create(device,
      "punctual lights",
      std::max(lightBytes, placeholderBytes),
      bufferUsage,
      vk::MemoryPropertyFlagBits::eDeviceLocal);

    // Both fills share one batch; on the upload queue the CPU never waits, a frame after a fill waits on the GPU.
    UploadBatch batch(device, graphics_command_pool.get(), descriptionBytes + lightBytes, uploadQueue.get());

    if (auto region = batch.stageBuffer(objectDescriptionBuffer.getBuffer(), descriptionBytes); !region.empty()) {
        if (objectDescriptions.empty()) {
            const uint32_t placeholder = 0;
            std::memcpy(region.data(), &placeholder, sizeof(placeholder));
        } else {
            std::memcpy(region.data(), objectDescriptions.data(), static_cast<std::size_t>(descriptionBytes));
        }
    } else {
        spdlog::error("VulkanRenderer::create_object_description_buffer: no staging room for the object descriptions.");
    }

    if (!packedLights.empty()) {
        if (auto region = batch.stageBuffer(punctualLightBuffer.getBuffer(), lightBytes); !region.empty()) {
            std::memcpy(region.data(), packedLights.data(), static_cast<std::size_t>(lightBytes));
        } else {
            spdlog::error("VulkanRenderer::create_object_description_buffer: no staging room for the punctual lights.");
        }
    }

    if (!batch.finish()) {
        spdlog::error(
          "VulkanRenderer::create_object_description_buffer: upload failed; the buffers are left unwritten.");
    }
    objectDescriptionTicket = batch.ticket();
}

void Kataglyphis::VulkanRenderer::updateObjectDescriptionDescriptorSets()
{
    for (uint32_t i = 0; i < vulkanSwapChain.getNumberSwapChainImages(); i++) {
        writeObjectDescriptionDescriptorsForImage(i);
    }
}

void Kataglyphis::VulkanRenderer::writeObjectDescriptionDescriptorsForImage(uint32_t image_index)
{
    if (!objectDescriptionBuffer.getBuffer() || image_index >= sharedRenderDescriptors.sets().size()) { return; }
    sharedRenderDescriptors.writeBuffer(
      image_index, OBJECT_DESCRIPTION_BINDING, objectDescriptionBuffer.getBuffer(), VK_WHOLE_SIZE);
    if (punctualLightBuffer.getBuffer()) {
        sharedRenderDescriptors.writeBuffer(
          image_index, PUNCTUAL_LIGHTS_BINDING, punctualLightBuffer.getBuffer(), VK_WHOLE_SIZE);
    }
}

void Kataglyphis::VulkanRenderer::updateRaytracingDescriptorSets()
{
    // The traced world changed, so history from the half-loaded scene must not stay in the mean.
    pathTracingAccumulatedSamples = 0;

    for (uint32_t i = 0; i < vulkanSwapChain.getNumberSwapChainImages(); i++) { writeRaytracingDescriptorsForImage(i); }
}

void Kataglyphis::VulkanRenderer::createSharedRenderDescriptorResources()
{
    const bool indexed_textures = device->materialTextureIndexing() != MaterialTextureIndexing::DrawSet;
    sharedRenderDescriptors.addBindings(
      VulkanRendererInternals::sharedRenderBindings(device->rayTraversal(), device->textureSlots().count));
    if (device->textureSlots().mayStayUnwritten) {
        sharedRenderDescriptors.leaveUnwritten(TEXTURES_BINDING).leaveUnwritten(SAMPLER_BINDING);
    }
    if (!indexed_textures) {
        drawTextureLayout.addBindings(VulkanRendererInternals::drawTextureBindings());
        drawTextureLayout.createLayoutOnly(device, "draw textures");
        emptySetLayout.createLayoutOnly(device, "empty set");
        logDrawSetStageTextures();
    }

    if (!sharedRenderDescriptors.create(device, "shared render", vulkanSwapChain.getNumberSwapChainImages())) {
        spdlog::error("Failed to create shared render descriptor resources!");
        return;
    }

    // Other bindings are written once their resources exist.
    updateUBODescriptorSets();
}

void Kataglyphis::VulkanRenderer::logDrawSetStageTextures() const
{
    const StageTextures material = VulkanRendererInternals::drawSetMaterialPassTextures();
    const StageTextures lighting = VulkanRendererInternals::drawSetLightingPassTextures();
    const vk::PhysicalDeviceLimits &limits = device->getLimits();
    const bool fits = fitsStage(material, limits) && fitsStage(lighting, limits);
    // Critical, not a fallback: on a device below these counts a pass would have to go without one of its maps.
    spdlog::log(fits ? spdlog::level::info : spdlog::level::critical,
      "Textures a fragment stage sees: {} images and {} samplers in the material passes, {} and {} in deferred "
      "lighting, of the device's {} and {}: {}",
      material.sampledImages,
      material.samplers,
      lighting.sampledImages,
      lighting.samplers,
      limits.maxPerStageDescriptorSampledImages,
      limits.maxPerStageDescriptorSamplers,
      fits ? "no map is dropped" : "the raster passes do not fit it");
}

std::vector<vk::DescriptorSetLayout> Kataglyphis::VulkanRenderer::materialPassLayouts() const
{
    if (device->materialTextureIndexing() != MaterialTextureIndexing::DrawSet) {
        return { sharedRenderDescriptors.getLayout() };
    }
    // Set 1 is the shadow passes' matrices and deferred lighting's G-buffer; these passes have none.
    static_assert(DRAW_TEXTURE_SET == 2);
    return { sharedRenderDescriptors.getLayout(), emptySetLayout.getLayout(), drawTextureLayout.getLayout() };
}

std::vector<vk::DescriptorSetLayout> Kataglyphis::VulkanRenderer::deferredLightingLayouts() const
{ return { sharedRenderDescriptors.getLayout(), gbufferDescriptors.getLayout() }; }

std::vector<vk::DescriptorSetLayout> Kataglyphis::VulkanRenderer::deferredGeometryLayouts() const
{
    // With a draw's six textures the G-buffer's five would not fit 16 images, and this pass only writes it.
    return device->materialTextureIndexing() == MaterialTextureIndexing::DrawSet ? materialPassLayouts()
                                                                                 : deferredLightingLayouts();
}

void Kataglyphis::VulkanRenderer::create_command_pool()
{
    Kataglyphis::VulkanRendererInternals::QueueFamilyIndices const queue_family_indices = device->getQueueFamilies();

    {
        vk::CommandPoolCreateInfo pool_info{};
        pool_info.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
        pool_info.queueFamilyIndex = static_cast<uint32_t>(queue_family_indices.graphics_family);

        vk::CommandPool pool{};
        vk::Result const result = device->getLogicalDevice().createCommandPool(&pool_info, nullptr, &pool);
        if (result != vk::Result::eSuccess) {
            vkFail(fmt::format("Failed to create graphics command pool! Error: {}", static_cast<int>(result)));
        }
        debug::nameObject(device->getLogicalDevice(), pool, "graphics commands");
        graphics_command_pool = vk::UniqueCommandPool(pool, device->getLogicalDevice());
    }

    // The upload queue frees each fill's command buffers on its own, so its pools serve nothing else.
    const auto create_upload_pool = [this](uint32_t family, const char *name) {
        vk::CommandPoolCreateInfo pool_info{};
        pool_info.flags = vk::CommandPoolCreateFlagBits::eTransient;
        pool_info.queueFamilyIndex = family;
        vk::CommandPool pool{};
        vkCheck(device->getLogicalDevice().createCommandPool(&pool_info, nullptr, &pool),
          "Failed to create an upload command pool!");
        debug::nameObject(device->getLogicalDevice(), pool, name);
        return pool;
    };
    const vk::CommandPool upload_pool = create_upload_pool(device->getUploadQueueFamily(), "upload commands");
    const vk::CommandPool acquire_pool = device->getUploadQueueFamily() != device->getGraphicsQueueFamily()
                                           ? create_upload_pool(device->getGraphicsQueueFamily(), "upload acquires")
                                           : vk::CommandPool{};
    uploadQueue = std::make_shared<UploadQueue>(device, upload_pool, acquire_pool);
}

void Kataglyphis::VulkanRenderer::create_command_buffers()
{
    if (!command_buffers.empty()) {
        device->getLogicalDevice().freeCommandBuffers(graphics_command_pool.get(), command_buffers);
    }
    command_buffers.resize(vulkanSwapChain.getNumberSwapChainImages());

    vk::CommandBufferAllocateInfo command_buffer_alloc_info{};
    command_buffer_alloc_info.commandPool = graphics_command_pool.get();
    command_buffer_alloc_info.level = vk::CommandBufferLevel::ePrimary;

    command_buffer_alloc_info.commandBufferCount = static_cast<uint32_t>(command_buffers.size());

    vk::Result const result =
      device->getLogicalDevice().allocateCommandBuffers(&command_buffer_alloc_info, command_buffers.data());
    vkCheck(result, "Failed to allocate command buffers!");
    for (std::size_t i = 0; i < command_buffers.size(); ++i) {
        debug::nameObject(device->getLogicalDevice(), command_buffers[i], debug::ObjectName("frame commands", i));
    }
}

bool Kataglyphis::VulkanRenderer::createSynchronization()
{
    vk::Result const result = createWithRetries(FRAME_SYNC_CREATE_ATTEMPTS,
      [this] { return frameSync.create(device->getLogicalDevice(), vulkanSwapChain.getNumberSwapChainImages()); });
    if (result != vk::Result::eSuccess) {
        // No frame draws without them, so the run ends the way a lost device ends it.
        spdlog::error(fmt::format("Frame synchronization failed {} times (last vk::Result={})",
          FRAME_SYNC_CREATE_ATTEMPTS,
          static_cast<int>(result)));
        endRunOnVulkanError("Failed to create the frame synchronization objects!", vk::Result::eErrorDeviceLost);
        return false;
    }
    // Only ever after a drain or before the first frame, so every submit so far is complete.
    frameSerials.reset(frameSync.inFlightFenceCount());
    return true;
}

void Kataglyphis::VulkanRenderer::create_uniform_buffers()
{
    const uint32_t imageCount = vulkanSwapChain.getNumberSwapChainImages();
    globalUBOBuffer.resize(imageCount);
    globalUBOMapped.resize(imageCount);
    sceneUBOBuffer.resize(imageCount);
    sceneUBOMapped.resize(imageCount);
    tileLightBuffers.resize(imageCount);

    for (size_t i = 0; i < imageCount; i++) {
        globalUBOBuffer[i].create(device,
          debug::ObjectName("global ubo", i),
          sizeof(VulkanRendererInternals::GlobalUBO),
          vk::BufferUsageFlagBits::eUniformBuffer,
          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);

        // Host-visible UBOs are persistently mapped by VMA.
        globalUBOMapped[i] = globalUBOBuffer[i].getMappedData();

        sceneUBOBuffer[i].create(device,
          debug::ObjectName("scene ubo", i),
          sizeof(VulkanRendererInternals::SceneUBO),
          vk::BufferUsageFlagBits::eUniformBuffer,
          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);

        sceneUBOMapped[i] = sceneUBOBuffer[i].getMappedData();
        createTileLightBuffers(static_cast<uint32_t>(i));

        // Initial upload
        update_uniform_buffers(static_cast<uint32_t>(i));
    }
}

void Kataglyphis::VulkanRenderer::updateTexturesInSharedRenderDescriptorSet()
{
    for (uint32_t i = 0; i < vulkanSwapChain.getNumberSwapChainImages(); i++) { writeTexturesForImage(i); }
}

void Kataglyphis::VulkanRenderer::writeOcclusionForImage(uint32_t image_index)
{
    if (image_index >= sharedRenderDescriptors.sets().size()) { return; }
    sharedRenderDescriptors.writeImage(
      image_index, SSAO_BINDING, ssaoStage.boundOcclusion().getImageView(), vk::ImageLayout::eShaderReadOnlyOptimal);
    if (!bindsHiddenWay(device->materialTextureIndexing())) { return; }
    sharedRenderDescriptors.writeImage(
      image_index, HIDDEN_WAY_BINDING, ssaoStage.boundWay().getImageView(), vk::ImageLayout::eShaderReadOnlyOptimal);
}

void Kataglyphis::VulkanRenderer::writeSceneBehindForImage(uint32_t image_index)
{
    if (image_index >= sharedRenderDescriptors.sets().size()) { return; }
    sharedRenderDescriptors.writeImage(image_index,
      SCENE_BEHIND_BINDING,
      sceneBehindStage.boundPicture().getImageView(),
      vk::ImageLayout::eShaderReadOnlyOptimal,
      sceneBehindStage.getSampler());
}

void Kataglyphis::VulkanRenderer::writeTexturesForImage(uint32_t image_index)
{
    if (image_index >= sharedRenderDescriptors.sets().size()) { return; }

    // Before the model early-returns: the shadow map exists without scene textures.
    if (Kataglyphis::Texture *shadow_map_array = dirShadowMap.getShadowMapArray();
      shadow_map_array != nullptr && shadow_map_array->getSampler()) {
        sharedRenderDescriptors.writeImage(image_index,
          SHADOW_MAP_BINDING,
          shadow_map_array->getImageView(),
          vk::ImageLayout::eShaderReadOnlyOptimal,
          shadow_map_array->getSampler());
    }

    if (Kataglyphis::Texture *cubes = punctualShadows.getCubeArray(); cubes != nullptr && cubes->getSampler()) {
        sharedRenderDescriptors.writeImage(image_index,
          PUNCTUAL_SHADOW_MAP_BINDING,
          cubes->getImageView(),
          vk::ImageLayout::eShaderReadOnlyOptimal,
          cubes->getSampler());
    }

    writeOcclusionForImage(image_index);
    writeSceneBehindForImage(image_index);

    // Bound whether or not the clouds draw: SceneUBO::cloudShadow gates the read, not the descriptor.
    if (Kataglyphis::Texture *cloud_shadow = clouds.getCloudShadowTexture(); cloud_shadow != nullptr) {
        sharedRenderDescriptors.writeImage(
          image_index, CLOUD_SHADOW_BINDING, cloud_shadow->getImageView(), vk::ImageLayout::eGeneral);
    }

    // SceneUBO::fog's reach gates this read, in the sky's own set too.
    Kataglyphis::Texture &fog_volume = fogStage.boundVolume();
    sharedRenderDescriptors.writeImage(
      image_index, FOG_VOLUME_BINDING, fog_volume.getImageView(), vk::ImageLayout::eGeneral, fog_volume.getSampler());
    skyBox.bindFogVolume(image_index, fog_volume.getImageView());

    sharedRenderDescriptors.writeImage(image_index,
      SKY_VISIBILITY_BINDING,
      skyVisibility->getImageView(),
      vk::ImageLayout::eShaderReadOnlyOptimal,
      skyVisibility->getSampler());

    if (ambientMaps.ready()) {
        Kataglyphis::AmbientCubes &cubes =
          computedCubesBound ? ambientMaps.getComputedSkyCubes() : ambientMaps.getSkyboxCubes();
        const std::array<std::pair<int, Kataglyphis::Texture *>, 3> maps = {
            std::pair{ IBL_IRRADIANCE_BINDING, &cubes.irradiance },
            std::pair{ IBL_PREFILTERED_BINDING, &cubes.prefiltered },
            std::pair{ IBL_BRDF_LUT_BINDING, &ambientMaps.getBrdfLut() },
        };
        for (const auto &[binding, texture] : maps) {
            sharedRenderDescriptors.writeImage(image_index,
              static_cast<uint32_t>(binding),
              texture->getImageView(),
              vk::ImageLayout::eShaderReadOnlyOptimal,
              texture->getSampler());
        }
    }

    if (scene->getModelCount() == 0) { return; }
    // Each model wrote its own textures into its draws' sets.
    if (device->materialTextureIndexing() == MaterialTextureIndexing::DrawSet) { return; }

    // Model order must match assignTextureOffsets; both read Scene::getTextureCountPerModel().
    const Kataglyphis::FlattenedTexturePlan plan = Kataglyphis::planFlattenedTextureSlots(
      scene->getTextureCountPerModel(), device->textureSlots().count, !device->textureSlots().mayStayUnwritten);

    // Once per scene, not once per image.
    if (plan.exhausted && image_index == 0) {
        spdlog::warn(
          "Texture slots exhausted: {} textures across {} models exceed the device's {} slots - "
          "models past the cap will sample the wrong slots.",
          plan.requestedCount,
          scene->getModelCount(),
          device->textureSlots().count);
    }

    if (plan.slots.empty()) { return; }

    std::vector<vk::DescriptorImageInfo> image_info_textures;
    std::vector<vk::DescriptorImageInfo> image_info_texture_sampler;
    image_info_textures.reserve(plan.slots.size());
    image_info_texture_sampler.reserve(plan.slots.size());

    for (const Kataglyphis::FlattenedTextureSlot &slot : plan.slots) {
        vk::DescriptorImageInfo texture_info{};
        texture_info.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
        texture_info.imageView = scene->getTextures(slot.model)[slot.indexInModel].getImageView();
        image_info_textures.push_back(texture_info);

        vk::DescriptorImageInfo sampler_info{};
        sampler_info.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
        sampler_info.sampler = scene->getTextureSampler(slot.model)[slot.indexInModel];
        image_info_texture_sampler.push_back(sampler_info);
    }

    sharedRenderDescriptors.writeImageArray(image_index, TEXTURES_BINDING, image_info_textures);
    sharedRenderDescriptors.writeImageArray(image_index, SAMPLER_BINDING, image_info_texture_sampler);
}

void Kataglyphis::VulkanRenderer::create_gbuffer_descriptor_resources()
{
    gbufferDescriptors.addBindings(VulkanRendererInternals::gbufferBindings());
    if (!gbufferDescriptors.create(device, "g-buffer", vulkanSwapChain.getNumberSwapChainImages())) {
        spdlog::error("Failed to create gbuffer descriptor resources!");
    }
}

void Kataglyphis::VulkanRenderer::updateGBufferDescriptorSets()
{
    for (uint32_t i = 0; i < vulkanSwapChain.getNumberSwapChainImages(); i++) { writeGBufferDescriptorsForImage(i); }
}

void Kataglyphis::VulkanRenderer::writeGBufferDescriptorsForImage(uint32_t i)
{
    // Forward frames never bind these sets, so they may keep a freed G-buffer until the next deferred frame.
    if (!deferredRasterizer.hasFrameTargets()) { return; }
    const auto bind = [&](uint32_t binding, vk::ImageView view) {
        gbufferDescriptors.writeImage(i, binding, view, vk::ImageLayout::eShaderReadOnlyOptimal);
    };
    bind(GBUFFER_NORMAL_BINDING, deferredRasterizer.getGBufferNormal());
    bind(GBUFFER_ALBEDO_BINDING, deferredRasterizer.getGBufferAlbedo());
    bind(GBUFFER_MATERIAL_BINDING, deferredRasterizer.getGBufferMaterial());
    bind(GBUFFER_DEPTH_BINDING, deferredRasterizer.getDepthBufferImageView());
    bind(GBUFFER_DIELECTRIC_BINDING, deferredRasterizer.getGBufferDielectric());
}
