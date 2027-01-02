#pragma once

#include <cstdint>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "common/host_device_shared_vars.hpp"
#include "vulkan_base/PhysicalDeviceChoices.hpp"

namespace Kataglyphis::VulkanRendererInternals {

// The sets of the passes that draw or light materials, as data: the device choice counts what each shows a stage.
using LayoutBindings = std::vector<vk::DescriptorSetLayoutBinding>;

inline auto layoutBinding(int binding, vk::DescriptorType type, int count, vk::ShaderStageFlags stages)
  -> vk::DescriptorSetLayoutBinding
{
    vk::DescriptorSetLayoutBinding declared{};
    declared.binding = static_cast<uint32_t>(binding);
    declared.descriptorType = type;
    declared.descriptorCount = static_cast<uint32_t>(count);
    declared.stageFlags = stages;
    return declared;
}

// Set 0. With no `textureSlots` it has no texture arrays, and each draw brings drawTextureBindings' set instead.
inline auto sharedRenderBindings(RayTraversal traversal, uint32_t textureSlots) -> LayoutBindings
{
    using Stage = vk::ShaderStageFlagBits;
    // eFragment: deferred lighting rebuilds positions from depth. eCompute: the clouds' and the fog's compute passes.
    vk::ShaderStageFlags global_ubo_stages = Stage::eVertex | Stage::eFragment | Stage::eCompute;
    vk::ShaderStageFlags scene_ubo_stages = global_ubo_stages;
    vk::ShaderStageFlags object_description_stages = Stage::eVertex | Stage::eFragment;
    vk::ShaderStageFlags texture_stages = Stage::eFragment;
    vk::ShaderStageFlags punctual_light_stages = Stage::eFragment;
    vk::ShaderStageFlags ambient_map_stages = Stage::eFragment;
    // eCompute: the fog's volume takes the shadows of both the cascades and the clouds.
    const vk::ShaderStageFlags shadow_map_stages = Stage::eFragment | Stage::eCompute;
    vk::ShaderStageFlags cloud_shadow_stages = shadow_map_stages;
    vk::ShaderStageFlags fog_volume_stages = Stage::eFragment;
    vk::ShaderStageFlags sky_visibility_stages = Stage::eFragment;

    if (traversal == RayTraversal::Hardware) {
        global_ubo_stages |= Stage::eRaygenKHR | Stage::eClosestHitKHR;
        scene_ubo_stages |= Stage::eRaygenKHR | Stage::eClosestHitKHR;
        object_description_stages |= Stage::eClosestHitKHR | Stage::eAnyHitKHR | Stage::eCompute;
        texture_stages |= Stage::eClosestHitKHR | Stage::eAnyHitKHR | Stage::eCompute;
        punctual_light_stages |= Stage::eClosestHitKHR | Stage::eCompute;
        // eCompute: a path-traced bounce that misses reads the prefiltered map's sharpest level.
        ambient_map_stages |= Stage::eClosestHitKHR | Stage::eCompute;
        // The ray tracer's closest hit and the path tracer's compute kernel dim the sun by the clouds too.
        cloud_shadow_stages |= Stage::eClosestHitKHR;
        fog_volume_stages |= Stage::eRaygenKHR;
        sky_visibility_stages |= Stage::eClosestHitKHR;
    } else if (traversal == RayTraversal::ComputeBvh) {
        // ray_traced_bvh.slang does in one pass what the hardware path's stages share out.
        for (vk::ShaderStageFlags *const stages : { &object_description_stages,
               &texture_stages,
               &punctual_light_stages,
               &ambient_map_stages,
               &fog_volume_stages,
               &sky_visibility_stages }) {
            *stages |= Stage::eCompute;
        }
    }

    using Type = vk::DescriptorType;
    LayoutBindings bindings = {
        layoutBinding(globalUBO_BINDING, Type::eUniformBuffer, 1, global_ubo_stages),
        layoutBinding(sceneUBO_BINDING, Type::eUniformBuffer, 1, scene_ubo_stages),
        layoutBinding(OBJECT_DESCRIPTION_BINDING, Type::eStorageBuffer, 1, object_description_stages),
    };
    if (textureSlots > 0) {
        const auto slots = static_cast<int>(textureSlots);
        bindings.push_back(layoutBinding(TEXTURES_BINDING, Type::eSampledImage, slots, texture_stages));
        bindings.push_back(layoutBinding(SAMPLER_BINDING, Type::eSampler, slots, texture_stages));
        // The hidden light's way beside SSAO's occlusion: one image too many for a stage that brings its textures.
        bindings.push_back(layoutBinding(HIDDEN_WAY_BINDING, Type::eSampledImage, 1, Stage::eFragment));
    }
    const LayoutBindings lighting = {
        // Cascaded shadow map array, consumed by the raster paths' lighting and the fog's volume.
        layoutBinding(SHADOW_MAP_BINDING, Type::eCombinedImageSampler, 1, shadow_map_stages),
        layoutBinding(PUNCTUAL_LIGHTS_BINDING, Type::eStorageBuffer, 1, punctual_light_stages),
        // The punctual lights' cube shadow maps, sampled by the forward and deferred lighting shaders.
        layoutBinding(PUNCTUAL_SHADOW_MAP_BINDING, Type::eCombinedImageSampler, 1, Stage::eFragment),
        // The skybox's baked environment, read by every mode's ambient term and the path tracer's bounce sky.
        layoutBinding(IBL_IRRADIANCE_BINDING, Type::eCombinedImageSampler, 1, ambient_map_stages),
        layoutBinding(IBL_PREFILTERED_BINDING, Type::eCombinedImageSampler, 1, ambient_map_stages),
        layoutBinding(IBL_BRDF_LUT_BINDING, Type::eCombinedImageSampler, 1, ambient_map_stages),
        // SSAO's occlusion, read by the forward and deferred lighting shaders' ambient term.
        layoutBinding(SSAO_BINDING, Type::eSampledImage, 1, Stage::eFragment),
        // The raster lighting's tile-light grid; the traced modes loop over every light.
        layoutBinding(TILE_LIGHT_GRID_BINDING, Type::eStorageBuffer, 1, Stage::eFragment),
        layoutBinding(TILE_LIGHT_INDICES_BINDING, Type::eStorageBuffer, 1, Stage::eFragment),
        // The clouds' optical depth towards the sun, which every lit pass reads (Clouds' cloud shadow map).
        layoutBinding(CLOUD_SHADOW_BINDING, Type::eSampledImage, 1, cloud_shadow_stages),
        // The share of the sun's light that reaches the fog (FogStage), which every pass that draws the scene reads.
        layoutBinding(FOG_VOLUME_BINDING, Type::eCombinedImageSampler, 1, fog_volume_stages),
        // How much sky each place sees: for every ambient term but the path tracer's, which finds it out itself.
        layoutBinding(SKY_VISIBILITY_BINDING, Type::eCombinedImageSampler, 1, sky_visibility_stages),
        // The picture behind the glass (SceneBehindStage), which only the forward shading reads.
        layoutBinding(SCENE_BEHIND_BINDING, Type::eCombinedImageSampler, 1, Stage::eFragment),
    };
    bindings.insert(bindings.end(), lighting.begin(), lighting.end());
    return bindings;
}

// Set 1 of the deferred lighting pass: deferred.slang's textures, which it texel-fetches without a sampler.
inline auto gbufferBindings() -> LayoutBindings
{
    LayoutBindings bindings;
    for (const int binding : { GBUFFER_NORMAL_BINDING,
           GBUFFER_ALBEDO_BINDING,
           GBUFFER_MATERIAL_BINDING,
           GBUFFER_DEPTH_BINDING,
           GBUFFER_DIELECTRIC_BINDING }) {
        bindings.push_back(
          layoutBinding(binding, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eFragment));
    }
    // The traced occlusion's shares, or a few unused bytes in their place.
    bindings.push_back(layoutBinding(
      GBUFFER_OCCLUSION_BINDING, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eFragment));
    return bindings;
}

// Set REFLECTION_SET of the reflections, which bind it after deferred lighting's two: ReflectionStage's pyramids.
inline auto reflectionBindings() -> LayoutBindings
{
    constexpr auto kFragment = vk::ShaderStageFlagBits::eFragment;
    return { layoutBinding(NEAREST_DEPTHS_BINDING, vk::DescriptorType::eSampledImage, 1, kFragment),
        layoutBinding(LIT_LEVELS_BINDING, vk::DescriptorType::eCombinedImageSampler, 1, kFragment) };
}

// Set DRAW_TEXTURE_SET, where a draw brings its own textures: material_textures.slang's draw* samplers.
inline auto drawTextureBindings() -> LayoutBindings
{
    LayoutBindings bindings;
    for (int binding = 0; binding < DRAW_TEXTURE_COUNT; ++binding) {
        bindings.push_back(
          layoutBinding(binding, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment));
    }
    return bindings;
}

// What a material pass shows its fragment stage with the shortest texture arrays, the deferred G-buffer included.
inline auto indexedMaterialPassTextures() -> StageTextures
{
    constexpr auto kFragment = vk::ShaderStageFlagBits::eFragment;
    return countStageTextures(sharedRenderBindings(RayTraversal::None, MAX_TEXTURE_COUNT), kFragment)
           + countStageTextures(gbufferBindings(), kFragment);
}

// What the forward pass (and the G-buffer's) shows its fragment stage once each draw brings its own textures.
inline auto drawSetMaterialPassTextures() -> StageTextures
{
    constexpr auto kFragment = vk::ShaderStageFlagBits::eFragment;
    return countStageTextures(sharedRenderBindings(RayTraversal::None, 0), kFragment)
           + countStageTextures(drawTextureBindings(), kFragment);
}

// What the deferred lighting pass shows its fragment stage there: no material textures, but the G-buffer.
inline auto drawSetLightingPassTextures() -> StageTextures
{
    constexpr auto kFragment = vk::ShaderStageFlagBits::eFragment;
    return countStageTextures(sharedRenderBindings(RayTraversal::None, 0), kFragment)
           + countStageTextures(gbufferBindings(), kFragment);
}

// What the reflections show it beside all that, on either kind of device.
inline auto reflectionPassTextures(bool indexedTextures) -> StageTextures
{
    return (indexedTextures ? indexedMaterialPassTextures() : drawSetLightingPassTextures())
           + countStageTextures(reflectionBindings(), vk::ShaderStageFlagBits::eFragment);
}

}// namespace Kataglyphis::VulkanRendererInternals
