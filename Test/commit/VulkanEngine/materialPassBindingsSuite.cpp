// What the material passes show one shader stage, against the limits of the devices they run on.

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <set>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "common/host_device_shared_vars.hpp"
#include "renderer/MaterialPassBindings.hpp"
#include "scene/DrawTextureSlots.hpp"
#include "shared/scene/ObjMaterial.hpp"
#include "vulkan_base/PhysicalDeviceChoices.hpp"

namespace {

using Kataglyphis::countStageTextures;
using Kataglyphis::fitsStage;
using Kataglyphis::RayTraversal;
using Kataglyphis::StageTextures;
namespace Internals = Kataglyphis::VulkanRendererInternals;

vk::PhysicalDeviceLimits limitsOf(uint32_t sampledImages, uint32_t samplers)
{
    vk::PhysicalDeviceLimits limits{};
    limits.maxPerStageDescriptorSampledImages = sampledImages;
    limits.maxPerStageDescriptorSamplers = samplers;
    return limits;
}

TEST(MaterialPassBindingsUnit, ACombinedImageSamplerCountsAsBothAndOtherStagesAsNeither)
{
    const std::vector<vk::DescriptorSetLayoutBinding> bindings = {
        Internals::layoutBinding(0,
          vk::DescriptorType::eCombinedImageSampler,
          1,
          vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eCompute),
        Internals::layoutBinding(1, vk::DescriptorType::eSampledImage, 5, vk::ShaderStageFlagBits::eFragment),
        Internals::layoutBinding(2, vk::DescriptorType::eSampler, 3, vk::ShaderStageFlagBits::eFragment),
        Internals::layoutBinding(3, vk::DescriptorType::eSampledImage, 7, vk::ShaderStageFlagBits::eVertex),
        Internals::layoutBinding(4, vk::DescriptorType::eStorageImage, 2, vk::ShaderStageFlagBits::eFragment),
        Internals::layoutBinding(5, vk::DescriptorType::eUniformBuffer, 1, vk::ShaderStageFlagBits::eFragment),
    };
    EXPECT_EQ(countStageTextures(bindings, vk::ShaderStageFlagBits::eFragment), (StageTextures{ 6, 4 }));
    EXPECT_EQ(countStageTextures(bindings, vk::ShaderStageFlagBits::eCompute), (StageTextures{ 1, 1 }));
}

// docs/source/shader-build-pipeline.md lists these counts; a map more in the shared set fails here before a Pi 5 does.
TEST(MaterialPassBindingsUnit, OneSetPerDrawFitsARaspberryPi5WithoutDroppingAMap)
{
    vk::PhysicalDeviceFeatures features{};
    vk::PhysicalDeviceVulkan12Features features12{};
    vk::PhysicalDeviceLimits v3dv = limitsOf(1000000, 1000000);
    Kataglyphis::limitToV3dv(features, features12, v3dv);

    EXPECT_EQ(Internals::drawSetMaterialPassTextures(), (StageTextures{ 16, 14 }));
    EXPECT_EQ(Internals::drawSetLightingPassTextures(), (StageTextures{ 15, 8 }));
    EXPECT_TRUE(fitsStage(Internals::drawSetMaterialPassTextures(), v3dv));
    EXPECT_TRUE(fitsStage(Internals::drawSetLightingPassTextures(), v3dv));
    EXPECT_FALSE(fitsStage(Internals::indexedMaterialPassTextures(), v3dv));
    // The two pyramids are one image too many there, so the editor greys the reflections.
    EXPECT_EQ(Internals::reflectionPassTextures(false), (StageTextures{ 17, 9 }));
    EXPECT_FALSE(fitsStage(Internals::reflectionPassTextures(false), v3dv));

    // Why the G-buffer pass leaves out the set it only writes: with it, 21 images would not fit.
    const StageTextures with_gbuffer =
      Internals::drawSetMaterialPassTextures()
      + countStageTextures(Internals::gbufferBindings(), vk::ShaderStageFlagBits::eFragment);
    EXPECT_FALSE(fitsStage(with_gbuffer, v3dv));
}

TEST(MaterialPassBindingsUnit, TheTextureArraysNeedRoomForEveryOtherMapToo)
{
    const StageTextures indexed = Internals::indexedMaterialPassTextures();
    const auto arrays = static_cast<uint32_t>(MAX_TEXTURE_COUNT);
    EXPECT_EQ(indexed, (StageTextures{ arrays + 16U, arrays + 8U }));
    EXPECT_TRUE(fitsStage(indexed, limitsOf(arrays + 16U, arrays + 8U)));
    EXPECT_FALSE(fitsStage(indexed, limitsOf(arrays, arrays + 8U))) << "the arrays alone are not the whole layout";
    EXPECT_FALSE(fitsStage(indexed, limitsOf(arrays + 16U, arrays)));
}

TEST(MaterialPassBindingsUnit, OnlyTheTextureArraysAndTheHiddenWayLeaveTheSharedSet)
{
    const auto numbers = [](const Internals::LayoutBindings &bindings) {
        std::set<uint32_t> found;
        for (const vk::DescriptorSetLayoutBinding &binding : bindings) { found.insert(binding.binding); }
        EXPECT_EQ(found.size(), bindings.size()) << "a binding number is declared twice";
        return found;
    };
    for (const RayTraversal traversal : { RayTraversal::None, RayTraversal::ComputeBvh, RayTraversal::Hardware }) {
        std::set<uint32_t> indexed = numbers(Internals::sharedRenderBindings(traversal, MAX_TEXTURE_COUNT));
        const std::set<uint32_t> draw_set = numbers(Internals::sharedRenderBindings(traversal, 0));
        EXPECT_EQ(indexed.erase(static_cast<uint32_t>(TEXTURES_BINDING)), 1U);
        EXPECT_EQ(indexed.erase(static_cast<uint32_t>(SAMPLER_BINDING)), 1U);
        // The picture behind the glass takes the last of a Raspberry Pi 5's 16 images, so bent normals stay off there.
        EXPECT_EQ(indexed.erase(static_cast<uint32_t>(HIDDEN_WAY_BINDING)), 1U);
        EXPECT_EQ(indexed, draw_set);
    }
}

// raytrace.rgen.slang reads both, raytrace.rchit.slang the scene.
TEST(MaterialPassBindingsUnit, TheRayStagesReadTheCameraAndTheScene)
{
    const auto stages = [](RayTraversal traversal, uint32_t number) {
        for (const vk::DescriptorSetLayoutBinding &binding :
          Internals::sharedRenderBindings(traversal, MAX_TEXTURE_COUNT)) {
            if (binding.binding == number) { return binding.stageFlags; }
        }
        return vk::ShaderStageFlags{};
    };
    const vk::ShaderStageFlags rays = vk::ShaderStageFlagBits::eRaygenKHR | vk::ShaderStageFlagBits::eClosestHitKHR;
    for (const uint32_t number : { uint32_t{ globalUBO_BINDING }, uint32_t{ sceneUBO_BINDING } }) {
        EXPECT_EQ(stages(RayTraversal::Hardware, number) & rays, rays) << "binding " << number;
        EXPECT_FALSE(stages(RayTraversal::ComputeBvh, number) & rays) << "binding " << number;
    }
}

TEST(DrawTextureSlotsUnit, EachMaterialSlotGoesToItsOwnBinding)
{
    ObjMaterial material{};
    material.textureID = 10;
    material.alphaTextureID = 11;
    material.normalTextureID = 12;
    material.metallicRoughnessTextureID = 13;
    material.emissiveTextureID = 14;
    material.occlusionTextureID = 15;
    const Kataglyphis::DrawTextureSlots slots = Kataglyphis::drawTextureSlots(material);
    EXPECT_EQ(slots[DRAW_BASE_COLOR_BINDING], 10);
    EXPECT_EQ(slots[DRAW_ALPHA_BINDING], 11);
    EXPECT_EQ(slots[DRAW_NORMAL_BINDING], 12);
    EXPECT_EQ(slots[DRAW_METALLIC_ROUGHNESS_BINDING], 13);
    EXPECT_EQ(slots[DRAW_EMISSIVE_BINDING], 14);
    EXPECT_EQ(slots[DRAW_OCCLUSION_BINDING], 15);
    // Every binding of the layout has a slot behind it, so none is left unwritten.
    EXPECT_EQ(Internals::drawTextureBindings().size(), slots.size());
}

TEST(DrawTextureSlotsUnit, AMeshTakesItsFirstTrianglesMaterial)
{
    std::array<ObjMaterial, 2> materials{};
    materials[0].textureID = 3;
    materials[1].textureID = 7;
    const std::vector<unsigned int> second = { 1, 1, 1 };
    EXPECT_EQ(Kataglyphis::drawTextureSlots(second, materials)[DRAW_BASE_COLOR_BINDING], 7);
    EXPECT_TRUE(Kataglyphis::drawsOneMaterial(second));

    const std::vector<unsigned int> mixed = { 1, 1, 0 };
    EXPECT_FALSE(Kataglyphis::drawsOneMaterial(mixed));

    // An empty mesh or an index past the materials draws untextured instead of reading out of bounds.
    const std::vector<unsigned int> none;
    EXPECT_EQ(Kataglyphis::drawTextureSlots(none, materials)[DRAW_BASE_COLOR_BINDING], -1);
    EXPECT_TRUE(Kataglyphis::drawsOneMaterial(none));
    const std::vector<unsigned int> past = { 2 };
    EXPECT_EQ(Kataglyphis::drawTextureSlots(past, materials)[DRAW_BASE_COLOR_BINDING], -1);
}

TEST(DrawTextureSlotsUnit, AnEmptySlotBindsTheModelsFirstTexture)
{
    EXPECT_EQ(Kataglyphis::boundDrawTexture(4, 5), 4U);
    EXPECT_EQ(Kataglyphis::boundDrawTexture(-1, 5), 0U);
    EXPECT_EQ(Kataglyphis::boundDrawTexture(5, 5), 0U) << "a slot past the model's textures must not read past them";
}

}// namespace
