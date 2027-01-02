module;

#include "renderer/MaterialPassBindings.hpp"
#include "renderer/SwapChainDetails.hpp"
#include <cstdint>

#include "common/ExtensionSupport.hpp"
#include "common/Utilities.hpp"
#include "environment.hpp"
#include "file_read.hpp"
#include "scene/TextureFit.hpp"
#include "shared/util/CacheFile.hpp"
#include "spdlog/spdlog.h"
#include "vulkan_base/PhysicalDeviceChoices.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>

module kataglyphis.vulkan.device;

import kataglyphis.shared.util.resource_paths;
import kataglyphis.shared.util.utf8_path;
import kataglyphis.vulkan.adapter_choices;
import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.upload_route;

namespace {

auto readGpuSelectionFromEnvironment() -> std::string
{ return antfrastructure::environment::variable("KATAGLYPHIS_VK_GPU").value_or(""); }

// Per user: Program Files is read-only, and the cwd of a shortcut is no place for state; empty when there is none.
auto pipelineCacheFilePath() -> std::filesystem::path
{
    const auto directory = Kataglyphis::Shared::userCacheDirectory();
    if (!directory.has_value()) { return {}; }
    return *directory / "kataglyphis_pipeline.cache";
}

// Empty without VK_EXT_pci_bus_info, whose properties need no enabled extension.
auto readPciBusId(vk::PhysicalDevice device) -> std::string
{
    const auto [listed, extensions] =
      Kataglyphis::vkEnumerate<vk::ExtensionProperties>([&](std::uint32_t *count, vk::ExtensionProperties *entries) {
          return device.enumerateDeviceExtensionProperties(nullptr, count, entries);
      });
    if (listed != vk::Result::eSuccess
        || !Kataglyphis::supportsExtension(extensions, VK_EXT_PCI_BUS_INFO_EXTENSION_NAME)) {
        return {};
    }
    vk::PhysicalDevicePCIBusInfoPropertiesEXT pci{};
    vk::PhysicalDeviceProperties2 properties{};
    properties.pNext = &pci;
    device.getProperties2(&properties);
    return Kataglyphis::pciBusId(pci);
}

// Far more than a driver writes for these pipelines: only a damaged file is larger, and it must not fill the memory.
constexpr std::uintmax_t kMaxPipelineCacheBytes = std::uintmax_t{ 256 } * 1024U * 1024U;

}// namespace

const std::vector<const char *> device_extensions = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };

const std::vector<const char *> device_extensions_for_raytracing = { VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
    VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
    VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME,
    VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
    VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME,
    VK_KHR_SPIRV_1_4_EXTENSION_NAME,
    VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME,
    VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME,
    VK_KHR_RAY_QUERY_EXTENSION_NAME };

Kataglyphis::VulkanDevice::VulkanDevice(Unbuilt /*tag*/,
  const std::shared_ptr<VulkanInstance> &in_instance,
  vk::SurfaceKHR in_surface)
  : instance(in_instance), surface(in_surface)
{}

Kataglyphis::VulkanDevice::VulkanDevice(const std::shared_ptr<VulkanInstance> &in_instance, vk::SurfaceKHR in_surface)
  : VulkanDevice(Unbuilt{}, in_instance, in_surface)
{
    if (const std::string refusal = build({}); !refusal.empty()) { vkFail(refusal); }
}

auto Kataglyphis::VulkanDevice::createOn(const std::shared_ptr<VulkanInstance> &instance,
  vk::SurfaceKHR surface,
  std::string_view relaunchName) -> NamedDevice
{
    // Not make_shared, which cannot reach the private constructor.
    std::shared_ptr<VulkanDevice> device(new VulkanDevice(Unbuilt{}, instance, surface));
    std::string refusal = relaunchName.empty() ? std::string("no adapter is named") : device->build(relaunchName);
    if (!refusal.empty()) { device.reset(); }
    return NamedDevice{ .device = std::move(device), .refusal = std::move(refusal) };
}

auto Kataglyphis::VulkanDevice::build(std::string_view relaunchName) -> std::string
{
    if (std::string refusal = get_physical_device(relaunchName); !refusal.empty()) { return refusal; }
    if (std::string refusal = create_logical_device(); !refusal.empty()) { return refusal; }
    create_pipeline_cache();
    return {};
}

void Kataglyphis::VulkanDevice::makeCurrent() const
{
    VULKAN_HPP_DEFAULT_DISPATCHER.init(logical_device);
    debug::deviceLoaded(logical_device);
}

auto Kataglyphis::VulkanDevice::getSwapchainDetails() -> Kataglyphis::VulkanRendererInternals::SwapChainDetails
{ return getSwapchainDetails(physical_device); }

// The surface goes after the device that presented to it; the instance member, released last, outlives both.
Kataglyphis::VulkanDevice::~VulkanDevice()
{
    if (logical_device) {
        // The pipeline cache must be saved while the device that created it still exists.
        save_and_destroy_pipeline_cache();
        // The allocator outlives every allocation but must go before the logical device.
        allocator.cleanUp();
        logical_device.destroy();
    }
    if (surface) { instance->getVulkanInstance().destroySurfaceKHR(surface); }
}

