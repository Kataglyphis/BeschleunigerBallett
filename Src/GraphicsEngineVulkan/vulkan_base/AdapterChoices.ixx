module;

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "vulkan_base/PhysicalDeviceChoices.hpp"

export module kataglyphis.vulkan.adapter_choices;

// OxidANT's adapter.rs in Vulkan terms (BuildIntegrity.AdapterChoicesFollowRustsAdapterRs), its rule by the bridge.
export namespace Kataglyphis {

// The CLI flag and variable that name an adapter by a case-insensitive part of its entry label.
inline constexpr std::string_view kAdapterFlag = "--adapter";
inline constexpr std::string_view kAdapterEnv = "KATAGLYPHIS_ADAPTER";

enum class AdapterClass : std::uint8_t { Discrete, Integrated, Virtual, Cpu, Unknown };

constexpr auto adapterClassOf(vk::PhysicalDeviceType type) -> AdapterClass
{
    switch (type) {
    case vk::PhysicalDeviceType::eDiscreteGpu:
        return AdapterClass::Discrete;
    case vk::PhysicalDeviceType::eIntegratedGpu:
        return AdapterClass::Integrated;
    case vk::PhysicalDeviceType::eVirtualGpu:
        return AdapterClass::Virtual;
    case vk::PhysicalDeviceType::eCpu:
        return AdapterClass::Cpu;
    case vk::PhysicalDeviceType::eOther:
    default:
        return AdapterClass::Unknown;
    }
}

constexpr auto adapterClassName(AdapterClass type) -> const char *
{
    switch (type) {
    case AdapterClass::Discrete:
        return "Discrete GPU";
    case AdapterClass::Integrated:
        return "Integrated GPU";
    case AdapterClass::Virtual:
        return "Virtual GPU";
    case AdapterClass::Cpu:
        return "CPU";
    case AdapterClass::Unknown:
    default:
        return "Other";
    }
}

// The PCI vendor ids a renderer meets; nullptr for another.
constexpr auto adapterVendorName(std::uint32_t id) -> const char *
{
    switch (id) {
    case 0x8086:
        return "Intel";
    case 0x10de:
        return "NVIDIA";
    case 0x1002:
    case 0x1022:
        return "AMD";
    case 0x13b5:
        return "Arm";
    case 0x5143:
        return "Qualcomm";
    case 0x106b:
        return "Apple";
    case 0x1414:
        return "Microsoft";
    case 0x1010:
        return "Imagination";
    case 0x144d:
        return "Samsung";
    default:
        return nullptr;
    }
}

namespace adapter_detail {
    inline auto trimmed(std::string_view text) -> std::string_view
    {
        const auto blank = [](char character) { return std::isspace(static_cast<unsigned char>(character)) != 0; };
        while (!text.empty() && blank(text.front())) { text.remove_prefix(1); }
        while (!text.empty() && blank(text.back())) { text.remove_suffix(1); }
        return text;
    }

