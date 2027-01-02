#pragma once

#include <algorithm>
#include <cctype>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "common/host_device_shared_vars.hpp"

namespace Kataglyphis {

enum class GpuSelectionMode : std::uint8_t { Auto, Dedicated, Integrated };

// typeRank compares first, so no capability lets a lower device type outrank a higher one.
struct PhysicalDeviceScore
{
    int typeRank;// 4 discrete, 3 integrated, 2 virtual, 1 other, 0 cpu: adapter.rs's rank() order
    uint32_t capability;// maxImageDimension2D, tie-break only
    friend auto operator<=>(const PhysicalDeviceScore &, const PhysicalDeviceScore &) = default;
};

inline auto parseGpuSelectionMode(std::string_view mode) -> GpuSelectionMode
{
    if (mode.empty()) { return GpuSelectionMode::Auto; }

    std::string lowered(mode);
    std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });

    if (lowered == "dedicated") { return GpuSelectionMode::Dedicated; }
    if (lowered == "integrated") { return GpuSelectionMode::Integrated; }

    return GpuSelectionMode::Auto;
}

inline auto gpuSelectionModeToString(GpuSelectionMode mode) -> const char *
{
    switch (mode) {
    case GpuSelectionMode::Dedicated:
        return "dedicated";
    case GpuSelectionMode::Integrated:
        return "integrated";
    case GpuSelectionMode::Auto:
    default:
        return "auto";
    }
}

inline auto matchesSelectionMode(const vk::PhysicalDeviceProperties &properties, GpuSelectionMode mode) -> bool
{
    switch (mode) {
    case GpuSelectionMode::Dedicated:
        return properties.deviceType == vk::PhysicalDeviceType::eDiscreteGpu;
    case GpuSelectionMode::Integrated:
        return properties.deviceType == vk::PhysicalDeviceType::eIntegratedGpu;
    case GpuSelectionMode::Auto:
    default:
        return true;
    }
}

// A device may support only the linear bit; requesting quads there fails vkCreateDevice outright.
constexpr bool shouldEnableComputeDerivativeGroupQuads(bool extensionPresent, vk::Bool32 quadsSupported)
{ return extensionPresent && quadsSupported == VK_TRUE; }

// What a device-loss breadcrumb writes: AMD's marker lands in memory per command buffer, NV's checkpoint per queue.
enum class BreadcrumbBackend : std::uint8_t { None, BufferMarker, Checkpoints };

// What the device lists, and the features it reports for the listed extensions that have one.
struct DeviceDiagnosticsOffer
{
    bool bufferMarker = false;
    bool checkpoints = false;
    bool deviceCoherentMemoryListed = false;
    vk::Bool32 deviceCoherentMemoryFeature = VK_FALSE;
    bool deviceFaultListed = false;
    vk::Bool32 deviceFaultFeature = VK_FALSE;
};

struct DeviceDiagnostics
{
    BreadcrumbBackend backend = BreadcrumbBackend::None;
    bool deviceCoherentMemory = false;
    bool deviceFault = false;
};

constexpr DeviceDiagnostics chooseDeviceDiagnostics(const DeviceDiagnosticsOffer &offer)
{
    DeviceDiagnostics chosen{};
    if (offer.bufferMarker) {
        chosen.backend = BreadcrumbBackend::BufferMarker;
    } else if (offer.checkpoints) {
        chosen.backend = BreadcrumbBackend::Checkpoints;
    }
    // Uncached device-coherent memory keeps the last markers out of the caches a hang strands them in.
    chosen.deviceCoherentMemory = chosen.backend == BreadcrumbBackend::BufferMarker && offer.deviceCoherentMemoryListed
                                  && offer.deviceCoherentMemoryFeature == VK_TRUE;
    // The fault query needs the deviceFault feature, so the extension alone buys nothing.
    chosen.deviceFault = offer.deviceFaultListed && offer.deviceFaultFeature == VK_TRUE;
    return chosen;
}

