module;

#include "renderer/SwapChainDetails.hpp"
#include "scene/TextureFit.hpp"
#include "vulkan_base/PhysicalDeviceChoices.hpp"
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.device;

export import kataglyphis.vulkan.adapter_choices;
import kataglyphis.vulkan.allocator;
import kataglyphis.vulkan.instance;
import kataglyphis.vulkan.queue_family_indices;

export namespace Kataglyphis {
class VulkanDevice;

// A device on an adapter somebody named, or why there is none.
struct NamedDevice
{
    std::shared_ptr<VulkanDevice> device;
    std::string refusal;
};

class VulkanDevice
{
  public:
    // Owns surface from here on; every resource holds the device, so it is destroyed after the last of them.
    VulkanDevice(const std::shared_ptr<VulkanInstance> &instance, vk::SurfaceKHR surface);
    // On the one adapter with this entry label, never another; owns surface even when it is refused.
    [[nodiscard]] static NamedDevice
      createOn(const std::shared_ptr<VulkanInstance> &instance, vk::SurfaceKHR surface, std::string_view entryLabel);
    VulkanDevice(const VulkanDevice &) = delete;
    VulkanDevice &operator=(const VulkanDevice &) = delete;
    VulkanDevice(VulkanDevice &&) = delete;
    VulkanDevice &operator=(VulkanDevice &&) = delete;

    // vulkan.hpp calls every device through one table of one driver's functions: this one's, until another takes it.
    void makeCurrent() const;

    vk::PhysicalDevice getPhysicalDevice() const { return physical_device; };
    vk::Device getLogicalDevice() const { return logical_device; };
    vk::SurfaceKHR getSurface() const { return surface; };
    [[nodiscard]] const std::shared_ptr<VulkanInstance> &getInstance() const { return instance; };
    Kataglyphis::VulkanRendererInternals::QueueFamilyIndices getQueueFamilies();
    vk::Queue getGraphicsQueue() const { return graphics_queue; };
    vk::Queue getPresentationQueue() const { return presentation_queue; };
    [[nodiscard]] uint32_t getGraphicsQueueFamily() const { return graphics_family; };
    // The queue model uploads copy on, and its family: the graphics queue's where the device has no upload family.
    [[nodiscard]] vk::Queue getUploadQueue() const { return upload_queue; };
    [[nodiscard]] uint32_t getUploadQueueFamily() const { return upload_family; };
    // Whether the graphics queue family also exposes eCompute - lets a caller
    // that only has a graphics command pool/queue know if it can dispatch
    // compute work there instead of needing a dedicated compute queue.
    bool graphicsFamilySupportsCompute() const { return graphics_family_supports_compute; };
    Kataglyphis::VulkanRendererInternals::SwapChainDetails getSwapchainDetails();
    bool supportsHardwareAcceleratedRRT() const { return deviceSupportsHardwareAcceleratedRRT; };
    bool supportsBufferDeviceAddress() const { return deviceSupportsBufferDeviceAddress; };
    bool supportsDepthClamp() const { return deviceSupportsDepthClamp; };
    bool supportsImageCubeArray() const { return deviceSupportsImageCubeArray; };
    bool supportsSamplerAnisotropy() const { return deviceSupportsSamplerAnisotropy; };
    // Picked once from the two sampled-image indexing features; material pipelines load materialShaderPath's choice.
    MaterialTextureIndexing materialTextureIndexing() const { return deviceMaterialTextureIndexing; };
    // VkPhysicalDeviceLimits::maxSamplerAnisotropy - the ceiling a sampler's
    // maxAnisotropy may request without violating
    // VUID-VkSamplerCreateInfo-anisotropyEnable-01071.
    float maxSamplerAnisotropy() const { return deviceMaxSamplerAnisotropy; };
    // VkPhysicalDeviceVulkan11Properties::maxMultiviewViewCount - the CSM
    // render pass broadcasts to one view per cascade via multiview, so a
    // cascade count above this would create a non-conformant render pass.
    uint32_t getMaxMultiviewViewCount() const { return maxMultiviewViewCount; };
    // VkPhysicalDeviceLimits::maxPerStageDescriptorSampledImages/Samplers -
    // the shared render descriptor set binds MAX_TEXTURE_COUNT sampled
    // images and samplers in one stage, so a device below that limit could
    // not actually satisfy the fixed-size shader array.
    uint32_t getMaxPerStageDescriptorSampledImages() const
    { return device_properties.limits.maxPerStageDescriptorSampledImages; };
    uint32_t getMaxPerStageDescriptorSamplers() const
    { return device_properties.limits.maxPerStageDescriptorSamplers; };
    // VkPhysicalDeviceLimits::maxImageDimension2D/Cube: a texture or skybox face past them is halved until it fits.
    uint32_t getMaxImageDimension2D() const { return device_properties.limits.maxImageDimension2D; };
    uint32_t getMaxStorageBufferRange() const { return device_properties.limits.maxStorageBufferRange; };
    uint32_t getMaxImageDimensionCube() const { return device_properties.limits.maxImageDimensionCube; };
    // The block families this device samples, enabled at creation, and its maxImageDimension2D: the loader's choice.
    const BlockSupport &getBlockSupport() const { return blockSupport; };
    vk::DeviceAddress getBufferDeviceAddress(const vk::BufferDeviceAddressInfo &info) const;
    VmaAllocator getVmaAllocator() const { return allocator.getVmaAllocator(); };
    // Minimum alignment for allocations backing buffers whose device address
    // is consumed directly (SBTs, acceleration structure scratch).
    vk::DeviceSize getMinDeviceAddressAlignment() const { return deviceAddressAlignment; };
    // Device-wide pipeline cache persisted to disk across runs. May be a null
    // handle if cache creation failed; every Vulkan entry point accepts that.
    vk::PipelineCache getPipelineCache() const { return pipeline_cache; };
    // Nanoseconds per timestamp tick (physical-device limit).
    float getTimestampPeriod() const { return device_properties.limits.timestampPeriod; };
    // timestampValidBits of the graphics queue family; 0 means the queue
    // family does not support timestamp queries at all.
    uint32_t getGraphicsQueueTimestampValidBits() const { return graphics_queue_timestamp_valid_bits; };
    // The device-loss diagnostics this device enabled; each stays off where the device does not list it.
    BreadcrumbBackend breadcrumbBackend() const { return diagnostics.backend; };
    bool supportsDeviceCoherentMemory() const { return diagnostics.deviceCoherentMemory; };
    bool supportsDeviceFault() const { return diagnostics.deviceFault; };
    // Every physical device the instance lists, in its order, each with why the renderer cannot use it if it cannot.
    [[nodiscard]] const std::vector<AdapterEntry> &adapters() const { return adapter_list; }
    [[nodiscard]] std::size_t adapterInUse() const { return adapter_in_use; }
    [[nodiscard]] const std::string &adapterEntry() const { return adapter_list.at(adapter_in_use).entryLabel; }
    // The KATAGLYPHIS_ADAPTER request the choice could not satisfy, so it chose as without one.
    [[nodiscard]] bool adapterRequestUnmatched() const { return adapter_request_unmatched; }