void Kataglyphis::VulkanDevice::create_pipeline_cache()
{
    std::vector<char> initial_data;
    const std::filesystem::path cache_file = pipelineCacheFilePath();
    if (cache_file.empty()) {
        spdlog::warn("No per-user cache directory (HOME/LOCALAPPDATA unset); the pipeline cache is not kept.");
    } else if (antfrastructure::file_read::file_exists(cache_file)) {
        if (auto saved = Shared::readCacheFile(cache_file, kMaxPipelineCacheBytes); saved.has_value()) {
            initial_data = std::move(*saved);
        } else {
            spdlog::warn("The pipeline cache file '{}' is unreadable or over {} bytes; starting with an empty cache.",
              Shared::utf8PathText(cache_file),
              kMaxPipelineCacheBytes);
        }
    }

    vk::PipelineCacheCreateInfo pipeline_cache_create_info{};
    pipeline_cache_create_info.initialDataSize = initial_data.size();
    pipeline_cache_create_info.pInitialData = initial_data.empty() ? nullptr : initial_data.data();

    // The pointer overloads return the failure; the enhanced ones assert before the checks below.
    vk::PipelineCache created{};
    vk::Result cache_result = logical_device.createPipelineCache(&pipeline_cache_create_info, nullptr, &created);
    if (cache_result != vk::Result::eSuccess && !initial_data.empty()) {
        // Stale on-disk data (say, after a driver update) must never be fatal: retry once empty.
        spdlog::warn("Creating the pipeline cache from '{}' failed (result {}); retrying with an empty cache.",
          Shared::utf8PathText(cache_file),
          static_cast<int>(cache_result));
        pipeline_cache_create_info.initialDataSize = 0;
        pipeline_cache_create_info.pInitialData = nullptr;
        cache_result = logical_device.createPipelineCache(&pipeline_cache_create_info, nullptr, &created);
    }

    if (cache_result != vk::Result::eSuccess) {
        spdlog::warn("Failed to create a Vulkan pipeline cache (result {}); continuing without one.",
          static_cast<int>(cache_result));
        pipeline_cache = nullptr;
        return;
    }

    pipeline_cache = created;
    debug::nameObject(logical_device, pipeline_cache, "pipeline cache");
    if (initial_data.empty()) {
        spdlog::info(
          "Created an empty Vulkan pipeline cache (no cache file at '{}').", Shared::utf8PathText(cache_file));
    } else {
        spdlog::info("Created Vulkan pipeline cache seeded with {} bytes from '{}'.",
          initial_data.size(),
          Shared::utf8PathText(cache_file));
    }
}

void Kataglyphis::VulkanDevice::save_and_destroy_pipeline_cache()
{
    if (!pipeline_cache) { return; }

    // Two calls, as for any vkGet* with a count: the size, then the bytes. eIncomplete asks again.
    auto [cache_data_result, cache_bytes] = vkEnumerate<uint8_t, size_t>(
      [&](size_t *size, uint8_t *bytes) { return logical_device.getPipelineCacheData(pipeline_cache, size, bytes); });
    const bool cache_data_ok = cache_data_result == vk::Result::eSuccess;
    const std::filesystem::path cache_file = pipelineCacheFilePath();
    if (cache_data_ok && !cache_bytes.empty() && !cache_file.empty()) {
        const std::string failure =
          Shared::writeCacheFile(cache_file, std::as_bytes(std::span(cache_bytes.data(), cache_bytes.size())));
        if (failure.empty()) {
            spdlog::info("Persisted Vulkan pipeline cache ({} bytes) to '{}'.",
              cache_bytes.size(),
              Shared::utf8PathText(cache_file));
        } else {
            spdlog::warn("Pipeline cache not persisted to '{}': {}.", Shared::utf8PathText(cache_file), failure);
        }
    } else if (cache_data_result != vk::Result::eSuccess) {
        spdlog::warn("vkGetPipelineCacheData failed (result {}). Pipeline cache not persisted.",
          static_cast<int>(cache_data_result));
    }

    logical_device.destroyPipelineCache(pipeline_cache);
    pipeline_cache = nullptr;
}

auto Kataglyphis::VulkanDevice::getQueueFamilies() -> Kataglyphis::VulkanRendererInternals::QueueFamilyIndices
{ return getQueueFamilies(physical_device); }

