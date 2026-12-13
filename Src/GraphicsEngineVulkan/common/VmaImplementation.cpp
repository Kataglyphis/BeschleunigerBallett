// GCC 16 reports the SDK's casts in this code once a header unit supplies the macros: keep it out of the module target.
#include <vulkan/vulkan.h>

#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>
