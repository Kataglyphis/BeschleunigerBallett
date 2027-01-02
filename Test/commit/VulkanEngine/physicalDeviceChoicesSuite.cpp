#include <gtest/gtest.h>

#include "vulkan_base/PhysicalDeviceChoices.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <vulkan/vulkan.hpp>

import kataglyphis.vulkan.queue_family_indices;

namespace {

// By text: two copies of one literal need not share an address.
std::vector<std::string> extensionNames(const std::vector<const char *> &extensions)
{ return std::vector<std::string>(extensions.begin(), extensions.end()); }

vk::PhysicalDeviceProperties makeProperties(vk::PhysicalDeviceType type, uint32_t maxImageDimension2D)
{
    vk::PhysicalDeviceProperties properties{};
    properties.deviceType = type;
    properties.limits.maxImageDimension2D = maxImageDimension2D;
    return properties;
}

TEST(PhysicalDeviceChoicesUnit, DeviceTypeOutranksTheCapabilityTieBreak)
{
    const vk::PhysicalDeviceProperties discrete = makeProperties(vk::PhysicalDeviceType::eDiscreteGpu, 8192);
    const vk::PhysicalDeviceProperties integrated = makeProperties(vk::PhysicalDeviceType::eIntegratedGpu, 32768);

    EXPECT_GT(Kataglyphis::scorePhysicalDevice(discrete), Kataglyphis::scorePhysicalDevice(integrated));
}

TEST(PhysicalDeviceChoicesUnit, CapabilityBreaksTiesWithinOneType)
{
    const vk::PhysicalDeviceProperties higher = makeProperties(vk::PhysicalDeviceType::eDiscreteGpu, 16384);
    const vk::PhysicalDeviceProperties lower = makeProperties(vk::PhysicalDeviceType::eDiscreteGpu, 8192);

    EXPECT_GT(Kataglyphis::scorePhysicalDevice(higher), Kataglyphis::scorePhysicalDevice(lower));
}

TEST(PhysicalDeviceChoicesUnit, ACpuDeviceNeverOutranksAnyGpu)
{
    const vk::PhysicalDeviceProperties cpu = makeProperties(vk::PhysicalDeviceType::eCpu, 32768);
    const vk::PhysicalDeviceProperties virtual_gpu = makeProperties(vk::PhysicalDeviceType::eVirtualGpu, 4096);

    EXPECT_LT(Kataglyphis::scorePhysicalDevice(cpu), Kataglyphis::scorePhysicalDevice(virtual_gpu));
    // adapter.rs ranks an unknown type above a CPU rasterizer too.
    const vk::PhysicalDeviceProperties other = makeProperties(vk::PhysicalDeviceType::eOther, 4096);
    EXPECT_LT(Kataglyphis::scorePhysicalDevice(cpu), Kataglyphis::scorePhysicalDevice(other));
    EXPECT_LT(Kataglyphis::scorePhysicalDevice(other), Kataglyphis::scorePhysicalDevice(virtual_gpu));
}

TEST(PhysicalDeviceChoicesUnit, SelectionModeParsingIsCaseInsensitiveAndDefaultsToAuto)
{
    EXPECT_EQ(Kataglyphis::parseGpuSelectionMode("Dedicated"), Kataglyphis::GpuSelectionMode::Dedicated);
    EXPECT_EQ(Kataglyphis::parseGpuSelectionMode("INTEGRATED"), Kataglyphis::GpuSelectionMode::Integrated);
    EXPECT_EQ(Kataglyphis::parseGpuSelectionMode(""), Kataglyphis::GpuSelectionMode::Auto);
    EXPECT_EQ(Kataglyphis::parseGpuSelectionMode("nonsense"), Kataglyphis::GpuSelectionMode::Auto);
}

TEST(PhysicalDeviceChoicesUnit, ComputeDerivativeQuadsNeedBothTheExtensionAndTheFeature)
{
    EXPECT_TRUE(Kataglyphis::shouldEnableComputeDerivativeGroupQuads(true, VK_TRUE));
    EXPECT_FALSE(Kataglyphis::shouldEnableComputeDerivativeGroupQuads(true, VK_FALSE));
    EXPECT_FALSE(Kataglyphis::shouldEnableComputeDerivativeGroupQuads(false, VK_TRUE));
    EXPECT_FALSE(Kataglyphis::shouldEnableComputeDerivativeGroupQuads(false, VK_FALSE));
}

TEST(PhysicalDeviceChoicesUnit, MaxAnisotropyIsClampedToTheDeviceLimit)
{
    EXPECT_FLOAT_EQ(Kataglyphis::resolveMaxAnisotropy(false, 16.0F), 1.0F);
    EXPECT_FLOAT_EQ(Kataglyphis::resolveMaxAnisotropy(true, 16.0F), 16.0F);
    EXPECT_FLOAT_EQ(Kataglyphis::resolveMaxAnisotropy(true, 2.0F), 2.0F);
    EXPECT_FLOAT_EQ(Kataglyphis::resolveMaxAnisotropy(true, 1.0F), 1.0F);
}

TEST(PhysicalDeviceChoicesUnit, DeviceLossDiagnosticsPreferTheBufferMarker)
{
    using Kataglyphis::BreadcrumbBackend;
    using Kataglyphis::DeviceDiagnosticsOffer;
    const auto both_markers = Kataglyphis::chooseDeviceDiagnostics(DeviceDiagnosticsOffer{ .bufferMarker = true,
      .checkpoints = true,
      .deviceCoherentMemoryListed = true,
      .deviceCoherentMemoryFeature = VK_TRUE,
      .deviceFaultListed = false,
      .deviceFaultFeature = VK_FALSE });
    EXPECT_EQ(both_markers.backend, BreadcrumbBackend::BufferMarker);
    EXPECT_TRUE(both_markers.deviceCoherentMemory);
    EXPECT_EQ(extensionNames(Kataglyphis::deviceDiagnosticExtensions(both_markers)),
      (std::vector<std::string>{ VK_AMD_BUFFER_MARKER_EXTENSION_NAME, VK_AMD_DEVICE_COHERENT_MEMORY_EXTENSION_NAME }));

    // Coherent memory serves only the buffer marker, so a checkpoint device leaves it off.
    const auto checkpoints = Kataglyphis::chooseDeviceDiagnostics(DeviceDiagnosticsOffer{ .bufferMarker = false,
      .checkpoints = true,
      .deviceCoherentMemoryListed = true,
      .deviceCoherentMemoryFeature = VK_TRUE,
      .deviceFaultListed = true,
      .deviceFaultFeature = VK_TRUE });
    EXPECT_EQ(checkpoints.backend, BreadcrumbBackend::Checkpoints);
    EXPECT_FALSE(checkpoints.deviceCoherentMemory);
    EXPECT_TRUE(checkpoints.deviceFault);
    EXPECT_EQ(extensionNames(Kataglyphis::deviceDiagnosticExtensions(checkpoints)),
      (std::vector<std::string>{
        VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME, VK_EXT_DEVICE_FAULT_EXTENSION_NAME }));
}

TEST(PhysicalDeviceChoicesUnit, ADiagnosticExtensionListedWithoutItsFeatureStaysOff)
{
    using Kataglyphis::DeviceDiagnosticsOffer;
    const auto without_features = Kataglyphis::chooseDeviceDiagnostics(DeviceDiagnosticsOffer{ .bufferMarker = true,
      .checkpoints = false,
      .deviceCoherentMemoryListed = true,
      .deviceCoherentMemoryFeature = VK_FALSE,
      .deviceFaultListed = true,
      .deviceFaultFeature = VK_FALSE });
    EXPECT_FALSE(without_features.deviceCoherentMemory) << "VMA's coherent-memory flag needs the feature";
    EXPECT_FALSE(without_features.deviceFault) << "vkGetDeviceFaultInfoEXT needs the deviceFault feature";
    EXPECT_EQ(extensionNames(Kataglyphis::deviceDiagnosticExtensions(without_features)),
      (std::vector<std::string>{ VK_AMD_BUFFER_MARKER_EXTENSION_NAME }));

    // A feature reported for an extension the device does not list cannot be enabled either.
    const auto unlisted = Kataglyphis::chooseDeviceDiagnostics(DeviceDiagnosticsOffer{ .bufferMarker = true,
      .checkpoints = false,
      .deviceCoherentMemoryListed = false,
      .deviceCoherentMemoryFeature = VK_TRUE,
      .deviceFaultListed = false,
      .deviceFaultFeature = VK_TRUE });
    EXPECT_FALSE(unlisted.deviceCoherentMemory);
    EXPECT_FALSE(unlisted.deviceFault);
}

TEST(PhysicalDeviceChoicesUnit, ADeviceOfferingNoDiagnosticsRequestsNoExtensionForThem)
{
    const auto none = Kataglyphis::chooseDeviceDiagnostics(Kataglyphis::DeviceDiagnosticsOffer{});
    EXPECT_EQ(none.backend, Kataglyphis::BreadcrumbBackend::None);
    EXPECT_FALSE(none.deviceCoherentMemory);
    EXPECT_FALSE(none.deviceFault);
    EXPECT_TRUE(Kataglyphis::deviceDiagnosticExtensions(none).empty());
    EXPECT_STREQ(Kataglyphis::breadcrumbBackendName(none.backend), "none");
}

TEST(PhysicalDeviceChoicesUnit, MaterialShadersTakeTheUniformTwinExactlyWhenNonUniformSampledImageIndexingIsMissing)
{
    using Kataglyphis::MaterialTextureIndexing;
    using Kataglyphis::materialTextureIndexingFor;
    vk::PhysicalDeviceFeatures dynamic{};
    dynamic.shaderSampledImageArrayDynamicIndexing = VK_TRUE;
    vk::PhysicalDeviceVulkan12Features offered{};
    offered.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    offered.runtimeDescriptorArray = VK_TRUE;
    EXPECT_EQ(materialTextureIndexingFor(dynamic, offered, true), MaterialTextureIndexing::NonUniform);
    EXPECT_EQ(materialTextureIndexingFor(dynamic, offered, true, true), MaterialTextureIndexing::Uniform)
      << "the goldens' knob must load the twins on a device that has both features";

    // Other descriptor-indexing bits do not stand in for the sampled-image one; descriptorIndexing would imply it.
    vk::PhysicalDeviceVulkan12Features others{};
    others.runtimeDescriptorArray = VK_TRUE;
    others.shaderUniformBufferArrayNonUniformIndexing = VK_TRUE;
    others.shaderStorageBufferArrayNonUniformIndexing = VK_TRUE;
    others.shaderStorageImageArrayNonUniformIndexing = VK_TRUE;
    others.descriptorBindingPartiallyBound = VK_TRUE;
    EXPECT_EQ(materialTextureIndexingFor(dynamic, others, true), MaterialTextureIndexing::Uniform);
    // The shaders' arrays have no length, which needs a feature of its own.
    EXPECT_EQ(materialTextureIndexingFor(dynamic, vk::PhysicalDeviceVulkan12Features{}, true),
      MaterialTextureIndexing::DrawSet);
}

TEST(PhysicalDeviceChoicesUnit, TheTextureSlotsFollowTheLimitsAndFallBackToTheFixedCount)
{
    using Kataglyphis::kMostTextureSlots;
    using Kataglyphis::textureSlotsFor;
    constexpr uint32_t FIXED = MAX_TEXTURE_COUNT;
    vk::PhysicalDeviceLimits limits{};
    limits.maxPerStageDescriptorSampledImages = 1000000;
    limits.maxPerStageDescriptorSamplers = 1000000;
    limits.maxPerStageResources = 1000000;
    limits.maxDescriptorSetSampledImages = 1000000;
    limits.maxDescriptorSetSamplers = 1000000;
    vk::PhysicalDeviceVulkan12Features features{};
    EXPECT_EQ(textureSlotsFor(features, limits).count, FIXED);
    EXPECT_FALSE(textureSlotsFor(features, limits).mayStayUnwritten);

    features.descriptorBindingPartiallyBound = VK_TRUE;
    EXPECT_EQ(textureSlotsFor(features, limits).count, kMostTextureSlots);
    EXPECT_TRUE(textureSlotsFor(features, limits).mayStayUnwritten);
    EXPECT_EQ(textureSlotsFor(features, limits, 200).count, 200U);
    EXPECT_EQ(textureSlotsFor(features, limits, 0).count, FIXED);

    limits.maxPerStageDescriptorSamplers = 1024;
    EXPECT_EQ(textureSlotsFor(features, limits).count, 960U) << "the other maps need room too";
    limits.maxPerStageDescriptorSamplers = 16;
    EXPECT_EQ(textureSlotsFor(features, limits).count, FIXED) << "fitsStage decides whether even those fit";
}

TEST(PhysicalDeviceChoicesUnit, ADeviceThatCannotIndexTheTextureArraysTakesOneSetPerDraw)
{
    using Kataglyphis::MaterialTextureIndexing;
    using Kataglyphis::materialTextureIndexingFor;
    // v3dv's shape (V3D 7.1, Mesa 26.2): every descriptor-indexing bit and dynamic sampled-image indexing are false.
    const vk::PhysicalDeviceFeatures v3dv{};
    const vk::PhysicalDeviceVulkan12Features v3dv12{};
    EXPECT_EQ(materialTextureIndexingFor(v3dv, v3dv12, true), MaterialTextureIndexing::DrawSet);
    EXPECT_EQ(materialTextureIndexingFor(v3dv, v3dv12, true, true), MaterialTextureIndexing::DrawSet)
      << "the knob must not pick a variant the device cannot load";

    // Non-uniform indexing alone does not help: a non-uniform index is a variable index first.
    vk::PhysicalDeviceVulkan12Features nonUniformOnly{};
    nonUniformOnly.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    nonUniformOnly.runtimeDescriptorArray = VK_TRUE;
    EXPECT_EQ(materialTextureIndexingFor(v3dv, nonUniformOnly, true), MaterialTextureIndexing::DrawSet);

    // Both features, but no room for the arrays: a layout that declares them is invalid whatever the shader indexes.
    vk::PhysicalDeviceFeatures dynamic{};
    dynamic.shaderSampledImageArrayDynamicIndexing = VK_TRUE;
    EXPECT_EQ(materialTextureIndexingFor(dynamic, nonUniformOnly, false), MaterialTextureIndexing::DrawSet);

    EXPECT_EQ(Kataglyphis::materialShaderPath("rasterizer/rasterizer.fs_main.spv", MaterialTextureIndexing::DrawSet),
      "rasterizer/rasterizer_draw_textures.fs_main.spv");
}

TEST(PhysicalDeviceChoicesUnit, LimitToV3dvTakesAwayWhatARaspberryPi5Lacks)
{
    vk::PhysicalDeviceFeatures core{};
    core.shaderInt64 = VK_TRUE;
    core.shaderSampledImageArrayDynamicIndexing = VK_TRUE;
    core.imageCubeArray = VK_TRUE;
    vk::PhysicalDeviceVulkan12Features features12{};
    features12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    features12.descriptorIndexing = VK_TRUE;
    features12.runtimeDescriptorArray = VK_TRUE;
    features12.descriptorBindingPartiallyBound = VK_TRUE;
    features12.bufferDeviceAddress = VK_TRUE;
    vk::PhysicalDeviceLimits limits{};
    limits.maxPerStageDescriptorSampledImages = 1000000;
    limits.maxPerStageDescriptorSamplers = 8;
    Kataglyphis::limitToV3dv(core, features12, limits);

    EXPECT_FALSE(core.shaderInt64);
    EXPECT_FALSE(core.shaderSampledImageArrayDynamicIndexing);
    EXPECT_FALSE(features12.shaderSampledImageArrayNonUniformIndexing);
    EXPECT_FALSE(features12.descriptorIndexing);
    EXPECT_FALSE(features12.runtimeDescriptorArray);
    EXPECT_FALSE(features12.descriptorBindingPartiallyBound);
    EXPECT_EQ(limits.maxPerStageDescriptorSampledImages, 16U);
    EXPECT_EQ(limits.maxPerStageDescriptorSamplers, 8U) << "a device that offers less must keep its own limit";
    // What v3dv does offer stays, or the knob would test a device that does not exist.
    EXPECT_TRUE(core.imageCubeArray);
    EXPECT_TRUE(features12.bufferDeviceAddress);
}

TEST(PhysicalDeviceChoicesUnit, TheUniformTwinKeepsTheDirectoryAndEntryAndSuffixesTheStem)
{
    using Kataglyphis::materialShaderPath;
    constexpr auto kUniform = Kataglyphis::MaterialTextureIndexing::Uniform;
    const std::string dir = "Resources/ShadersSlang/build/spirv/";
    EXPECT_EQ(materialShaderPath(dir + "rasterizer/rasterizer.fs_main.spv", kUniform),
      dir + "rasterizer/rasterizer_uniform_index.fs_main.spv");
    EXPECT_EQ(materialShaderPath(dir + "rasterizer/shadows/shadow_map.shadow_fs_main.spv", kUniform),
      dir + "rasterizer/shadows/shadow_map_uniform_index.shadow_fs_main.spv");
    // Only the entry follows the last dot, so a dotted stem keeps its dots.
    EXPECT_EQ(
      materialShaderPath("raytrace.rchit.rchit_main.spv", kUniform), "raytrace.rchit_uniform_index.rchit_main.spv");
    EXPECT_EQ(
      materialShaderPath(dir + "rasterizer/rasterizer.fs_main.spv", Kataglyphis::MaterialTextureIndexing::NonUniform),
      dir + "rasterizer/rasterizer.fs_main.spv");
    // Not "<stem>.<entry>.spv": left alone, so the load names the file asked for instead of a third one.
    EXPECT_EQ(materialShaderPath("build.v2/rasterizer.spv", kUniform), "build.v2/rasterizer.spv");
    EXPECT_EQ(materialShaderPath("rasterizer/.fs_main.spv", kUniform), "rasterizer/.fs_main.spv");
    EXPECT_EQ(materialShaderPath("rasterizer/rasterizer.fs_main.wgsl", kUniform), "rasterizer/rasterizer.fs_main.wgsl");
    EXPECT_EQ(materialShaderPath(".spv", kUniform), ".spv");
}

TEST(PhysicalDeviceChoicesUnit, IndirectDrawsNeedEveryFeatureTheirRecordsRelyOn)
{
    using Kataglyphis::IndirectDraws;
    using Kataglyphis::indirectDrawsFor;
    vk::PhysicalDeviceFeatures core{};
    core.multiDrawIndirect = VK_TRUE;
    core.drawIndirectFirstInstance = VK_TRUE;
    vk::PhysicalDeviceVulkan12Features features12{};
    features12.bufferDeviceAddress = VK_TRUE;
    features12.drawIndirectCount = VK_TRUE;
    const auto indexed = Kataglyphis::MaterialTextureIndexing::NonUniform;
    EXPECT_EQ(indirectDrawsFor(core, features12, indexed), IndirectDraws::Counted);
    EXPECT_EQ(
      indirectDrawsFor(core, features12, Kataglyphis::MaterialTextureIndexing::Uniform), IndirectDraws::Counted);
    EXPECT_EQ(indirectDrawsFor(core, features12, Kataglyphis::MaterialTextureIndexing::DrawSet), IndirectDraws::None)
      << "a call's draws share their textures' set";
    EXPECT_EQ(indirectDrawsFor(core, features12, indexed, true), IndirectDraws::Whole);
    EXPECT_EQ(indirectDrawsFor(core, features12, indexed, false, true), IndirectDraws::None);

    vk::PhysicalDeviceVulkan12Features no_count = features12;
    no_count.drawIndirectCount = VK_FALSE;
    EXPECT_EQ(indirectDrawsFor(core, no_count, indexed), IndirectDraws::Whole);

    // A record finds its mesh by its first instance, through an address the push constants carry.
    vk::PhysicalDeviceFeatures no_first_instance = core;
    no_first_instance.drawIndirectFirstInstance = VK_FALSE;
    EXPECT_EQ(indirectDrawsFor(no_first_instance, features12, indexed), IndirectDraws::None);
    vk::PhysicalDeviceFeatures no_multi_draw = core;
    no_multi_draw.multiDrawIndirect = VK_FALSE;
    EXPECT_EQ(indirectDrawsFor(no_multi_draw, features12, indexed), IndirectDraws::None);
    vk::PhysicalDeviceVulkan12Features no_address = features12;
    no_address.bufferDeviceAddress = VK_FALSE;
    EXPECT_EQ(indirectDrawsFor(core, no_address, indexed), IndirectDraws::None);

    EXPECT_STRNE(Kataglyphis::indirectDrawsLogLine(IndirectDraws::Counted),
      Kataglyphis::indirectDrawsLogLine(IndirectDraws::Whole));
    EXPECT_NE(
      std::string_view(Kataglyphis::indirectDrawsLogLine(IndirectDraws::None)).find("lacks"), std::string_view::npos);
}

TEST(PhysicalDeviceChoicesUnit, EachMaterialChoiceLogsTheFeatureItLacks)
{
    using Kataglyphis::MaterialTextureIndexing;
    using Kataglyphis::materialTextureIndexingLogLine;
    const std::string_view non_uniform = materialTextureIndexingLogLine(MaterialTextureIndexing::NonUniform);
    const std::string_view uniform = materialTextureIndexingLogLine(MaterialTextureIndexing::Uniform);
    const std::string_view draw_set = materialTextureIndexingLogLine(MaterialTextureIndexing::DrawSet);
    EXPECT_NE(uniform.find("shaderSampledImageArrayNonUniformIndexing"), std::string_view::npos);
    EXPECT_EQ(non_uniform.find("shaderSampledImageArrayNonUniformIndexing"), std::string_view::npos);
    EXPECT_NE(draw_set.find("shaderSampledImageArrayDynamicIndexing"), std::string_view::npos);
    EXPECT_NE(draw_set.find("ray and path tracing, which need the arrays, are off"), std::string_view::npos);
    EXPECT_EQ(uniform.find("are off"), std::string_view::npos);
    EXPECT_NE(uniform, non_uniform);
}

TEST(PhysicalDeviceChoicesUnit, RaysTakeTheHardwareWhereItIsAndTheComputeBvhWhereOnlyItsFeaturesAre)
{
    using Kataglyphis::RayTraversal;
    using Kataglyphis::rayTraversalFor;
    EXPECT_EQ(rayTraversalFor({ .hardware = true, .textureArrays = true, .bufferDeviceAddress = true }),
      RayTraversal::Hardware);
    EXPECT_EQ(rayTraversalFor({ .hardware = true, .textureArrays = true, .bufferDeviceAddress = true }, true),
      RayTraversal::ComputeBvh)
      << "the knob must let one device draw through both traversals";
    EXPECT_EQ(rayTraversalFor({ .hardware = false, .textureArrays = true, .bufferDeviceAddress = true }),
      RayTraversal::ComputeBvh);
    // The compute pass reads any mesh's texture and vertices at a hit, so neither feature is optional to it.
    EXPECT_EQ(
      rayTraversalFor({ .hardware = false, .textureArrays = false, .bufferDeviceAddress = true }), RayTraversal::None);
    EXPECT_EQ(
      rayTraversalFor({ .hardware = false, .textureArrays = true, .bufferDeviceAddress = false }), RayTraversal::None);
    EXPECT_EQ(rayTraversalFor({}, true), RayTraversal::None) << "the knob must not promise what the device lacks";
}

TEST(PhysicalDeviceChoicesUnit, EachRayTraversalLogsALineOfItsOwn)
{
    using Kataglyphis::RayTraversal;
    using Kataglyphis::rayTraversalLogLine;
    const std::string_view hardware = rayTraversalLogLine(RayTraversal::Hardware);
    const std::string_view compute = rayTraversalLogLine(RayTraversal::ComputeBvh);
    const std::string_view none = rayTraversalLogLine(RayTraversal::None);
    EXPECT_NE(hardware.find("acceleration structures"), std::string_view::npos);
    EXPECT_NE(compute.find("BVH"), std::string_view::npos);
    EXPECT_NE(none.find("off"), std::string_view::npos);
}

// The forward pass takes four samples only where its colour, its depth and the resolve's read of the depth all do.
TEST(PhysicalDeviceChoicesUnit, ForwardSamplesFallBackToOneWhereALimitLacksThem)
{
    using Kataglyphis::forwardSampleCount;
    constexpr vk::SampleCountFlagBits kOne = vk::SampleCountFlagBits::e1;
    constexpr vk::SampleCountFlagBits kFour = vk::SampleCountFlagBits::e4;
    vk::PhysicalDeviceLimits offered{};
    offered.framebufferColorSampleCounts = kOne | vk::SampleCountFlagBits::e2 | kFour | vk::SampleCountFlagBits::e8;
    offered.framebufferDepthSampleCounts = kOne | kFour;
    offered.sampledImageDepthSampleCounts = kOne | kFour;
    EXPECT_EQ(forwardSampleCount(4, offered), kFour);
    EXPECT_EQ(forwardSampleCount(1, offered), kOne);
    // The editor offers one and four, so any other count is none it asked for.
    for (const uint32_t odd : { 0U, 2U, 3U, 8U, 64U }) { EXPECT_EQ(forwardSampleCount(odd, offered), kOne) << odd; }

    for (vk::SampleCountFlags vk::PhysicalDeviceLimits::*limit :
      { &vk::PhysicalDeviceLimits::framebufferColorSampleCounts,
        &vk::PhysicalDeviceLimits::framebufferDepthSampleCounts,
        &vk::PhysicalDeviceLimits::sampledImageDepthSampleCounts }) {
        vk::PhysicalDeviceLimits lacking = offered;
        lacking.*limit = kOne | vk::SampleCountFlagBits::e2;
        EXPECT_EQ(forwardSampleCount(4, lacking), kOne) << "a limit without four samples was not asked";
    }
}

// The temporal mean reads single samples only where they lie at the standard places its weights assume.
TEST(PhysicalDeviceChoicesUnit, SamplesAreReadOnlyAtTheStandardPlaces)
{
    vk::PhysicalDeviceLimits limits{};
    limits.sampledImageColorSampleCounts = vk::SampleCountFlagBits::e1 | vk::SampleCountFlagBits::e4;
    limits.standardSampleLocations = VK_TRUE;
    EXPECT_TRUE(Kataglyphis::samplesCanBeRead(limits));
    limits.standardSampleLocations = VK_FALSE;
    EXPECT_FALSE(Kataglyphis::samplesCanBeRead(limits));
    limits.standardSampleLocations = VK_TRUE;
    limits.sampledImageColorSampleCounts = vk::SampleCountFlagBits::e1;
    EXPECT_FALSE(Kataglyphis::samplesCanBeRead(limits));
}

TEST(QueueFamilyIndicesUnit, CreatesNoQueueOnTheComputeFamily)
{
    using Kataglyphis::VulkanRendererInternals::QueueFamilyIndices;
    const QueueFamilyIndices separate{ .graphics_family = 0, .presentation_family = 1, .compute_family = 2 };
    EXPECT_EQ(separate.queueFamiliesToCreate(), (std::vector<uint32_t>{ 0U, 1U }));

    const QueueFamilyIndices shared{ .graphics_family = 0, .presentation_family = 0, .compute_family = 0 };
    EXPECT_EQ(shared.queueFamiliesToCreate(), (std::vector<uint32_t>{ 0U }));

    const QueueFamilyIndices present_first{ .graphics_family = 2, .presentation_family = 1, .compute_family = 3 };
    EXPECT_EQ(present_first.queueFamiliesToCreate(), (std::vector<uint32_t>{ 1U, 2U }));
}

}// namespace