auto Kataglyphis::VulkanDevice::get_physical_device(std::string_view relaunchName) -> std::string
{
    const GpuSelectionMode selection_mode = parseGpuSelectionMode(readGpuSelectionFromEnvironment());
    const std::optional<std::string> requested =
      adapterRequestName(std::nullopt, antfrastructure::environment::variable(std::string(kAdapterEnv)));

    std::vector<vk::PhysicalDevice> device_list =
      vkCheck(instance->getVulkanInstance().enumeratePhysicalDevices(), "Failed to enumerate Vulkan physical devices!");
    if (device_list.empty()) { spdlog::error("Can not find GPU's that support Vulkan Instance!"); }

    adapter_list.clear();
    for (std::size_t index = 0; index < device_list.size(); ++index) {
        const vk::PhysicalDeviceProperties properties = device_list[index].getProperties();
        AdapterEntry entry{};
        // Vulkan has no driver name in the core properties; a nameless device is labelled by its PCI ids alone.
        entry.label = adapterLabel(properties.deviceName.data(), properties.vendorID, properties.deviceID, {});
        entry.pciBusId = readPciBusId(device_list[index]);
        entry.type = adapterClassOf(properties.deviceType);
        entry.score = scorePhysicalDevice(properties);
        entry.unusableReason = unusable_reason(device_list[index]);
        adapter_list.push_back(std::move(entry));
    }
    nameAdapterEntries(adapter_list);
    for (std::size_t index = 0; index < adapter_list.size(); ++index) {
        const AdapterEntry &entry = adapter_list[index];
        spdlog::log(entry.usable() ? spdlog::level::info : spdlog::level::warn,
          "Adapter {}: {} [{}]{}{}{}{}",
          index,
          entry.entryLabel,
          adapterClassName(entry.type),
          entry.pciBusId.empty() ? "" : ", PCI ",
          entry.pciBusId,
          entry.usable() ? "" : ", unusable: ",
          entry.unusableReason);
    }

    std::optional<AdapterChoice> choice;
    if (relaunchName.empty()) {
        choice = chooseAdapter(adapter_list, requested, selection_mode);
        if (!choice.has_value()) {
            return "Failed to find a suitable Vulkan physical device: one needs graphics and present queues, "
                   "VK_KHR_swapchain, Vulkan 1.3 dynamic rendering + synchronization2, timeline semaphores and "
                   "imageCubeArray (the adapter lines above name what each lacks).";
        }
    } else {
        const NamedAdapter named = namedAdapter(adapter_list, relaunchName);
        if (!named.index.has_value()) { return named.refusal; }
        choice = AdapterChoice{ .index = *named.index };
    }
    adapter_request_unmatched = choice->unmatchedRequest;
    if (choice->unmatchedRequest) {
        spdlog::warn("No usable adapter matches '{}'; choosing automatically", requested.value_or(std::string{}));
    } else if (choice->standIn) {
        spdlog::warn(
          "The card '{}' names is gone or unusable; taking an identical one", requested.value_or(std::string{}));
    } else if (choice->unmatchedMode) {
        spdlog::warn(
          "No suitable Vulkan GPU matching selection mode '{}' found. Falling back to auto device selection.",
          gpuSelectionModeToString(selection_mode));
    }
    adapter_in_use = choice->index;
    physical_device = device_list[adapter_in_use];
    device_properties = physical_device.getProperties();

    spdlog::info("Selected Vulkan physical device: {} ({})",
      device_properties.deviceName.data(),
      adapterClassName(adapter_list[adapter_in_use].type));
    spdlog::info("Vulkan GPU selection mode: {}", gpuSelectionModeToString(selection_mode));

    vk::PhysicalDeviceVulkan13Properties vulkan13_properties{};
    vk::PhysicalDeviceVulkan11Properties vulkan11_properties{};
    vulkan11_properties.pNext = &vulkan13_properties;
    vk::PhysicalDeviceProperties2 properties2{};
    properties2.pNext = &vulkan11_properties;
    physical_device.getProperties2(&properties2);
    maxMultiviewViewCount = vulkan11_properties.maxMultiviewViewCount;
    maxBufferBytes = std::min(vulkan11_properties.maxMemoryAllocationSize, vulkan13_properties.maxBufferSize);
    spdlog::default_logger_raw()->log(
      spdlog::level::info, std::string("Device maxMultiviewViewCount: ") + std::to_string(maxMultiviewViewCount));
    return {};
}

vk::DeviceSize Kataglyphis::VulkanDevice::freeDeviceMemory() const
{
    const VkPhysicalDeviceMemoryProperties *memory = nullptr;
    vmaGetMemoryProperties(getVmaAllocator(), &memory);
    std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets{};
    vmaGetHeapBudgets(getVmaAllocator(), budgets.data());
    vk::DeviceSize free = 0;
    for (uint32_t heap = 0; heap < memory->memoryHeapCount; ++heap) {
        if ((memory->memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) == 0) { continue; }
        const VmaBudget &budget = budgets.at(heap);
        free = std::max(free, budget.budget - std::min(budget.budget, budget.usage));
    }
    return free;
}

