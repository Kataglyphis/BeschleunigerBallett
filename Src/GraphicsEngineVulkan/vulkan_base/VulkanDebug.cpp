module;

#include "spdlog/spdlog.h"
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_structs.hpp>

#include "common/Utilities.hpp"

module kataglyphis.vulkan.debug;

namespace Kataglyphis::debug {
static vk::DebugUtilsMessengerEXT debugUtilsMessenger;

VKAPI_ATTR static VkBool32 VKAPI_CALL debugUtilsMessengerCallback(
  vk::DebugUtilsMessageSeverityFlagBitsEXT messageSeverity,
  vk::DebugUtilsMessageTypeFlagsEXT /*messageType*/,
  const vk::DebugUtilsMessengerCallbackDataEXT *pCallbackData,
  void * /*pUserData*/)
{
    // Select prefix depending on flags passed to the callback
    std::string prefix;

    if ((messageSeverity & vk::DebugUtilsMessageSeverityFlagBitsEXT::eVerbose)
        == vk::DebugUtilsMessageSeverityFlagBitsEXT::eVerbose) {
        prefix = "VERBOSE: ";
    } else if ((messageSeverity & vk::DebugUtilsMessageSeverityFlagBitsEXT::eInfo)
               == vk::DebugUtilsMessageSeverityFlagBitsEXT::eInfo) {
        prefix = "INFO: ";
    } else if ((messageSeverity & vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning)
               == vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning) {
        prefix = "WARNING: ";
    } else if ((messageSeverity & vk::DebugUtilsMessageSeverityFlagBitsEXT::eError)
               == vk::DebugUtilsMessageSeverityFlagBitsEXT::eError) {
        prefix = "ERROR: ";
    }

    // Display message to default output (console/logcat)
    std::stringstream debugMessage;
    debugMessage << prefix << "[" << pCallbackData->messageIdNumber << "][" << pCallbackData->pMessageIdName
                 << "] : " << pCallbackData->pMessage;

#ifdef __ANDROID__
    if (messageSeverity >= vk::DebugUtilsMessageSeverityFlagBitsEXT::eError) {
        LOGE("%s", debugMessage.str().c_str());
    } else {
        LOGD("%s", debugMessage.str().c_str());
    }
#else
    if (messageSeverity >= vk::DebugUtilsMessageSeverityFlagBitsEXT::eError) {
        spdlog::error(debugMessage.str());
    } else if (messageSeverity >= vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning) {
        spdlog::warn(debugMessage.str());
    } else if (messageSeverity >= vk::DebugUtilsMessageSeverityFlagBitsEXT::eInfo) {
        spdlog::info(debugMessage.str());
    } else {
        spdlog::debug(debugMessage.str());
    }
#endif

    // VK_FALSE: a validation message must not abort the Vulkan call that caused it.
    return VK_FALSE;
}

void setupDebugging(vk::Instance instance, vk::DebugReportFlagsEXT /*flags*/, vk::DebugReportCallbackEXT /*callBack*/)
{
    vk::DebugUtilsMessengerCreateInfoEXT debugUtilsMessengerCI{};
    debugUtilsMessengerCI.messageSeverity =
      vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning | vk::DebugUtilsMessageSeverityFlagBitsEXT::eError;
    debugUtilsMessengerCI.messageType =
      vk::DebugUtilsMessageTypeFlagBitsEXT::eGeneral | vk::DebugUtilsMessageTypeFlagBitsEXT::eValidation;
    debugUtilsMessengerCI.pfnUserCallback = debugUtilsMessengerCallback;

    debugUtilsMessenger = vkCheck(
      instance.createDebugUtilsMessengerEXT(debugUtilsMessengerCI, nullptr), "Failed to create debug messenger");
}

void nameDebugMessenger(vk::Device device) { nameObject(device, debugUtilsMessenger, "debug messenger"); }

void freeDebugCallback(vk::Instance instance)
{
    if (debugUtilsMessenger) {
        instance.destroyDebugUtilsMessengerEXT(debugUtilsMessenger, nullptr);
        debugUtilsMessenger = nullptr;
    }
}

namespace {
    // Per thread: a command buffer records on one thread at a time.
    thread_local CmdLabelObserver *labelObserver = nullptr;
}// namespace

ScopedCmdLabelObserver::ScopedCmdLabelObserver(CmdLabelObserver *observer) : previous(labelObserver)
{ labelObserver = observer; }

ScopedCmdLabelObserver::~ScopedCmdLabelObserver() { labelObserver = previous; }

void beginCmdLabel(vk::CommandBuffer commandBuffer, const char *name, const std::array<float, 4> &color)
{
    if (labelObserver != nullptr) { labelObserver->labelBegun(commandBuffer, name); }
    // Null when the instance enabled no debug_utils, as on a loader that does not list it.
    if (VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdBeginDebugUtilsLabelEXT == nullptr) { return; }

    vk::DebugUtilsLabelEXT label{};
    label.pLabelName = name;
    label.color[0] = color[0];
    label.color[1] = color[1];
    label.color[2] = color[2];
    label.color[3] = color[3];
    commandBuffer.beginDebugUtilsLabelEXT(label);
}

void endCmdLabel(vk::CommandBuffer commandBuffer)
{
    if (VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdEndDebugUtilsLabelEXT != nullptr) { commandBuffer.endDebugUtilsLabelEXT(); }
    if (labelObserver != nullptr) { labelObserver->labelEnded(commandBuffer); }
}

bool labelsAvailable()
{
    return VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdBeginDebugUtilsLabelEXT != nullptr
           && VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdEndDebugUtilsLabelEXT != nullptr
           && VULKAN_HPP_DEFAULT_DISPATCHER.vkSetDebugUtilsObjectNameEXT != nullptr;
}

namespace {
    // Process-wide: a model's textures and buffers are named on the thread that uploads them.
    std::atomic<ObjectNameObserver *> nameObserver{ nullptr };
}// namespace

ScopedObjectNameObserver::ScopedObjectNameObserver(ObjectNameObserver *observer)
  : previous(nameObserver.exchange(observer, std::memory_order_acq_rel))
{}

ScopedObjectNameObserver::~ScopedObjectNameObserver() { nameObserver.store(previous, std::memory_order_release); }

void deviceLoaded(vk::Device device)
{
    if (ObjectNameObserver *observer = nameObserver.load(std::memory_order_acquire); observer != nullptr) {
        observer->deviceLoaded(device);
    }
}

ObjectNameText formatObjectName(const ObjectName &name)
{
    ObjectNameText text{};
    if (name.text == nullptr) { return text; }
    if (name.index.has_value()) {
        std::snprintf(text.data(), text.size(), "%s %zu", name.text, *name.index);
    } else {
        std::snprintf(text.data(), text.size(), "%s", name.text);
    }
    return text;
}

bool namesAvailable() { return VULKAN_HPP_DEFAULT_DISPATCHER.vkSetDebugUtilsObjectNameEXT != nullptr; }

bool setObjectName(vk::Device device, vk::ObjectType type, std::uint64_t handle, const char *name)
{
    if (!namesAvailable() || !device || handle == 0U || name == nullptr) { return false; }
    vk::DebugUtilsObjectNameInfoEXT info{};
    info.objectType = type;
    info.objectHandle = handle;
    info.pObjectName = name;
    // The enhanced overload asserts on a refused name under VULKAN_HPP_NO_EXCEPTIONS; this one returns it.
    if (device.setDebugUtilsObjectNameEXT(&info) != vk::Result::eSuccess) { return false; }
    if (ObjectNameObserver *observer = nameObserver.load(std::memory_order_acquire); observer != nullptr) {
        observer->objectNamed(type, handle, name);
    }
    return true;
}
}// namespace Kataglyphis::debug