    // Rust's `{:#06x}`: 0x and at least four digits.
    inline auto pciHex(std::uint32_t value) -> std::string
    {
        constexpr std::string_view kDigits = "0123456789abcdef";
        std::string digits;
        for (std::uint32_t rest = value; rest != 0U || digits.size() < 4U; rest >>= 4U) {
            digits.insert(digits.begin(), kDigits[rest & 0xFU]);
        }
        return "0x" + digits;
    }
}// namespace adapter_detail

// The device's name; without one its PCI vendor and device id, then the driver, as Rust's label() writes them.
inline auto adapterLabel(std::string_view name, std::uint32_t vendor, std::uint32_t device, std::string_view driver)
  -> std::string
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

// One device's row of the adapter list before its twins are told apart: `NVIDIA RTX 2000 Ada (Vulkan)`.
inline auto adapterEntryLabel(std::string_view label) -> std::string { return std::string(label) + " (Vulkan)"; }

// wgpu's form of a card's PCI address, `0000:41:00.0`; empty for 0:0, which a driver without one reports.
inline auto pciBusId(const vk::PhysicalDevicePCIBusInfoPropertiesEXT &pci) -> std::string
{
    if (pci.pciBus == 0U && pci.pciDevice == 0U) { return {}; }
    std::array<char, 48> text{};
    std::snprintf(text.data(),
      text.size(),
      "%04x:%02x:%02x.%u",
      static_cast<unsigned>(pci.pciDomain),
      static_cast<unsigned>(pci.pciBus),
      static_cast<unsigned>(pci.pciDevice),
      static_cast<unsigned>(pci.pciFunction));
    return text.data();
}

// The command line's --adapter over KATAGLYPHIS_ADAPTER; a blank one names nothing.
inline auto adapterRequestName(std::optional<std::string> commandLine, std::optional<std::string> environment)
  -> std::optional<std::string>
{
    if (commandLine.has_value() && !adapter_detail::trimmed(*commandLine).empty()) { return commandLine; }
    if (environment.has_value() && !adapter_detail::trimmed(*environment).empty()) { return environment; }
    return std::nullopt;
}

// What the renderer requires of a device, as VulkanDevice::unusable_reason reads it.
struct AdapterFacts
{
    std::uint32_t apiVersion = 0;
    vk::Bool32 dynamicRendering = VK_FALSE;
    vk::Bool32 synchronization2 = VK_FALSE;
    vk::Bool32 timelineSemaphore = VK_FALSE;
    vk::Bool32 imageCubeArray = VK_FALSE;
    bool swapchainExtension = false;
    bool graphicsQueue = false;
    bool computeQueue = false;
    bool presentQueue = false;
    bool surfaceFormatsAndModes = false;
};

// Empty for a device the renderer can use, else everything it lacks: "no dynamicRendering, no synchronization2".
inline auto adapterUnusableReason(const AdapterFacts &facts) -> std::string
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

// One physical device as the list shows it and the choice reads it.
struct AdapterEntry
{
    std::string label;
    // The Renderer tab's row, and what a restart on the device passes to --adapter; nameAdapterEntries writes both.
    std::string entryLabel;
    std::string relaunchName{};
    // Its place on the PCI bus, which stays when the driver lists it elsewhere; empty where the driver tells none.
    std::string pciBusId{};
    AdapterClass type = AdapterClass::Unknown;
    PhysicalDeviceScore score{};
    // Empty when the renderer can use the device.
    std::string unusableReason;

