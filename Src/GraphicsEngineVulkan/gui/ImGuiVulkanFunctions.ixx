module;

#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.imgui_functions;

export namespace Kataglyphis {

// ImGui_ImplVulkan_LoadFunctions' loader, with the VkInstance as `instance`: what the backend creates carries a name.
PFN_vkVoidFunction imguiVulkanFunction(const char *name, void *instance);

}// namespace Kataglyphis