// Empty for a device that offers none of them, so its creation requests exactly what it did before.
inline std::vector<const char *> deviceDiagnosticExtensions(const DeviceDiagnostics &diagnostics)
{
    std::vector<const char *> extensions;
    if (diagnostics.backend == BreadcrumbBackend::BufferMarker) {
        extensions.push_back(VK_AMD_BUFFER_MARKER_EXTENSION_NAME);
    } else if (diagnostics.backend == BreadcrumbBackend::Checkpoints) {
        extensions.push_back(VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME);
    }
    if (diagnostics.deviceCoherentMemory) { extensions.push_back(VK_AMD_DEVICE_COHERENT_MEMORY_EXTENSION_NAME); }
    if (diagnostics.deviceFault) { extensions.push_back(VK_EXT_DEVICE_FAULT_EXTENSION_NAME); }
    return extensions;
}

constexpr const char *breadcrumbBackendName(BreadcrumbBackend backend)
{
    switch (backend) {
    case BreadcrumbBackend::BufferMarker:
        return VK_AMD_BUFFER_MARKER_EXTENSION_NAME;
    case BreadcrumbBackend::Checkpoints:
        return VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME;
    case BreadcrumbBackend::None:
    default:
        return "none";
    }
}

// The images and samplers a pipeline layout shows one stage, which the device's limits bound whether read or not.
struct StageTextures
{
    uint32_t sampledImages = 0;
    uint32_t samplers = 0;
    friend constexpr auto operator==(const StageTextures &, const StageTextures &) -> bool = default;
};

constexpr auto operator+(const StageTextures &a, const StageTextures &b) -> StageTextures
{ return { a.sampledImages + b.sampledImages, a.samplers + b.samplers }; }

constexpr auto countStageTextures(std::span<const vk::DescriptorSetLayoutBinding> bindings,
  vk::ShaderStageFlagBits stage) -> StageTextures
{
    StageTextures count;
    for (const vk::DescriptorSetLayoutBinding &binding : bindings) {
        if (!(binding.stageFlags & stage)) { continue; }
        const bool combined = binding.descriptorType == vk::DescriptorType::eCombinedImageSampler;
        if (combined || binding.descriptorType == vk::DescriptorType::eSampledImage) {
            count.sampledImages += binding.descriptorCount;
        }
        if (combined || binding.descriptorType == vk::DescriptorType::eSampler) {
            count.samplers += binding.descriptorCount;
        }
    }
    return count;
}

constexpr auto fitsStage(const StageTextures &count, const vk::PhysicalDeviceLimits &limits) -> bool
{
    return count.sampledImages <= limits.maxPerStageDescriptorSampledImages
           && count.samplers <= limits.maxPerStageDescriptorSamplers;
}

// Leaves a device what v3dv offers on a Raspberry Pi 5 (V3D 7.1.7, Mesa 26.2.7) of what the material passes ask for.
inline void limitToV3dv(vk::PhysicalDeviceFeatures &core,
  vk::PhysicalDeviceVulkan12Features &features12,
  vk::PhysicalDeviceLimits &limits)
{
    core.shaderInt64 = VK_FALSE;
    core.shaderSampledImageArrayDynamicIndexing = VK_FALSE;
    features12.shaderSampledImageArrayNonUniformIndexing = VK_FALSE;
    features12.descriptorIndexing = VK_FALSE;
    features12.runtimeDescriptorArray = VK_FALSE;
    features12.descriptorBindingPartiallyBound = VK_FALSE;
    limits.maxPerStageDescriptorSampledImages = std::min(limits.maxPerStageDescriptorSampledImages, 16U);
    limits.maxPerStageDescriptorSamplers = std::min(limits.maxPerStageDescriptorSamplers, 24U);
}

// How material shaders find their textures: by index into textures[], or in a descriptor set each draw brings.
enum class MaterialTextureIndexing : std::uint8_t { NonUniform, Uniform, DrawSet };

// forceUniform lets a device with both features draw the twins, so llvmpipe's goldens can create and compare them.
constexpr auto materialTextureIndexingFor(const vk::PhysicalDeviceFeatures &core,
  const vk::PhysicalDeviceVulkan12Features &features12,
  bool arraysFit,
  bool forceUniform = false) -> MaterialTextureIndexing
{
    // Either variant that indexes needs both features, and the whole arrays in the pipeline layout.
    if (core.shaderSampledImageArrayDynamicIndexing != VK_TRUE || features12.runtimeDescriptorArray != VK_TRUE
        || !arraysFit) {
        return MaterialTextureIndexing::DrawSet;
    }
    if (forceUniform || features12.shaderSampledImageArrayNonUniformIndexing != VK_TRUE) {
        return MaterialTextureIndexing::Uniform;
    }
    return MaterialTextureIndexing::NonUniform;
}