    [[nodiscard]] bool usable() const { return unusableReason.empty(); }
};

struct AdapterChoice
{
    std::size_t index = 0;
    // A name was asked for and no usable adapter matched it.
    bool unmatchedRequest = false;
    // The named one of several identical cards is gone or unusable, and this one has its label.
    bool standIn = false;
    // --gpu asked for a type and no usable adapter is one.
    bool unmatchedMode = false;
    // GCC 16.2 segfaults on a defaulted operator== in an exported struct; this compares the same members.
    friend bool operator==(const AdapterChoice &a, const AdapterChoice &b)
    {
        return a.index == b.index && a.unmatchedRequest == b.unmatchedRequest && a.standIn == b.standIn
               && a.unmatchedMode == b.unmatchedMode;
    }
};

constexpr auto adapterMatchesMode(AdapterClass type, GpuSelectionMode mode) -> bool
{
    switch (mode) {
    case GpuSelectionMode::Dedicated:
        return type == AdapterClass::Discrete;
    case GpuSelectionMode::Integrated:
        return type == AdapterClass::Integrated;
    case GpuSelectionMode::Auto:
    default:
        return true;
    }
}

// Writes each device's row and relaunch name: identical cards are numbered, and a restart tells them apart by bus id.
void nameAdapterEntries(std::span<AdapterEntry> adapters);

// The device `name` names, then --gpu's type, then any usable one; a score tie: first listed.
[[nodiscard]] auto chooseAdapter(std::span<const AdapterEntry> adapters,
  const std::optional<std::string> &name,
  GpuSelectionMode mode) -> std::optional<AdapterChoice>;

// The adapter a relaunch name means: where it is listed, or why it cannot be had.
struct NamedAdapter
{
    std::optional<std::size_t> index;
    std::string refusal;
};

// What Use moves to: the card somebody pressed and never another, so one that went away is not replaced silently.
inline auto namedAdapter(std::span<const AdapterEntry> adapters, std::string_view relaunchName) -> NamedAdapter
{
    const std::optional<AdapterChoice> choice =
      chooseAdapter(adapters, std::string(relaunchName), GpuSelectionMode::Auto);
    // A saved name may also mean another card by a part of its label or an identical one; a pressed row may not.
    if (choice.has_value() && !choice->unmatchedRequest && !choice->standIn
        && relaunchName.starts_with(adapterEntryLabel(adapters[choice->index].label))) {
        return { .index = choice->index, .refusal = {} };
    }
    const auto listed = std::ranges::find_if(
      adapters, [relaunchName](const AdapterEntry &entry) { return entry.relaunchName == relaunchName; });
    if (listed == adapters.end() || listed->usable()) {
        return { .index = std::nullopt, .refusal = "it is not listed any more" };
    }
    return { .index = std::nullopt, .refusal = "the renderer cannot use it: " + listed->unusableReason };
}

// The editor's error notice after a move that did not happen.
inline auto adapterRefusedText(std::string_view adapter, std::string_view reason) -> std::string
{ return "Could not switch to " + std::string(adapter) + ": " + std::string(reason); }

// The status bar's word beside the adapter and the tooltip that explains it.
struct AdapterHint
{
    const char *text;
    const char *tooltip;
};

// Rust's NATIVE_INTEGRATED, but Use restarts nothing; a function, as Sphinx's C++ parser rejects this initializer.
constexpr auto nativeIntegratedHint() -> AdapterHint
{
    return { .text = "Integrated GPU",
        .tooltip =
          "A discrete GPU is available: Renderer > Adapter > Use switches to it, and --adapter <name> or "
          "KATAGLYPHIS_ADAPTER=<name> starts on it." };
}

// Rust's native hint: on an integrated adapter while a usable discrete one is listed.
inline auto adapterHint(std::span<const AdapterEntry> adapters, std::size_t inUse) -> std::optional<AdapterHint>
{
    if (inUse >= adapters.size() || adapters[inUse].type != AdapterClass::Integrated) { return std::nullopt; }
    const bool discrete = std::ranges::any_of(
      adapters, [](const AdapterEntry &entry) { return entry.usable() && entry.type == AdapterClass::Discrete; });
    return discrete ? std::optional<AdapterHint>(nativeIntegratedHint()) : std::nullopt;
}

struct SplitAdapterArgument
{
    std::optional<std::string> adapter;
    std::vector<std::string> rest;
    // Where absl's `--` sits in `rest`, if anywhere: what follows it is positional, an `--adapter` too.
    std::optional<std::size_t> terminator;
};

// The command line without its --adapter (spaced or with `=`), and that adapter; the last one wins.
inline auto splitAdapterArgument(std::span<const std::string> args) -> SplitAdapterArgument
{
    constexpr std::string_view kWithValue = "--adapter=";
    SplitAdapterArgument split;
    for (std::size_t index = 0; index < args.size(); ++index) {
        const std::string &arg = args[index];
        if (arg == "--") {
            split.terminator = split.rest.size();
            // One by one: vector::insert here makes GCC 16.2 mangle its iterators twice in an importer.
            for (const std::string &positional : args.subspan(index)) { split.rest.push_back(positional); }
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

// A restart's arguments with --adapter replaced, put before a `--` lest it read as two positionals.
inline auto relaunchArguments(std::span<const std::string> args, std::string_view entry) -> std::vector<std::string>
{
    const SplitAdapterArgument split = splitAdapterArgument(args);
    const std::size_t at = split.terminator.value_or(split.rest.size());
    std::vector<std::string> relaunch;
    for (std::size_t index = 0; index <= split.rest.size(); ++index) {
        if (index == at) {
            relaunch.emplace_back(kAdapterFlag);
            relaunch.emplace_back(entry);
        }
        if (index < split.rest.size()) { relaunch.push_back(split.rest[index]); }
    }
    return relaunch;
}

// CreateProcessW's command line, which CommandLineToArgvW and the CRT split back into exactly `args`.
inline auto windowsCommandLine(std::span<const std::string> args) -> std::string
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

}// namespace Kataglyphis
