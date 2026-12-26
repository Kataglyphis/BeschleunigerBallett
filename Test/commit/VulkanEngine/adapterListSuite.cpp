// The Renderer tab's adapter list and KATAGLYPHIS_ADAPTER on the devices this host has: llvmpipe alone in CI.

#include "GpuTestGuard.hpp"
#include "ScopedEnvVar.hpp"
#include "common/Utilities.hpp"
#include "vulkan_base/PhysicalDeviceChoices.hpp"
#include <gtest/gtest.h>
#include <vulkan/vulkan.hpp>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cctype>
#include <memory>
#include <string>
#include <vector>

import kataglyphis.vulkan.adapter_choices;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.instance;
import kataglyphis.vulkan.window;

namespace {

using Kataglyphis::AdapterClass;
using Kataglyphis::AdapterEntry;
using Kataglyphis::TestSupport::ScopedEnvVar;

// What device selection needs and no more: a window's surface on an instance; no renderer.
struct DeviceOnSurface
{
    std::unique_ptr<Kataglyphis::Frontend::Window> window = std::make_unique<Kataglyphis::Frontend::Window>(320, 240);
    std::shared_ptr<Kataglyphis::VulkanInstance> instance = std::make_shared<Kataglyphis::VulkanInstance>();
    std::shared_ptr<Kataglyphis::VulkanDevice> device;

    DeviceOnSurface()
    {
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        Kataglyphis::vkCheck(
          glfwCreateWindowSurface(instance->getVulkanInstance(), window->get_window(), nullptr, &surface),
          "Failed to create a surface!");
        device = std::make_shared<Kataglyphis::VulkanDevice>(instance, vk::SurfaceKHR(surface));
    }

    [[nodiscard]] const AdapterEntry &inUse() const { return device->adapters().at(device->adapterInUse()); }
};

std::string listed(const std::vector<AdapterEntry> &adapters)
{
    std::string text;
    for (const AdapterEntry &entry : adapters) {
        text += "\n  " + entry.entryLabel + " [" + Kataglyphis::adapterClassName(entry.type) + "] "
                + (entry.usable() ? "usable" : entry.unusableReason);
    }
    return text;
}

}// namespace

TEST(Integration, TheAdapterListNamesEveryDeviceAndMarksTheOneInUse)
{
    SKIP_WITHOUT_GPU();
    const ScopedEnvVar no_request("KATAGLYPHIS_ADAPTER", "");
    const ScopedEnvVar no_mode("KATAGLYPHIS_VK_GPU", "");

    const DeviceOnSurface run;
    const std::vector<AdapterEntry> &adapters = run.device->adapters();
    const auto physical = run.instance->getVulkanInstance().enumeratePhysicalDevices();
    ASSERT_EQ(physical.result, vk::Result::eSuccess);
    ASSERT_EQ(adapters.size(), physical.value.size())
      << "the list leaves out a device the instance has:" << listed(adapters);
    ASSERT_LT(run.device->adapterInUse(), adapters.size());
    EXPECT_FALSE(run.device->adapterRequestUnmatched());

    const vk::PhysicalDeviceProperties properties = run.device->getPhysicalDevice().getProperties();
    const AdapterEntry &in_use = run.inUse();
    EXPECT_TRUE(in_use.usable()) << in_use.unusableReason;
    EXPECT_EQ(in_use.label, properties.deviceName.data());
    EXPECT_EQ(in_use.type, Kataglyphis::adapterClassOf(properties.deviceType));
    for (const AdapterEntry &entry : adapters) {
        // Identical cards are numbered, so the API is not always the entry's end.
        EXPECT_TRUE(entry.entryLabel.starts_with(Kataglyphis::adapterEntryLabel(entry.label))) << entry.entryLabel;
        EXPECT_TRUE(entry.relaunchName.starts_with(Kataglyphis::adapterEntryLabel(entry.label))) << entry.relaunchName;
        // llvmpipe and lavapipe report themselves as CPU devices, which the status bar paints amber.
        if (entry.label.starts_with("llvmpipe")) { EXPECT_EQ(entry.type, AdapterClass::Cpu) << entry.entryLabel; }
    }
    if (in_use.type == AdapterClass::Cpu) {
        const bool other_usable = std::ranges::any_of(
          adapters, [](const AdapterEntry &entry) { return entry.usable() && entry.type != AdapterClass::Cpu; });
        EXPECT_FALSE(other_usable) << "a CPU device was chosen over a usable non-CPU one:" << listed(adapters);
    }
}

TEST(Integration, AnAdapterRequestPicksItsDeviceIgnoringCaseAndAnUnmatchedOneChoosesAutomatically)
{
    SKIP_WITHOUT_GPU();
    const ScopedEnvVar no_mode("KATAGLYPHIS_VK_GPU", "");
    std::string automatic;
    std::string relaunch;
    {
        const ScopedEnvVar no_request("KATAGLYPHIS_ADAPTER", "");
        const DeviceOnSurface run;
        automatic = run.inUse().entryLabel;
        relaunch = run.inUse().relaunchName;
    }
    {
        const ScopedEnvVar request("KATAGLYPHIS_ADAPTER", relaunch.c_str());
        const DeviceOnSurface run;
        EXPECT_EQ(run.inUse().relaunchName, relaunch) << "a restart on " << automatic << " chose another device";
        EXPECT_FALSE(run.device->adapterRequestUnmatched());
    }

    std::string shouted = automatic;
    std::ranges::transform(
      shouted, shouted.begin(), [](unsigned char character) { return static_cast<char>(std::toupper(character)); });
    {
        const ScopedEnvVar request("KATAGLYPHIS_ADAPTER", shouted.c_str());
        const DeviceOnSurface run;
        EXPECT_EQ(run.inUse().entryLabel, automatic) << "the request " << shouted << " chose another device";
        EXPECT_FALSE(run.device->adapterRequestUnmatched());
    }
    {
        const ScopedEnvVar request("KATAGLYPHIS_ADAPTER", "no such adapter on any host");
        const DeviceOnSurface run;
        EXPECT_TRUE(run.device->adapterRequestUnmatched());
        EXPECT_EQ(run.inUse().entryLabel, automatic) << "an unmatched request must choose as without one";
    }
}
