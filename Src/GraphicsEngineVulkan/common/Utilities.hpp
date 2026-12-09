#pragma once

#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <utility>
#include <vector>

#include "common/EnvironmentVariable.hpp"
#include "host_device_shared_vars.hpp"
#include <spdlog/spdlog.h>
#include <vulkan/vulkan.hpp>

namespace Kataglyphis {
// Exceptions are disabled, so a failed creation/allocation call logs critical and aborts instead of throwing.
[[noreturn]] inline void vkFail(std::string_view message)
{
    spdlog::critical(message);
    std::abort();
}

inline void vkCheck(vk::Result result, std::string_view message)
{
    if (result != vk::Result::eSuccess) { vkFail(message); }
}

inline void vkCheck(VkResult result, std::string_view message) { vkCheck(static_cast<vk::Result>(result), message); }

// Unwraps a vulkan.hpp ResultValue, so a call site cannot read .value without checking .result.
template<typename T> [[nodiscard]] auto vkCheck(vk::ResultValue<T> &&resultValue, std::string_view message) -> T
{
    vkCheck(resultValue.result, message);
    return std::move(resultValue.value);
}

// Two-call enumeration through the pointer overloads, which return the failure where the enhanced ones assert first.
// The list can grow between the calls, so eIncomplete repeats the pair. A failed call yields its result and no entries.
template<typename T, typename Count = uint32_t, typename Enumerate>
[[nodiscard]] auto vkEnumerate(Enumerate &&enumerate) -> std::pair<vk::Result, std::vector<T>>
{
    for (;;) {
        Count count{};
        vk::Result result = enumerate(&count, nullptr);
        if (result != vk::Result::eSuccess) { return { result, {} }; }

        std::vector<T> entries(count);
        result = enumerate(&count, entries.data());
        if (result == vk::Result::eIncomplete) { continue; }
        if (result != vk::Result::eSuccess) { return { result, {} }; }

        entries.resize(count);
        return { result, std::move(entries) };
    }
}

// Debug always validates; a Release build when KATAGLYPHIS_VULKAN_VALIDATION is set, as the Windows lavapipe lane does.
inline bool validationLayersEnabled()
{
#ifdef NDEBUG
    static const bool enabled = environmentFlag("KATAGLYPHIS_VULKAN_VALIDATION");
    return enabled;
#else
    return true;
#endif
}
}// namespace Kataglyphis