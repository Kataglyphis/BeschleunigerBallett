// ScopedDispatchFault hooks the default dispatcher; scopes that nest share its hooks and leave the real entries behind.

#include "ScopedDispatchFault.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <utility>
#include <vulkan/vulkan.hpp>

namespace {

using Kataglyphis::TestSupport::DispatchFault;
using Kataglyphis::TestSupport::FaultedBuffers;
using Kataglyphis::TestSupport::ScopedDispatchFault;

int fake_resets = 0;

VKAPI_ATTR VkResult VKAPI_CALL fakeReset(VkCommandBuffer /*commands*/, VkCommandBufferResetFlags /*flags*/)
{
    ++fake_resets;
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL fakeBegin(VkCommandBuffer /*commands*/, const VkCommandBufferBeginInfo * /*info*/)
{ return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL fakeEnd(VkCommandBuffer /*commands*/) { return VK_SUCCESS; }

// Stands in for a driver's reset, begin and end, and puts the dispatcher's own entries back after the scope.
class ScopedFakeCommandEntries
{
  public:
    ScopedFakeCommandEntries()
      : reset(std::exchange(VULKAN_HPP_DEFAULT_DISPATCHER.vkResetCommandBuffer, &fakeReset)),
        begin(std::exchange(VULKAN_HPP_DEFAULT_DISPATCHER.vkBeginCommandBuffer, &fakeBegin)),
        end(std::exchange(VULKAN_HPP_DEFAULT_DISPATCHER.vkEndCommandBuffer, &fakeEnd))
    { fake_resets = 0; }
    ScopedFakeCommandEntries(const ScopedFakeCommandEntries &) = delete;
    ScopedFakeCommandEntries &operator=(const ScopedFakeCommandEntries &) = delete;
    ScopedFakeCommandEntries(ScopedFakeCommandEntries &&) = delete;
    ScopedFakeCommandEntries &operator=(ScopedFakeCommandEntries &&) = delete;
    ~ScopedFakeCommandEntries()
    {
        VULKAN_HPP_DEFAULT_DISPATCHER.vkResetCommandBuffer = reset;
        VULKAN_HPP_DEFAULT_DISPATCHER.vkBeginCommandBuffer = begin;
        VULKAN_HPP_DEFAULT_DISPATCHER.vkEndCommandBuffer = end;
    }

  private:
    PFN_vkResetCommandBuffer reset;
    PFN_vkBeginCommandBuffer begin;
    PFN_vkEndCommandBuffer end;
};

// The fakes never read a handle, so any value stands for a command buffer.
VkCommandBuffer fakeCommands(std::uintptr_t handle) { return reinterpret_cast<VkCommandBuffer>(handle); }

constexpr VkCommandBufferBeginInfo kBeginInfo{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, 0, nullptr };

}// namespace

// Each fault that watched resets hooked them again, so the second saved the first hook as the real entry.
TEST(ScopedDispatchFaultUnit, TwoFaultsWatchingResetsShareOneHookAndPutTheRealEntryBack)
{
    const ScopedFakeCommandEntries fakes;
    auto &dispatcher = VULKAN_HPP_DEFAULT_DISPATCHER;
    {
        const ScopedDispatchFault begin(
          DispatchFault::Begin, 0, VK_ERROR_OUT_OF_HOST_MEMORY, FaultedBuffers::ResetInScope);
        const ScopedDispatchFault end(DispatchFault::End, 0, VK_ERROR_OUT_OF_HOST_MEMORY, FaultedBuffers::ResetInScope);
        // Checked before a reset goes through: a hook saved as the real entry would call itself forever.
        ASSERT_TRUE(Kataglyphis::TestSupport::dispatch_faults::reset_route.real == &fakeReset)
          << "the second fault saved the first's hook as the driver's reset";
        EXPECT_EQ(dispatcher.vkResetCommandBuffer(fakeCommands(1), 0), VK_SUCCESS);
        EXPECT_EQ(fake_resets, 1) << "the reset did not reach the driver exactly once";
        EXPECT_EQ(dispatcher.vkBeginCommandBuffer(fakeCommands(1), &kBeginInfo), VK_ERROR_OUT_OF_HOST_MEMORY);
        EXPECT_EQ(dispatcher.vkEndCommandBuffer(fakeCommands(1)), VK_ERROR_OUT_OF_HOST_MEMORY);
        EXPECT_EQ(dispatcher.vkEndCommandBuffer(fakeCommands(2)), VK_SUCCESS) << "a buffer never reset was faulted";
    }
    EXPECT_TRUE(dispatcher.vkResetCommandBuffer == &fakeReset) << "the reset hook outlived both faults";
    EXPECT_TRUE(dispatcher.vkBeginCommandBuffer == &fakeBegin);
    EXPECT_TRUE(dispatcher.vkEndCommandBuffer == &fakeEnd);
}

// The buffers a fault fails were one setting for every fault, so a fault on any buffer took another's filter.
TEST(ScopedDispatchFaultUnit, AFaultOnAnyBufferIgnoresTheResetFilterOfAnother)
{
    const ScopedFakeCommandEntries fakes;
    auto &dispatcher = VULKAN_HPP_DEFAULT_DISPATCHER;
    const ScopedDispatchFault end(DispatchFault::End, 0, VK_ERROR_OUT_OF_HOST_MEMORY, FaultedBuffers::ResetInScope);
    const ScopedDispatchFault begin(DispatchFault::Begin, 0, VK_ERROR_OUT_OF_HOST_MEMORY);
    EXPECT_EQ(dispatcher.vkBeginCommandBuffer(fakeCommands(3), &kBeginInfo), VK_ERROR_OUT_OF_HOST_MEMORY)
      << "the fault on any buffer spared one never reset";
    EXPECT_EQ(dispatcher.vkEndCommandBuffer(fakeCommands(3)), VK_SUCCESS) << "the reset filter let a buffer through";
    EXPECT_EQ(begin.calls(), 1);
    EXPECT_EQ(end.calls(), 0);
}
