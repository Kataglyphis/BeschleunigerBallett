module;

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.debug;

export namespace Kataglyphis::debug {
extern int validationLayerCount;
extern const char *validationLayerNames[];

// Sees every label scope this thread records, with or without debug_utils, so the device-loss breadcrumbs follow them.
class CmdLabelObserver
{
  public:
    CmdLabelObserver() = default;
    CmdLabelObserver(const CmdLabelObserver &) = delete;
    CmdLabelObserver &operator=(const CmdLabelObserver &) = delete;
    CmdLabelObserver(CmdLabelObserver &&) = delete;
    CmdLabelObserver &operator=(CmdLabelObserver &&) = delete;
    virtual ~CmdLabelObserver() = default;

    virtual void labelBegun(vk::CommandBuffer commandBuffer, const char *name) = 0;
    virtual void labelEnded(vk::CommandBuffer commandBuffer) = 0;
};

// Installs observer for this thread until it goes, then restores the one before.
class ScopedCmdLabelObserver
{
  public:
    explicit ScopedCmdLabelObserver(CmdLabelObserver *observer);
    ScopedCmdLabelObserver(const ScopedCmdLabelObserver &) = delete;
    ScopedCmdLabelObserver &operator=(const ScopedCmdLabelObserver &) = delete;
    ScopedCmdLabelObserver(ScopedCmdLabelObserver &&) = delete;
    ScopedCmdLabelObserver &operator=(ScopedCmdLabelObserver &&) = delete;
    ~ScopedCmdLabelObserver();

  private:
    CmdLabelObserver *previous;
};

// Command-buffer debug label helpers (VK_EXT_debug_utils). They record no
// label when the instance did not enable the extension (its loader lists
// none), but still tell this thread's CmdLabelObserver.
void beginCmdLabel(vk::CommandBuffer commandBuffer, const char *name, const std::array<float, 4> &color);
void endCmdLabel(vk::CommandBuffer commandBuffer);

// True once an instance enabled debug_utils, with or without the validation layer.
bool labelsAvailable();

// What a capture and a validation message call an object: a short name and, for one of several, its index.
struct ObjectName
{
    constexpr ObjectName() = default;
    // Implicit, so a call site passes a literal; the text must outlive every copy, as a literal does.
    constexpr ObjectName(const char *name) : text(name) {}
    constexpr ObjectName(const char *name, std::size_t at) : text(name), index(at) {}

    const char *text{ nullptr };
    std::optional<std::size_t> index;
};

// Room for every name the engine gives; a longer one is cut short.
using ObjectNameText = std::array<char, 64>;

// "text", or "text 3" with an index; empty without a text.
ObjectNameText formatObjectName(const ObjectName &name);

// True once a device loaded vkSetDebugUtilsObjectNameEXT; without it naming costs one pointer test.
bool namesAvailable();

// Names an object for captures and validation messages; false when debug_utils is off or the driver refused.
bool setObjectName(vk::Device device, vk::ObjectType type, std::uint64_t handle, const char *name);

// Any vulkan.hpp handle type; a null handle or an empty name has nothing to name.
template<typename Handle> bool nameObject(vk::Device device, Handle handle, const ObjectName &name)
{
    if (!handle || name.text == nullptr || !namesAvailable()) { return false; }
    return setObjectName(device,
      Handle::objectType,
      reinterpret_cast<std::uint64_t>(static_cast<typename Handle::CType>(handle)),
      formatObjectName(name).data());
}

// A buffer or image VMA allocated and its allocation alike, so VMA's statistics say what each allocation holds.
template<typename Handle>
void nameAllocated(vk::Device device,
  VmaAllocator allocator,
  VmaAllocation allocation,
  Handle handle,
  const ObjectName &name)
{
    if (!handle || name.text == nullptr || !namesAvailable()) { return; }
    const ObjectNameText text = formatObjectName(name);
    setObjectName(device,
      Handle::objectType,
      reinterpret_cast<std::uint64_t>(static_cast<typename Handle::CType>(handle)),
      text.data());
    vmaSetAllocationName(allocator, allocation, text.data());
}

// Sees every device whose functions loaded and every name a device accepted, from any thread; a test seam.
class ObjectNameObserver
{
  public:
    ObjectNameObserver() = default;
    ObjectNameObserver(const ObjectNameObserver &) = delete;
    ObjectNameObserver &operator=(const ObjectNameObserver &) = delete;
    ObjectNameObserver(ObjectNameObserver &&) = delete;
    ObjectNameObserver &operator=(ObjectNameObserver &&) = delete;
    virtual ~ObjectNameObserver() = default;

    virtual void deviceLoaded(vk::Device device) = 0;
    virtual void objectNamed(vk::ObjectType type, std::uint64_t handle, const char *name) = 0;
};

// Installs observer for the whole process until it goes, then restores the one before.
class ScopedObjectNameObserver
{
  public:
    explicit ScopedObjectNameObserver(ObjectNameObserver *observer);
    ScopedObjectNameObserver(const ScopedObjectNameObserver &) = delete;
    ScopedObjectNameObserver &operator=(const ScopedObjectNameObserver &) = delete;
    ScopedObjectNameObserver(ScopedObjectNameObserver &&) = delete;
    ScopedObjectNameObserver &operator=(ScopedObjectNameObserver &&) = delete;
    ~ScopedObjectNameObserver();

  private:
    ObjectNameObserver *previous;
};

// The device calls it once the default dispatcher holds its functions, before it creates anything.
void deviceLoaded(vk::Device device);

// RAII wrapper so early returns cannot leave a label region open.
class ScopedCmdLabel
{
  public:
    ScopedCmdLabel(vk::CommandBuffer commandBuffer, const char *name, const std::array<float, 4> &color)
      : cmd(commandBuffer)
    { beginCmdLabel(cmd, name, color); }

    ScopedCmdLabel(const ScopedCmdLabel &) = delete;
    ScopedCmdLabel &operator=(const ScopedCmdLabel &) = delete;

    ~ScopedCmdLabel() { endCmdLabel(cmd); }

  private:
    vk::CommandBuffer cmd;
};

VKAPI_ATTR VkBool32 VKAPI_CALL messageCallback(VkDebugReportFlagsEXT flags,
  VkDebugReportObjectTypeEXT objType,
  uint64_t srcObject,
  size_t location,
  int32_t msgCode,
  const char *pLayerPrefix,
  const char *pMsg,
  void *pUserData);

void setupDebugging(vk::Instance instance, vk::DebugReportFlagsEXT flags, vk::DebugReportCallbackEXT callBack);
void freeDebugCallback(vk::Instance instance);
// Names the messenger once a device exists; the instance creates it earlier, and a null one names nothing.
void nameDebugMessenger(vk::Device device);

}// namespace Kataglyphis::debug