auto Kataglyphis::VulkanDevice::create_logical_device() -> std::string
{
    // get the queue family indices for the chosen physical device
    Kataglyphis::VulkanRendererInternals::QueueFamilyIndices const indices = getQueueFamilies();

    // Zero timestamp bits means no vkCmdWriteTimestamp on this queue; GPU timing keys off it.
    {
        std::vector<vk::QueueFamilyProperties> const queue_family_props = physical_device.getQueueFamilyProperties();
        if (indices.graphics_family >= 0 && static_cast<size_t>(indices.graphics_family) < queue_family_props.size()) {
            graphics_queue_timestamp_valid_bits =
              queue_family_props[static_cast<size_t>(indices.graphics_family)].timestampValidBits;
            graphics_family_supports_compute =
              static_cast<bool>(queue_family_props[static_cast<size_t>(indices.graphics_family)].queueFlags
                                & vk::QueueFlagBits::eCompute);
        }
    }

    std::vector<vk::DeviceQueueCreateInfo> queue_create_infos;
    std::vector<uint32_t> const queue_family_indices = indices.queueFamiliesToCreate();
    std::vector<float> queue_priorities(queue_family_indices.size(), 1.0F);
    queue_create_infos.reserve(queue_family_indices.size());

    std::size_t priority_index = 0;
    for (uint32_t const queue_family_index : queue_family_indices) {
        vk::DeviceQueueCreateInfo queue_create_info{};
        queue_create_info.queueFamilyIndex = queue_family_index;// the index of the family to create a queue from
        queue_create_info.queueCount = 1;// number of queues to create
        queue_create_info.pQueuePriorities =
          &queue_priorities[priority_index];// Vulkan schedules multiple queues by priority (1 = highest)

        queue_create_infos.push_back(queue_create_info);
        ++priority_index;
    }

    vk::PhysicalDeviceVulkan13Features available_features13{};
    available_features13.pNext = nullptr;

    vk::PhysicalDeviceVulkan12Features available_features12{};
    available_features12.pNext = &available_features13;

    vk::PhysicalDeviceVulkan11Features available_features11{};
    available_features11.pNext = &available_features12;

    vk::PhysicalDeviceFeatures2 available_features2{};
    available_features2.pNext = &available_features11;
    physical_device.getFeatures2(&available_features2);
    // A test knob: from here on the device has a Raspberry Pi 5's features and limits, and enables none beyond them.
    if (antfrastructure::environment::flag("KATAGLYPHIS_FORCE_V3DV_LIMITS")) {
        limitToV3dv(available_features2.features, available_features12, device_properties.limits);
        spdlog::info("KATAGLYPHIS_FORCE_V3DV_LIMITS: the device counts as one with v3dv's features and limits.");
    }

    // --ENABLE RAY TRACING PIPELINE
    vk::PhysicalDeviceRayTracingPipelineFeaturesKHR ray_tracing_pipeline_features{};
    ray_tracing_pipeline_features.pNext = nullptr;

    // -- ENABLE ACCELERATION STRUCTURES
    vk::PhysicalDeviceAccelerationStructureFeaturesKHR acceleration_structure_features{};
    acceleration_structure_features.pNext = &ray_tracing_pipeline_features;

    vk::PhysicalDeviceVulkan13Features features13{};
    features13.shaderDemoteToHelperInvocation = available_features13.shaderDemoteToHelperInvocation;
    // Always VK_TRUE here: unusable_reason() rejected every device lacking either.
    features13.dynamicRendering = available_features13.dynamicRendering;
    features13.synchronization2 = available_features13.synchronization2;
    // Chains the ray-tracing structs only in the hardware-RT block: they must not ride along for unenabled extensions.
    features13.pNext = nullptr;

    vk::PhysicalDeviceRayQueryFeaturesKHR rayQueryFeature{};
    rayQueryFeature.pNext = &features13;

    vk::PhysicalDeviceRayQueryFeaturesKHR availableRayQueryFeature{};

    vk::PhysicalDeviceRayTracingPipelineFeaturesKHR availableRayTracingPipelineFeatures{};
    availableRayTracingPipelineFeatures.pNext = &availableRayQueryFeature;

    vk::PhysicalDeviceAccelerationStructureFeaturesKHR availableAccelerationStructureFeatures{};
    availableAccelerationStructureFeatures.pNext = &availableRayTracingPipelineFeatures;

    vk::PhysicalDeviceComputeShaderDerivativesFeaturesKHR availableComputeDerivativeFeatures{};
    availableComputeDerivativeFeatures.pNext = &availableAccelerationStructureFeatures;

    vk::PhysicalDeviceFeatures2 availableRayTracingFeatures2{};
    availableRayTracingFeatures2.pNext = &availableComputeDerivativeFeatures;
    physical_device.getFeatures2(&availableRayTracingFeatures2);

    vk::PhysicalDeviceVulkan12Features features12{};
    features12.pNext = &features13;
    features12.bufferDeviceAddress = available_features12.bufferDeviceAddress;
    features12.scalarBlockLayout = available_features12.scalarBlockLayout;
    features12.descriptorIndexing = available_features12.descriptorIndexing;
    features12.runtimeDescriptorArray = available_features12.runtimeDescriptorArray;
    features12.descriptorBindingPartiallyBound = available_features12.descriptorBindingPartiallyBound;
    features12.shaderSampledImageArrayNonUniformIndexing =
      available_features12.shaderSampledImageArrayNonUniformIndexing;
    // Always VK_TRUE here: unusable_reason() rejected every device without it; the upload queue counts its fills on it.
    features12.timelineSemaphore = available_features12.timelineSemaphore;
    features12.drawIndirectCount = available_features12.drawIndirectCount;

    vk::PhysicalDeviceVulkan11Features features11{};
    features11.pNext = &features12;
    features11.multiview = available_features11.multiview;
    // Slang emits the DrawParameters capability for SV_PrimitiveID in fragment shaders.
    features11.shaderDrawParameters = available_features11.shaderDrawParameters;

    vk::PhysicalDeviceFeatures2 features2{};
    // This link carries every features11/12/13 and ray-tracing bit to vkCreateDevice; without it they vanish silently.
    features2.pNext = &features11;
    features2.features.samplerAnisotropy = available_features2.features.samplerAnisotropy;
    // The material texture arrays are indexed by a variable slot, which Vulkan allows only with this feature on.
    features2.features.shaderSampledImageArrayDynamicIndexing =
      available_features2.features.shaderSampledImageArrayDynamicIndexing;
    features2.features.geometryShader = available_features2.features.geometryShader;
    features2.features.fragmentStoresAndAtomics = available_features2.features.fragmentStoresAndAtomics;
    features2.features.logicOp = available_features2.features.logicOp;
    // The shadow pass pancakes casters with depth clamp; a device without it clips them instead.
    features2.features.depthClamp = available_features2.features.depthClamp;
    // Selection rejects a device without it: the punctual lights' cube shadow maps are one cube-array view.
    features2.features.imageCubeArray = available_features2.features.imageCubeArray;
    // indirectDrawsFor picks what the occlusion culling draws with from these two and drawIndirectCount.
    features2.features.multiDrawIndirect = available_features2.features.multiDrawIndirect;
    features2.features.drawIndirectFirstInstance = available_features2.features.drawIndirectFirstInstance;
    // OxidANT's loader hands a KTX2 over as blocks only in a family blockSupport counts, which needs its feature on.
    features2.features.textureCompressionBC = available_features2.features.textureCompressionBC;
    features2.features.textureCompressionETC2 = available_features2.features.textureCompressionETC2;
    features2.features.textureCompressionASTC_LDR = available_features2.features.textureCompressionASTC_LDR;
    features2.features.robustBufferAccess = VK_FALSE;

    std::vector<const char *> extensions(device_extensions);

    // Query available extensions for the physical device
    auto [available_extensions_result, availableExtensions] =
      vkEnumerate<vk::ExtensionProperties>([&](uint32_t *count, vk::ExtensionProperties *entries) {
          return physical_device.enumerateDeviceExtensionProperties(nullptr, count, entries);
      });
    if (available_extensions_result != vk::Result::eSuccess) {
        spdlog::warn(
          "vkEnumerateDeviceExtensionProperties failed for device '{}' (result {}); treating as no "
          "supported extensions.",
          device_properties.deviceName.data(),
          static_cast<int>(available_extensions_result));
    }

    const bool hasBufferDeviceAddressFeature = available_features12.bufferDeviceAddress == VK_TRUE;
    deviceSupportsBufferDeviceAddress = hasBufferDeviceAddressFeature;
    deviceSupportsDepthClamp = available_features2.features.depthClamp == VK_TRUE;
    deviceSupportsImageCubeArray = available_features2.features.imageCubeArray == VK_TRUE;
    deviceSupportsSamplerAnisotropy = available_features2.features.samplerAnisotropy == VK_TRUE;
    // A test knob: llvmpipe has both indexing features, and only this makes it create and draw the twins.
    const bool forceUniformTextureIndex = antfrastructure::environment::flag("KATAGLYPHIS_FORCE_UNIFORM_TEXTURE_INDEX");
    const bool textureArraysFit =
      fitsStage(VulkanRendererInternals::indexedMaterialPassTextures(), device_properties.limits);
    deviceMaterialTextureIndexing = materialTextureIndexingFor(
      available_features2.features, available_features12, textureArraysFit, forceUniformTextureIndex);
    spdlog::info("{}", materialTextureIndexingLogLine(deviceMaterialTextureIndexing));
    if (deviceMaterialTextureIndexing != MaterialTextureIndexing::DrawSet) {
        // A test knob, for what a scene past the end draws.
        const std::string knob = antfrastructure::environment::variable("KATAGLYPHIS_TEXTURE_SLOTS").value_or("");
        uint32_t at_most = kMostTextureSlots;
        std::from_chars(knob.data(), knob.data() + knob.size(), at_most);
        deviceTextureSlots = textureSlotsFor(available_features12, device_properties.limits, at_most);
        spdlog::info("Texture slots: {}{}",
          deviceTextureSlots.count,
          deviceTextureSlots.mayStayUnwritten ? ""
                                              : ", all written, as the device lacks descriptorBindingPartiallyBound");
    }
    deviceIndirectDraws = indirectDrawsFor(available_features2.features,
      available_features12,
      deviceMaterialTextureIndexing,
      antfrastructure::environment::flag("KATAGLYPHIS_NO_DRAW_COUNT"),
      antfrastructure::environment::flag("KATAGLYPHIS_NO_INDIRECT_DRAWS"));
    spdlog::info("{}", indirectDrawsLogLine(deviceIndirectDraws));
    deviceMaxSamplerAnisotropy = device_properties.limits.maxSamplerAnisotropy;
    blockSupport = blockSupportFrom(available_features2.features,
      device_properties.limits.maxImageDimension2D,
      [this](vk::Format format) { return physical_device.getFormatProperties(format).optimalTilingFeatures; });
    spdlog::info("Block-compressed textures sampled: BC {}, ETC2 {}, ASTC 4x4 {}",
      blockSupport.bc,
      blockSupport.etc2,
      blockSupport.astc);
    const bool hasRequiredDescriptorIndexingFeatures =
      available_features12.descriptorIndexing == VK_TRUE && available_features12.runtimeDescriptorArray == VK_TRUE
      && available_features12.shaderSampledImageArrayNonUniformIndexing == VK_TRUE;

    spdlog::default_logger_raw()->log(spdlog::level::info,
      std::string("Feature support: bufferDeviceAddress=") + (hasBufferDeviceAddressFeature ? "true" : "false")
        + ", descriptorIndexing=" + (available_features12.descriptorIndexing == VK_TRUE ? "true" : "false")
        + ", runtimeDescriptorArray=" + (available_features12.runtimeDescriptorArray == VK_TRUE ? "true" : "false")
        + ", sampledImageArrayNonUniformIndexing="
        + (available_features12.shaderSampledImageArrayNonUniformIndexing == VK_TRUE ? "true" : "false")
        + ", sampledImageArrayDynamicIndexing="
        + (available_features2.features.shaderSampledImageArrayDynamicIndexing == VK_TRUE ? "true" : "false")
        + ", robustBufferAccess=" + (available_features2.features.robustBufferAccess == VK_TRUE ? "true" : "false"));

    for (const char *extensionName : device_extensions_for_raytracing) {
        if (!supportsExtension(availableExtensions, extensionName)) {
            deviceSupportsHardwareAcceleratedRRT = false;
            spdlog::default_logger_raw()->log(
              spdlog::level::info, std::string("Required extension not supported: ") + extensionName);
        }
    }

    if (deviceSupportsHardwareAcceleratedRRT && !hasRequiredDescriptorIndexingFeatures) {
        deviceSupportsHardwareAcceleratedRRT = false;
        spdlog::info(
          "Required Vulkan 1.2 descriptor indexing features are not supported; disabling hardware ray tracing path.");
    }

    // The traced shaders have no draw to bring them a set, so they index the arrays or do not run.
    if (deviceSupportsHardwareAcceleratedRRT && deviceMaterialTextureIndexing == MaterialTextureIndexing::DrawSet) {
        deviceSupportsHardwareAcceleratedRRT = false;
        spdlog::info("The texture arrays cannot be indexed; disabling hardware ray tracing path.");
    }

    if (deviceSupportsHardwareAcceleratedRRT && !hasBufferDeviceAddressFeature) {
        deviceSupportsHardwareAcceleratedRRT = false;
        spdlog::info("bufferDeviceAddress feature is not supported; disabling hardware ray tracing path.");
    }

    const bool hasMaintenance4Feature = available_features13.maintenance4 == VK_TRUE;

    const bool hasRequiredRayTracingFeatures = availableAccelerationStructureFeatures.accelerationStructure == VK_TRUE
                                               && availableRayTracingPipelineFeatures.rayTracingPipeline == VK_TRUE
                                               && availableRayQueryFeature.rayQuery == VK_TRUE;

    if (deviceSupportsHardwareAcceleratedRRT && !hasRequiredRayTracingFeatures) {
        deviceSupportsHardwareAcceleratedRRT = false;
        spdlog::default_logger_raw()->log(spdlog::level::info,
          std::string("Required ray tracing features are not fully supported (accelerationStructure=")
            + (availableAccelerationStructureFeatures.accelerationStructure == VK_TRUE ? "true" : "false")
            + ", rayTracingPipeline="
            + (availableRayTracingPipelineFeatures.rayTracingPipeline == VK_TRUE ? "true" : "false")
            + ", rayQuery=" + (availableRayQueryFeature.rayQuery == VK_TRUE ? "true" : "false")
            + "); disabling hardware ray tracing path.");
    }

    if (deviceSupportsHardwareAcceleratedRRT && !hasMaintenance4Feature) {
        deviceSupportsHardwareAcceleratedRRT = false;
        spdlog::default_logger_raw()->log(spdlog::level::info,
          "Vulkan 1.3 maintenance4 feature is not supported; disabling hardware ray tracing/path tracing path.");
    }

    // A test and comparison knob: the compute pass on a device that has the hardware path.
    deviceRayTraversal =
      rayTraversalFor(RayTraversalOffer{ .hardware = deviceSupportsHardwareAcceleratedRRT,
                        .textureArrays = hasRequiredDescriptorIndexingFeatures
                                         && deviceMaterialTextureIndexing != MaterialTextureIndexing::DrawSet,
                        .bufferDeviceAddress = hasBufferDeviceAddressFeature },
        antfrastructure::environment::flag("KATAGLYPHIS_FORCE_COMPUTE_BVH"));
    deviceSupportsHardwareAcceleratedRRT = deviceRayTraversal == RayTraversal::Hardware;
    spdlog::info("{}", rayTraversalLogLine(deviceRayTraversal));
    // Vulkan 1.3 has it everywhere; the hardware path below asks for it too.
    features13.maintenance4 = available_features13.maintenance4;

    if (deviceSupportsHardwareAcceleratedRRT) {
        // VMA suballocates, so SBT and AS-scratch address alignment must be requested explicitly.
        vk::PhysicalDeviceAccelerationStructurePropertiesKHR acceleration_structure_properties{};
        vk::PhysicalDeviceRayTracingPipelinePropertiesKHR ray_tracing_pipeline_properties{};
        ray_tracing_pipeline_properties.pNext = &acceleration_structure_properties;
        vk::PhysicalDeviceProperties2 properties2{};
        properties2.pNext = &ray_tracing_pipeline_properties;
        physical_device.getProperties2(&properties2);

        deviceAddressAlignment = std::max<vk::DeviceSize>({ vk::DeviceSize{ 1 },
          ray_tracing_pipeline_properties.shaderGroupBaseAlignment,
          acceleration_structure_properties.minAccelerationStructureScratchOffsetAlignment });

        // COPY ALL NECESSARY EXTENSIONS FOR RAYTRACING TO THE EXTENSION
        extensions.insert(
          extensions.begin(), device_extensions_for_raytracing.begin(), device_extensions_for_raytracing.end());

        features12.bufferDeviceAddress = true;
        features12.descriptorIndexing = true;
        features12.runtimeDescriptorArray = true;
        features12.shaderSampledImageArrayNonUniformIndexing = true;
        features13.maintenance4 = true;

        acceleration_structure_features.accelerationStructure = true;
        acceleration_structure_features.accelerationStructureCaptureReplay = false;
        ray_tracing_pipeline_features.rayTracingPipeline = true;
        rayQueryFeature.rayQuery = true;
        features12.pNext = &rayQueryFeature;
        features13.pNext = &acceleration_structure_features;
    }

    if (!deviceSupportsHardwareAcceleratedRRT && !hasBufferDeviceAddressFeature) {
        spdlog::info("bufferDeviceAddress feature is not supported; related shader capabilities may be unavailable.");
    }

    // Slang emits derivative-group quads for compute; request them only once proven, as linear-only devices refuse.
    vk::PhysicalDeviceComputeShaderDerivativesFeaturesKHR computeDerivativeFeatures{};
    const bool computeDerivativeExtensionPresent =
      supportsExtension(availableExtensions, VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME);
    if (shouldEnableComputeDerivativeGroupQuads(
          computeDerivativeExtensionPresent, availableComputeDerivativeFeatures.computeDerivativeGroupQuads)) {
        extensions.push_back(VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME);
        computeDerivativeFeatures.computeDerivativeGroupQuads = VK_TRUE;
        computeDerivativeFeatures.pNext = features2.pNext;
        features2.pNext = &computeDerivativeFeatures;
    }

    // Device-loss diagnostics: an extension and its feature ride along only where the device lists both.
    const bool coherent_memory_listed =
      supportsExtension(availableExtensions, VK_AMD_DEVICE_COHERENT_MEMORY_EXTENSION_NAME);
    const bool device_fault_listed = supportsExtension(availableExtensions, VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
    vk::PhysicalDeviceCoherentMemoryFeaturesAMD availableCoherentMemoryFeatures{};
    vk::PhysicalDeviceFaultFeaturesEXT availableFaultFeatures{};
    {
        // Chained only for a listed extension: the validation layer flags a query struct of an unsupported one.
        void *diagnostics_chain = nullptr;
        if (coherent_memory_listed) {
            availableCoherentMemoryFeatures.pNext = diagnostics_chain;
            diagnostics_chain = &availableCoherentMemoryFeatures;
        }
        if (device_fault_listed) {
            availableFaultFeatures.pNext = diagnostics_chain;
            diagnostics_chain = &availableFaultFeatures;
        }
        if (diagnostics_chain != nullptr) {
            vk::PhysicalDeviceFeatures2 availableDiagnosticsFeatures2{};
            availableDiagnosticsFeatures2.pNext = diagnostics_chain;
            physical_device.getFeatures2(&availableDiagnosticsFeatures2);
        }
    }
    diagnostics = chooseDeviceDiagnostics(DeviceDiagnosticsOffer{
      .bufferMarker = supportsExtension(availableExtensions, VK_AMD_BUFFER_MARKER_EXTENSION_NAME),
      .checkpoints = supportsExtension(availableExtensions, VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME),
      .deviceCoherentMemoryListed = coherent_memory_listed,
      .deviceCoherentMemoryFeature = availableCoherentMemoryFeatures.deviceCoherentMemory,
      .deviceFaultListed = device_fault_listed,
      .deviceFaultFeature = availableFaultFeatures.deviceFault,
    });
    for (const char *extensionName : deviceDiagnosticExtensions(diagnostics)) { extensions.push_back(extensionName); }
    vk::PhysicalDeviceCoherentMemoryFeaturesAMD coherentMemoryFeatures{};
    if (diagnostics.deviceCoherentMemory) {
        coherentMemoryFeatures.deviceCoherentMemory = availableCoherentMemoryFeatures.deviceCoherentMemory;
        coherentMemoryFeatures.pNext = features2.pNext;
        features2.pNext = &coherentMemoryFeatures;
    }
    vk::PhysicalDeviceFaultFeaturesEXT faultFeatures{};
    if (diagnostics.deviceFault) {
        // Its vendor binary stays off: nothing keeps the dump, and the report needs only the description and addresses.
        faultFeatures.deviceFault = availableFaultFeatures.deviceFault;
        faultFeatures.pNext = features2.pNext;
        features2.pNext = &faultFeatures;
    }
    spdlog::info("Device-loss diagnostics: breadcrumbs {}, device-coherent markers {}, VK_EXT_device_fault {}",
      breadcrumbBackendName(diagnostics.backend),
      diagnostics.deviceCoherentMemory,
      diagnostics.deviceFault);

    deviceSupportsMemoryBudget = supportsExtension(availableExtensions, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    if (deviceSupportsMemoryBudget) { extensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME); }

    // information to create logical device (sometimes called "device")
    vk::DeviceCreateInfo device_create_info{};
    device_create_info.queueCreateInfoCount =
      static_cast<uint32_t>(queue_create_infos.size());// number of queue create infos
    device_create_info.pQueueCreateInfos = queue_create_infos.data();// the device creates its queues from these
    device_create_info.enabledExtensionCount =
      static_cast<uint32_t>(extensions.size());// number of enabled logical device extensions
    device_create_info.ppEnabledExtensionNames = extensions.data();// list of enabled logical device extensions
    device_create_info.flags = {};
    device_create_info.pEnabledFeatures = nullptr;
    device_create_info.pNext = &features2;

    // The pointer overload returns the failure, which leaves the handle null; the enhanced one asserts on it.
    if (const vk::Result result = physical_device.createDevice(&device_create_info, nullptr, &logical_device);
      result != vk::Result::eSuccess) {
        logical_device = nullptr;
        return "Failed to create a logical device: " + vk::to_string(result);
    }

    makeCurrent();
    debug::nameObject(logical_device, logical_device, "device");
    debug::nameObject(logical_device, instance->getVulkanInstance(), "instance");
    // The surface and the messenger stay unnamed: llvmpipe leaks a surface name and crashes on a loader handle.

    graphics_queue = logical_device.getQueue(static_cast<uint32_t>(indices.graphics_family), 0);
    presentation_queue = logical_device.getQueue(static_cast<uint32_t>(indices.presentation_family), 0);
    graphics_family = static_cast<uint32_t>(indices.graphics_family);
    upload_family = indices.upload_family >= 0 ? static_cast<uint32_t>(indices.upload_family) : graphics_family;
    upload_queue = indices.upload_family >= 0 ? logical_device.getQueue(upload_family, 0) : graphics_queue;
    if (upload_queue != graphics_queue) { debug::nameObject(logical_device, upload_queue, "upload queue"); }
    debug::nameObject(logical_device,
      graphics_queue,
      graphics_queue == presentation_queue ? "graphics and present queue" : "graphics queue");
    if (presentation_queue != graphics_queue) {
        debug::nameObject(logical_device, presentation_queue, "present queue");
    }

    // Ask VMA for buffer device addresses and device-coherent memory only when the logical device enabled them.
    allocator = Allocator(logical_device,
      physical_device,
      instance->getVulkanInstance(),
      deviceSupportsBufferDeviceAddress,
      diagnostics.deviceCoherentMemory,
      deviceSupportsMemoryBudget);
    return {};
}

auto Kataglyphis::VulkanDevice::getQueueFamilies(vk::PhysicalDevice selectedPhysicalDevice)
  -> Kataglyphis::VulkanRendererInternals::QueueFamilyIndices
{
    Kataglyphis::VulkanRendererInternals::QueueFamilyIndices indices{};

    std::vector<vk::QueueFamilyProperties> queue_family_list = selectedPhysicalDevice.getQueueFamilyProperties();

    uint32_t index = 0;
    for (const auto &queue_family : queue_family_list) {
        if (queue_family.queueCount > 0 && (queue_family.queueFlags & vk::QueueFlagBits::eGraphics)) {
            indices.graphics_family = static_cast<int>(index);// if queue family valid, than get index
        }

        if (queue_family.queueCount > 0 && (queue_family.queueFlags & vk::QueueFlagBits::eCompute)) {
            indices.compute_family = static_cast<int>(index);
        }

        // A failed query must not read as "no presentation support", which misreports device selection.
        vk::Bool32 presentation_support = vkCheck(
          selectedPhysicalDevice.getSurfaceSupportKHR(index, surface), "Failed to query surface presentation support!");
        if (queue_family.queueCount > 0 && presentation_support) {
            indices.presentation_family = static_cast<int>(index);
        }

        // check if queue family indices are in a valid state
        if (indices.is_valid()) { break; }

        index++;
    }

    if (indices.graphics_family >= 0) {
        std::vector<QueueFamilyShape> shapes;
        shapes.reserve(queue_family_list.size());
        for (const auto &queue_family : queue_family_list) {
            shapes.push_back(QueueFamilyShape{
              queue_family.queueFlags, queue_family.queueCount, queue_family.minImageTransferGranularity });
        }
        const std::optional<uint32_t> upload = pickUploadFamily(shapes, static_cast<uint32_t>(indices.graphics_family));
        indices.upload_family = upload ? static_cast<int>(*upload) : -1;
    }
    return indices;
}

auto Kataglyphis::VulkanDevice::getSwapchainDetails(vk::PhysicalDevice device)
  -> Kataglyphis::VulkanRendererInternals::SwapChainDetails
{
    Kataglyphis::VulkanRendererInternals::SwapChainDetails swapchain_details{};

    // Fatal: default-constructed capabilities would silently build a zero-sized swapchain.
    swapchain_details.surface_capabilities =
      vkCheck(device.getSurfaceCapabilitiesKHR(surface), "Failed to query surface capabilities!");

    // get list of formats
    auto [formats_result, formats] =
      vkEnumerate<vk::SurfaceFormatKHR>([&](uint32_t *count, vk::SurfaceFormatKHR *entries) {
          return device.getSurfaceFormatsKHR(surface, count, entries);
      });
    if (formats_result != vk::Result::eSuccess) {
        spdlog::warn(
          "vkGetPhysicalDeviceSurfaceFormatsKHR failed for device '{}' (result {}); treating as no "
          "supported formats.",
          device.getProperties().deviceName.data(),
          static_cast<int>(formats_result));
    }
    swapchain_details.formats = std::move(formats);

    // get list of presentation modes
    auto [presentation_modes_result, presentation_modes] =
      vkEnumerate<vk::PresentModeKHR>([&](uint32_t *count, vk::PresentModeKHR *entries) {
          return device.getSurfacePresentModesKHR(surface, count, entries);
      });
    if (presentation_modes_result != vk::Result::eSuccess) {
        spdlog::warn(
          "vkGetPhysicalDeviceSurfacePresentModesKHR failed for device '{}' (result {}); treating as no "
          "supported presentation modes.",
          device.getProperties().deviceName.data(),
          static_cast<int>(presentation_modes_result));
    }
    swapchain_details.presentation_mode = std::move(presentation_modes);

    return swapchain_details;
}

auto Kataglyphis::VulkanDevice::unusable_reason(vk::PhysicalDevice device) -> std::string
{
    Kataglyphis::VulkanRendererInternals::QueueFamilyIndices const indices = getQueueFamilies(device);

    AdapterFacts facts{};
    facts.graphicsQueue = indices.graphics_family >= 0;
    facts.computeQueue = indices.compute_family >= 0;
    facts.presentQueue = indices.presentation_family >= 0;
    facts.swapchainExtension = check_device_extension_support(device);
    if (facts.swapchainExtension) {
        Kataglyphis::VulkanRendererInternals::SwapChainDetails const swap_chain_details = getSwapchainDetails(device);
        facts.surfaceFormatsAndModes =
          !swap_chain_details.presentation_mode.empty() && !swap_chain_details.formats.empty();
    }

    vk::PhysicalDeviceVulkan13Features features13{};
    vk::PhysicalDeviceVulkan12Features features12{};
    features12.pNext = &features13;
    vk::PhysicalDeviceFeatures2 features2{};
    features2.pNext = &features12;
    device.getFeatures2(&features2);
    facts.apiVersion = device.getProperties().apiVersion;
    facts.dynamicRendering = features13.dynamicRendering;
    facts.synchronization2 = features13.synchronization2;
    facts.timelineSemaphore = features12.timelineSemaphore;
    // Forward and deferred declare the punctual cube-shadow array, so a pipeline without imageCubeArray cannot build.
    facts.imageCubeArray = features2.features.imageCubeArray;

    // samplerAnisotropy is not required: it has a fallback, and requiring it rejects software Vulkan such as lavapipe.
    return adapterUnusableReason(facts);
}

auto Kataglyphis::VulkanDevice::check_device_extension_support(vk::PhysicalDevice device) -> bool
{
    auto [extensions_result, extensions] =
      vkEnumerate<vk::ExtensionProperties>([&](uint32_t *count, vk::ExtensionProperties *entries) {
          return device.enumerateDeviceExtensionProperties(nullptr, count, entries);
      });
    if (extensions_result != vk::Result::eSuccess) {
        spdlog::warn(
          "vkEnumerateDeviceExtensionProperties failed for device '{}' (result {}); treating as no "
          "supported extensions.",
          device.getProperties().deviceName.data(),
          static_cast<int>(extensions_result));
    }

    return firstMissingExtension(extensions, device_extensions) == nullptr;
}

auto Kataglyphis::VulkanDevice::getBufferDeviceAddress(const vk::BufferDeviceAddressInfo &info) const
  -> vk::DeviceAddress
{
    return VULKAN_HPP_DEFAULT_DISPATCHER.vkGetBufferDeviceAddress(
      static_cast<VkDevice>(logical_device), reinterpret_cast<const VkBufferDeviceAddressInfo *>(&info));
}
