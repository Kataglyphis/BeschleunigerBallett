module;

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

#include <vulkan/vulkan.hpp>

module kataglyphis.vulkan.imgui_functions;

import kataglyphis.vulkan.debug;

namespace {

using Kataglyphis::debug::nameObject;

const char *textOf(const VkBufferCreateInfo &info)
{
    if ((info.usage & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) != 0) { return "imgui vertices"; }
    if ((info.usage & VK_BUFFER_USAGE_INDEX_BUFFER_BIT) != 0) { return "imgui indices"; }
    return "imgui upload";
}
const char *textOf(const VkSamplerCreateInfo &info)
{ return info.magFilter == VK_FILTER_LINEAR ? "imgui linear" : "imgui nearest"; }
const char *textOf(const VkMemoryAllocateInfo & /*info*/) { return "imgui"; }
const char *textOf(const VkImageCreateInfo & /*info*/) { return "imgui texture"; }
const char *textOf(const VkImageViewCreateInfo & /*info*/) { return "imgui texture"; }
const char *textOf(const VkShaderModuleCreateInfo & /*info*/) { return "imgui"; }
const char *textOf(const VkDescriptorSetLayoutCreateInfo & /*info*/) { return "imgui"; }
const char *textOf(const VkPipelineLayoutCreateInfo & /*info*/) { return "imgui layout"; }
const char *textOf(const VkCommandPoolCreateInfo & /*info*/) { return "imgui uploads"; }

// The real entry point `Create`, and then the name of what it made.
template<auto Create, typename Handle, typename Info>
VKAPI_ATTR VkResult VKAPI_CALL createNamed(VkDevice device,
  const Info *info,
  const VkAllocationCallbacks *allocator,
  typename Handle::CType *created)
{
    const VkResult result = Create(device, info, allocator, created);
    if (result == VK_SUCCESS) { nameObject(vk::Device(device), Handle(*created), textOf(*info)); }
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL createNamedPipelines(VkDevice device,
  VkPipelineCache cache,
  std::uint32_t count,
  const VkGraphicsPipelineCreateInfo *infos,
  const VkAllocationCallbacks *allocator,
  VkPipeline *created)
{
    const VkResult result = vkCreateGraphicsPipelines(device, cache, count, infos, allocator, created);
    if (result == VK_SUCCESS) {
        for (const VkPipeline pipeline : std::span(created, count)) {
            nameObject(vk::Device(device), vk::Pipeline(pipeline), "imgui");
        }
    }
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL allocateNamedSets(VkDevice device,
  const VkDescriptorSetAllocateInfo *info,
  VkDescriptorSet *allocated)
{
    const VkResult result = vkAllocateDescriptorSets(device, info, allocated);
    if (result == VK_SUCCESS) {
        for (const VkDescriptorSet set : std::span(allocated, info->descriptorSetCount)) {
            nameObject(vk::Device(device), vk::DescriptorSet(set), "imgui");
        }
    }
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL allocateNamedCommands(VkDevice device,
  const VkCommandBufferAllocateInfo *info,
  VkCommandBuffer *allocated)
{
    const VkResult result = vkAllocateCommandBuffers(device, info, allocated);
    if (result == VK_SUCCESS) {
        for (const VkCommandBuffer commands : std::span(allocated, info->commandBufferCount)) {
            nameObject(vk::Device(device), vk::CommandBuffer(commands), "imgui uploads");
        }
    }
    return result;
}

struct NamingFunction
{
    std::string_view name;
    PFN_vkVoidFunction function;
};

template<typename Function> NamingFunction naming(std::string_view name, Function *function)
{ return { .name = name, .function = reinterpret_cast<PFN_vkVoidFunction>(function) }; }

}// namespace

PFN_vkVoidFunction Kataglyphis::imguiVulkanFunction(const char *name, void *instance)
{
    static const std::array kNaming{
        naming("vkCreateBuffer", &createNamed<&vkCreateBuffer, vk::Buffer, VkBufferCreateInfo>),
        naming("vkAllocateMemory", &createNamed<&vkAllocateMemory, vk::DeviceMemory, VkMemoryAllocateInfo>),
        naming("vkCreateImage", &createNamed<&vkCreateImage, vk::Image, VkImageCreateInfo>),
        naming("vkCreateImageView", &createNamed<&vkCreateImageView, vk::ImageView, VkImageViewCreateInfo>),
        naming("vkCreateSampler", &createNamed<&vkCreateSampler, vk::Sampler, VkSamplerCreateInfo>),
        naming("vkCreateShaderModule", &createNamed<&vkCreateShaderModule, vk::ShaderModule, VkShaderModuleCreateInfo>),
        naming("vkCreateDescriptorSetLayout",
          &createNamed<&vkCreateDescriptorSetLayout, vk::DescriptorSetLayout, VkDescriptorSetLayoutCreateInfo>),
        naming("vkCreatePipelineLayout",
          &createNamed<&vkCreatePipelineLayout, vk::PipelineLayout, VkPipelineLayoutCreateInfo>),
        naming("vkCreateCommandPool", &createNamed<&vkCreateCommandPool, vk::CommandPool, VkCommandPoolCreateInfo>),
        naming("vkCreateGraphicsPipelines", &createNamedPipelines),
        naming("vkAllocateDescriptorSets", &allocateNamedSets),
        naming("vkAllocateCommandBuffers", &allocateNamedCommands),
    };
    for (const NamingFunction &entry : kNaming) {
        if (entry.name == name) { return entry.function; }
    }
    return vkGetInstanceProcAddr(static_cast<VkInstance>(instance), name);
}