// The length of textures[] and textureSamplers[].
struct TextureSlots
{
    uint32_t count = 0;
    // Else every slot needs a texture, a scene's or not.
    bool mayStayUnwritten = false;
};

// The most slots, and the descriptors a stage and a set keep for everything else.
inline constexpr uint32_t kMostTextureSlots = 4096;
inline constexpr uint32_t kOtherDescriptors = 64;

// `atMost` lets a device with many slots draw with few.
constexpr auto textureSlotsFor(const vk::PhysicalDeviceVulkan12Features &features12,
  const vk::PhysicalDeviceLimits &limits,
  uint32_t atMost = kMostTextureSlots) -> TextureSlots
{
    constexpr uint32_t kFixed = MAX_TEXTURE_COUNT;
    if (features12.descriptorBindingPartiallyBound != VK_TRUE) {
        return { .count = kFixed, .mayStayUnwritten = false };
    }
    const uint32_t room = std::min({ limits.maxPerStageDescriptorSampledImages,
      limits.maxPerStageDescriptorSamplers,
      limits.maxPerStageResources / 2U,
      limits.maxDescriptorSetSampledImages,
      limits.maxDescriptorSetSamplers });
    const uint32_t count = std::min({ room - std::min(room, kOtherDescriptors), atMost, kMostTextureSlots });
    return { .count = std::max(count, kFixed), .mayStayUnwritten = true };
}

// The way of the light SSAO hides is one image too many where a stage also brings a draw's own textures.
constexpr auto bindsHiddenWay(MaterialTextureIndexing indexing) -> bool
{ return indexing != MaterialTextureIndexing::DrawSet; }

// The one log line device selection writes about the choice.
constexpr auto materialTextureIndexingLogLine(MaterialTextureIndexing indexing) -> const char *
{
    switch (indexing) {
    case MaterialTextureIndexing::NonUniform:
        return "Material shaders: non-uniform texture indexing";
    case MaterialTextureIndexing::Uniform:
        return "Material shaders: the uniform-index variant, without shaderSampledImageArrayNonUniformIndexing (a "
               "slot varying within one draw may sample the wrong texture)";
    case MaterialTextureIndexing::DrawSet:
    default:
        return "Material shaders: one texture set per draw, as the device lacks shaderSampledImageArrayDynamicIndexing "
               "or room for the texture arrays in one stage; ray and path tracing, which need the arrays, are off";
    }
}

// How a scene's draws can come from the GPU: a call that reads its own count, one that reads every record, or neither.
enum class IndirectDraws : std::uint8_t { None, Whole, Counted };

// A record names its mesh by its first instance; a call's draws share their textures. The switches imitate lesser devices.
constexpr auto indirectDrawsFor(const vk::PhysicalDeviceFeatures &core,
  const vk::PhysicalDeviceVulkan12Features &features12,
  MaterialTextureIndexing textures,
  bool withoutCount = false,
  bool without = false) -> IndirectDraws
{
    if (without || core.multiDrawIndirect != VK_TRUE || core.drawIndirectFirstInstance != VK_TRUE
        || features12.bufferDeviceAddress != VK_TRUE || textures == MaterialTextureIndexing::DrawSet) {
        return IndirectDraws::None;
    }
    return withoutCount || features12.drawIndirectCount != VK_TRUE ? IndirectDraws::Whole : IndirectDraws::Counted;
}

constexpr auto indirectDrawsLogLine(IndirectDraws draws) -> const char *
{
    switch (draws) {
    case IndirectDraws::Counted:
        return "Occlusion culling: indirect draws that read their count";
    case IndirectDraws::Whole:
        return "Occlusion culling: indirect draws of every record, without drawIndirectCount";
    case IndirectDraws::None:
    default:
        return "Occlusion culling: not on this device, which lacks multiDrawIndirect, drawIndirectFirstInstance, "
               "bufferDeviceAddress or an indexable texture array";
    }
}

