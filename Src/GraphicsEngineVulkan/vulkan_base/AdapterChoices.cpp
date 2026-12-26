module;

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "oxidant_bridge/adapters.h"
#include "vulkan_base/PhysicalDeviceChoices.hpp"

module kataglyphis.vulkan.adapter_choices;

namespace {

namespace ox = kataglyphis::oxidant::adapters;

rust::Slice<const std::uint8_t> bytes(std::string_view text)
{ return { reinterpret_cast<const std::uint8_t *>(text.data()), text.size() }; }

// The devices as Rust's rule reads them; the rank is how many score better.
rust::Box<ox::AdapterList> listed(std::span<const Kataglyphis::AdapterEntry> adapters,
  Kataglyphis::GpuSelectionMode mode)
{
    rust::Box<ox::AdapterList> list = ox::new_adapter_list();
    for (const Kataglyphis::AdapterEntry &entry : adapters) {
        const auto better = std::ranges::count_if(
          adapters, [&](const Kataglyphis::AdapterEntry &other) { return other.score > entry.score; });
        const std::string label = Kataglyphis::adapterEntryLabel(entry.label);
        list->add_adapter(bytes(label),
          bytes(entry.pciBusId),
          entry.usable(),
          Kataglyphis::adapterMatchesMode(entry.type, mode),
          static_cast<std::uint32_t>(better));
    }
    return list;
}

}// namespace

void Kataglyphis::nameAdapterEntries(std::span<AdapterEntry> adapters)
{
    const rust::Vec<ox::AdapterRow> rows = listed(adapters, GpuSelectionMode::Auto)->adapter_rows();
    for (std::size_t index = 0; index < std::min(adapters.size(), rows.size()); ++index) {
        adapters[index].entryLabel = std::string(rows[index].entry);
        adapters[index].relaunchName = std::string(rows[index].saved);
    }
}

auto Kataglyphis::chooseAdapter(std::span<const AdapterEntry> adapters,
  const std::optional<std::string> &name,
  GpuSelectionMode mode) -> std::optional<AdapterChoice>
{
    const ox::AdapterChoice choice = listed(adapters, mode)->choose_adapter(bytes(name.value_or(std::string{})));
    if (!choice.found) { return std::nullopt; }
    const bool named = name.has_value() && !choice.unmatched_request;
    return AdapterChoice{ .index = choice.index,
        .unmatchedRequest = choice.unmatched_request,
        .standIn = choice.stand_in,
        .unmatchedMode = !named && !adapterMatchesMode(adapters[choice.index].type, mode) };
}

auto Kataglyphis::adapterLabel(std::string_view name,
  std::uint32_t vendor,
  std::uint32_t device,
  std::string_view driver) -> std::string
{
    if (const std::string_view given = adapter_detail::trimmed(name); !given.empty()) { return std::string(given); }
    std::vector<std::string> parts;
    if (const char *known = adapterVendorName(vendor); known != nullptr) {
        parts.emplace_back(known);
    } else if (vendor != 0U) {
        parts.push_back("vendor " + adapter_detail::pciHex(vendor));
    }
    if (device != 0U) { parts.push_back(adapter_detail::pciHex(device)); }
    if (const std::string_view named = adapter_detail::trimmed(driver); !named.empty()) {
        parts.push_back("(" + std::string(named) + ")");
    }
    std::string label;
    for (const std::string &part : parts) { label += (label.empty() ? "" : " ") + part; }
    return label.empty() ? std::string("unknown adapter") : label;
}

auto Kataglyphis::adapterUnusableReason(const AdapterFacts &facts) -> std::string
{
    std::vector<const char *> missing;
    if (vk::apiVersionMajor(facts.apiVersion) < 1
        || (vk::apiVersionMajor(facts.apiVersion) == 1 && vk::apiVersionMinor(facts.apiVersion) < 3)) {
        missing.push_back("Vulkan 1.3");
    }
    if (facts.dynamicRendering != VK_TRUE) { missing.push_back("dynamicRendering"); }
    if (facts.synchronization2 != VK_TRUE) { missing.push_back("synchronization2"); }
    if (facts.timelineSemaphore != VK_TRUE) { missing.push_back("timelineSemaphore"); }
    if (facts.imageCubeArray != VK_TRUE) { missing.push_back("imageCubeArray"); }
    if (!facts.swapchainExtension) { missing.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME); }
    if (!facts.graphicsQueue) { missing.push_back("graphics queue"); }
    if (!facts.computeQueue) { missing.push_back("compute queue"); }
    if (!facts.presentQueue) { missing.push_back("presentation to the window"); }
    // Without the swapchain extension the surface was not queried, so its formats say nothing more.
    if (facts.swapchainExtension && !facts.surfaceFormatsAndModes) {
        missing.push_back("surface format or present mode");
    }
    std::string reason;
    for (const char *what : missing) { reason += std::string(reason.empty() ? "no " : ", no ") + what; }
    return reason;
}

auto Kataglyphis::splitAdapterArgument(std::span<const std::string> args) -> SplitAdapterArgument
{
    constexpr std::string_view kWithValue = "--adapter=";
    SplitAdapterArgument split;
    for (std::size_t index = 0; index < args.size(); ++index) {
        const std::string &arg = args[index];
        if (arg == "--") {
            split.terminator = split.rest.size();
            split.rest.insert(split.rest.end(), args.begin() + static_cast<std::ptrdiff_t>(index), args.end());
            break;
        }
        if (arg == kAdapterFlag) {
            split.adapter = index + 1 < args.size() ? std::optional<std::string>(args[++index]) : std::nullopt;
        } else if (arg.starts_with(kWithValue)) {
            split.adapter = arg.substr(kWithValue.size());
        } else {
            split.rest.push_back(arg);
        }
    }
    if (split.adapter.has_value() && adapter_detail::trimmed(*split.adapter).empty()) { split.adapter.reset(); }
    return split;
}

auto Kataglyphis::relaunchArguments(std::span<const std::string> args, std::string_view entry)
  -> std::vector<std::string>
{
    SplitAdapterArgument split = splitAdapterArgument(args);
    const auto at = split.rest.begin() + static_cast<std::ptrdiff_t>(split.terminator.value_or(split.rest.size()));
    split.rest.insert(at, { std::string(kAdapterFlag), std::string(entry) });
    return split.rest;
}

auto Kataglyphis::windowsCommandLine(std::span<const std::string> args) -> std::string
{
    std::string line;
    for (const std::string &arg : args) {
        if (!line.empty()) { line += ' '; }
        if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string::npos) {
            line += arg;
            continue;
        }
        line += '"';
        std::size_t backslashes = 0;
        for (const char character : arg) {
            if (character == '\\') {
                ++backslashes;
                continue;
            }
            // Backslashes double only before a quote, which then gets one of its own.
            line.append(character == '"' ? backslashes * 2 + 1 : backslashes, '\\');
            line += character;
            backslashes = 0;
        }
        line.append(backslashes * 2, '\\');
        line += '"';
    }
    return line;
}