    ~VulkanDevice();

  private:
    vk::PhysicalDevice physical_device{};
    vk::PhysicalDeviceProperties device_properties{};

    vk::Device logical_device{};

    std::shared_ptr<VulkanInstance> instance;
    vk::SurfaceKHR surface{};

    vk::Queue graphics_queue{};
    vk::Queue presentation_queue{};
    vk::Queue upload_queue{};
    uint32_t graphics_family = 0;
    uint32_t upload_family = 0;
    bool graphics_family_supports_compute = false;
    bool deviceSupportsHardwareAcceleratedRRT = true;
    bool deviceSupportsBufferDeviceAddress = false;
    bool deviceSupportsDepthClamp = false;
    bool deviceSupportsImageCubeArray = false;
    bool deviceSupportsSamplerAnisotropy = false;
    MaterialTextureIndexing deviceMaterialTextureIndexing = MaterialTextureIndexing::NonUniform;
    float deviceMaxSamplerAnisotropy = 1.0F;
    BlockSupport blockSupport{};
    uint32_t maxMultiviewViewCount = 0;
    vk::DeviceSize deviceAddressAlignment{ 1 };
    uint32_t graphics_queue_timestamp_valid_bits{ 0 };
    DeviceDiagnostics diagnostics{};
    std::vector<AdapterEntry> adapter_list;
    std::size_t adapter_in_use = 0;
    bool adapter_request_unmatched = false;

    // VMA allocator owning all buffer/image memory. Created right after the
    // logical device; destroyed in the destructor right before the logical device.
    Allocator allocator;

    // Pipeline cache seeded from disk on startup and written back in
    // the destructor. All cache file I/O failures are non-fatal.
    vk::PipelineCache pipeline_cache{};

    // Holds the surface and nothing else until build() has run.
    struct Unbuilt
    {
    };
    VulkanDevice(Unbuilt, const std::shared_ptr<VulkanInstance> &instance, vk::SurfaceKHR surface);
    // Empty once the device stands, else why it does not; `entryLabel` empty chooses as the program's start does.
    [[nodiscard]] std::string build(std::string_view entryLabel);
    [[nodiscard]] std::string get_physical_device(std::string_view entryLabel);
    [[nodiscard]] std::string create_logical_device();
    void create_pipeline_cache();
    void save_and_destroy_pipeline_cache();

    Kataglyphis::VulkanRendererInternals::QueueFamilyIndices getQueueFamilies(
      vk::PhysicalDevice selectedPhysicalDevice);
    Kataglyphis::VulkanRendererInternals::SwapChainDetails getSwapchainDetails(vk::PhysicalDevice device);

    // Empty when the renderer can use the device, else what it lacks.
    std::string unusable_reason(vk::PhysicalDevice device);
    bool check_device_extension_support(vk::PhysicalDevice device);
};
}// namespace Kataglyphis