// "<stem>.<entry>.spv" becomes "<stem>_uniform_index.<entry>.spv" or "<stem>_draw_textures.<entry>.spv".
inline auto materialShaderPath(std::string_view spvPath, MaterialTextureIndexing indexing) -> std::string
{
    constexpr std::string_view kExtension = ".spv";
    std::string path(spvPath);
    if (indexing == MaterialTextureIndexing::NonUniform || !path.ends_with(kExtension)) { return path; }
    const std::size_t entryEnd = path.size() - kExtension.size();
    const std::size_t entryDot = entryEnd == 0 ? std::string::npos : path.rfind('.', entryEnd - 1);
    // npos + 1 wraps to 0: a bare file name starts the string.
    const std::size_t nameStart = path.find_last_of("/\\") + 1;
    if (entryDot == std::string::npos || entryDot <= nameStart) { return path; }
    return path.insert(entryDot, indexing == MaterialTextureIndexing::DrawSet ? "_draw_textures" : "_uniform_index");
}

// Who walks the scene for the ray-traced mode and the path tracer: the hardware, a compute pass, or nobody.
enum class RayTraversal : std::uint8_t { None, ComputeBvh, Hardware };

struct RayTraversalOffer
{
    bool hardware = false;// the ray-tracing extensions and every feature their shaders need
    bool textureArrays = false;// non-uniform indexing into runtime-sized texture arrays, which fit its limits
    bool bufferDeviceAddress = false;
};

// forceCompute makes a device with the hardware path take the compute pass, so one device can compare both.
constexpr auto rayTraversalFor(const RayTraversalOffer &offer, bool forceCompute = false) -> RayTraversal
{
    if (offer.hardware && !forceCompute) { return RayTraversal::Hardware; }
    // A hit's material is any of the scene's, and its vertices are read through their addresses.
    return offer.textureArrays && offer.bufferDeviceAddress ? RayTraversal::ComputeBvh : RayTraversal::None;
}

// The one log line device selection writes about the choice.
constexpr auto rayTraversalLogLine(RayTraversal traversal) -> const char *
{
    switch (traversal) {
    case RayTraversal::Hardware:
        return "Ray and path tracing: the device's acceleration structures";
    case RayTraversal::ComputeBvh:
        return "Ray and path tracing: compute passes over a BVH built on the CPU";
    case RayTraversal::None:
    default:
        return "Ray and path tracing: off, as the device lacks non-uniform indexing into the texture arrays or buffer "
               "device addresses";
    }
}

// Clamped per VUID-VkSamplerCreateInfo-anisotropyEnable-01071; a fixed 16x keeps texture quality equal across GPUs.
constexpr float resolveMaxAnisotropy(bool anisotropyEnabled, float deviceLimit)
{ return anisotropyEnabled ? std::clamp(16.0F, 1.0F, deviceLimit) : 1.0F; }

// What the forward pass's targets take of the samples asked for, or 1: its depth is sampled too, by the resolve.
constexpr auto forwardSampleCount(uint32_t wanted, const vk::PhysicalDeviceLimits &limits) -> vk::SampleCountFlagBits
{
    constexpr vk::SampleCountFlagBits kMultisampled = vk::SampleCountFlagBits::e4;
    if (wanted != static_cast<uint32_t>(kMultisampled)) { return vk::SampleCountFlagBits::e1; }
    const vk::SampleCountFlags offered =
      limits.framebufferColorSampleCounts & limits.framebufferDepthSampleCounts & limits.sampledImageDepthSampleCounts;
    return (offered & kMultisampled) ? kMultisampled : vk::SampleCountFlagBits::e1;
}

// Whether a shader may read four colour samples, each at the place temporal.slang takes it to lie.
constexpr auto samplesCanBeRead(const vk::PhysicalDeviceLimits &limits) -> bool
{
    return limits.standardSampleLocations == VK_TRUE
           && static_cast<bool>(limits.sampledImageColorSampleCounts & vk::SampleCountFlagBits::e4);
}

inline auto scorePhysicalDevice(const vk::PhysicalDeviceProperties &properties) -> PhysicalDeviceScore
{
    int type_rank = 0;

    switch (properties.deviceType) {
    case vk::PhysicalDeviceType::eDiscreteGpu:
        type_rank = 4;
        break;
    case vk::PhysicalDeviceType::eIntegratedGpu:
        type_rank = 3;
        break;
    case vk::PhysicalDeviceType::eVirtualGpu:
        type_rank = 2;
        break;
    case vk::PhysicalDeviceType::eCpu:
        type_rank = 0;
        break;
    default:
        type_rank = 1;
        break;
    }

    return PhysicalDeviceScore{ type_rank, properties.limits.maxImageDimension2D };
}

}// namespace Kataglyphis
