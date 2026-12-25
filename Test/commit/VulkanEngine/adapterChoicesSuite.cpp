// The adapter rows and choice through the bridge, the restart's arguments on adapter.rs's cases, the unusable reasons.

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <vulkan/vulkan.hpp>

#include "vulkan_base/PhysicalDeviceChoices.hpp"
import kataglyphis.vulkan.adapter_choices;

namespace {

using Kataglyphis::AdapterChoice;
using Kataglyphis::AdapterClass;
using Kataglyphis::AdapterEntry;
using Kataglyphis::GpuSelectionMode;

AdapterEntry adapter(const char *label, vk::PhysicalDeviceType type, bool usable = true, const char *pciBusId = "")
{
    vk::PhysicalDeviceProperties properties{};
    properties.deviceType = type;
    properties.limits.maxImageDimension2D = 16384;
    return AdapterEntry{ .label = label,
        .entryLabel = {},
        .pciBusId = pciBusId,
        .type = Kataglyphis::adapterClassOf(type),
        .score = Kataglyphis::scorePhysicalDevice(properties),
        .unusableReason = usable ? "" : "no dynamicRendering" };
}

// A laptop with a CPU rasterizer first and two external GPUs last.
std::vector<AdapterEntry> laptop(std::array<bool, 5> usable = { true, true, true, true, true })
{
    using T = vk::PhysicalDeviceType;
    return {
        adapter("Microsoft Basic Render Driver", T::eCpu, usable[0]),
        adapter("Intel(R) UHD Graphics", T::eIntegratedGpu, usable[1]),
        adapter("NVIDIA RTX 2000 Ada Generation Laptop GPU", T::eDiscreteGpu, usable[2]),
        adapter("AMD Radeon(TM) Graphics", T::eIntegratedGpu, usable[3]),
        adapter("Intel(R) Arc(TM) A770 Graphics", T::eDiscreteGpu, usable[4]),
    };
}

std::optional<std::size_t> chosenIndex(const std::vector<AdapterEntry> &adapters,
  GpuSelectionMode mode = GpuSelectionMode::Auto)
{
    const std::optional<AdapterChoice> choice = Kataglyphis::chooseAdapter(adapters, std::nullopt, mode);
    return choice.has_value() ? std::optional<std::size_t>(choice->index) : std::nullopt;
}

AdapterChoice
  pick(const std::vector<AdapterEntry> &adapters, const char *name, GpuSelectionMode mode = GpuSelectionMode::Auto)
{ return Kataglyphis::chooseAdapter(adapters, std::string(name), mode).value_or(AdapterChoice{ .index = 99 }); }

// CommandLineToArgvW's rules for every argument after the program, which windowsCommandLine must survive.
std::vector<std::string> splitLikeCommandLineToArgvW(std::string_view line)
{
    std::vector<std::string> args;
    std::size_t at = 0;
    while (at < line.size()) {
        while (at < line.size() && (line[at] == ' ' || line[at] == '\t')) { ++at; }
        if (at == line.size()) { break; }
        std::string arg;
        bool quoted = false;
        while (at < line.size() && (quoted || (line[at] != ' ' && line[at] != '\t'))) {
            std::size_t backslashes = 0;
            while (at < line.size() && line[at] == '\\') {
                ++backslashes;
                ++at;
            }
            if (at < line.size() && line[at] == '"') {
                arg.append(backslashes / 2, '\\');
                if (backslashes % 2 == 1) {
                    arg += '"';
                } else {
                    quoted = !quoted;
                }
                ++at;
            } else {
                arg.append(backslashes, '\\');
                if (at < line.size() && (quoted || (line[at] != ' ' && line[at] != '\t'))) { arg += line[at++]; }
            }
        }
        args.push_back(arg);
    }
    return args;
}

}// namespace

TEST(AdapterChoicesUnit, TheAutomaticChoicePrefersDiscreteAndNeverACpuWhileHardwareIsUsable)
{
    EXPECT_EQ(chosenIndex(laptop()), 2U);
    // Rust's LowPower; --gpu integrated is the C++ way to ask for the integrated GPU.
    EXPECT_EQ(chosenIndex(laptop(), GpuSelectionMode::Integrated), 1U);
    EXPECT_EQ(chosenIndex(laptop({ true, false, false, true, false })), 3U);
    EXPECT_EQ(chosenIndex(laptop({ true, false, false, false, false })), 0U);
    EXPECT_EQ(chosenIndex(laptop({ false, false, false, false, false })), std::nullopt);
}

// Rust's rule through the bridge; its own cases are adapter_list.rs's.
TEST(AdapterChoicesUnit, ARequestMatchesPartOfTheEntryLabelIgnoringCase)
{
    const std::vector<AdapterEntry> adapters = laptop();
    EXPECT_EQ(pick(adapters, "uhd"), AdapterChoice{ .index = 1 });
    EXPECT_EQ(pick(adapters, "  UHD ").index, 1U) << "the request is trimmed";
    EXPECT_EQ(pick(adapters, "amd radeon(tm) graphics (vulkan)").index, 3U);
    EXPECT_EQ(pick(adapters, "basic render").index, 0U) << "an explicit request may name a CPU adapter";
    EXPECT_EQ(pick(adapters, "geforce"), (AdapterChoice{ .index = 2, .unmatchedRequest = true }));
    EXPECT_EQ(pick(laptop({ true, true, false, true, false }), "nvidia"),
      (AdapterChoice{ .index = 1, .unmatchedRequest = true }))
      << "an unusable adapter is never chosen, even by name";
}

TEST(AdapterChoicesUnit, ANameGoesBeforeTheGpuModeWhichDecidesWhenNoneMatches)
{
    const std::vector<AdapterEntry> adapters = laptop();
    EXPECT_EQ(pick(adapters, "uhd", GpuSelectionMode::Dedicated), AdapterChoice{ .index = 1 });
    EXPECT_EQ(
      pick(adapters, "geforce", GpuSelectionMode::Integrated), (AdapterChoice{ .index = 1, .unmatchedRequest = true }));
    const std::optional<AdapterChoice> no_discrete =
      Kataglyphis::chooseAdapter(laptop({ true, true, false, true, false }), std::nullopt, GpuSelectionMode::Dedicated);
    EXPECT_EQ(no_discrete, (AdapterChoice{ .index = 1, .unmatchedMode = true }));
}

TEST(AdapterChoicesUnit, TheCommandLinesNameGoesOverTheVariableAndABlankOneNamesNothing)
{
    using Kataglyphis::adapterRequestName;
    EXPECT_EQ(adapterRequestName(std::string("nvidia"), std::string("uhd")), "nvidia");
    EXPECT_EQ(adapterRequestName(std::nullopt, std::string("uhd")), "uhd");
    EXPECT_EQ(adapterRequestName(std::string("  "), std::string("uhd")), "uhd");
    EXPECT_EQ(adapterRequestName(std::string(""), std::string(" \t")), std::nullopt);
    EXPECT_EQ(adapterRequestName(std::nullopt, std::nullopt), std::nullopt);
}

TEST(AdapterChoicesUnit, ARelaunchKeepsTheArgumentsAndReplacesTheAdapter)
{
    const std::vector<std::string> args = { "scene.glb", "--adapter", "uhd", "--adapter=old" };
    const Kataglyphis::SplitAdapterArgument split = Kataglyphis::splitAdapterArgument(args);
    EXPECT_EQ(split.adapter, "old") << "the last one wins";
    EXPECT_EQ(split.rest, std::vector<std::string>{ "scene.glb" });
    EXPECT_EQ(Kataglyphis::relaunchArguments(args, "NVIDIA RTX 2000 Ada Generation Laptop GPU (Vulkan)"),
      (std::vector<std::string>{ "scene.glb", "--adapter", "NVIDIA RTX 2000 Ada Generation Laptop GPU (Vulkan)" }));
    const std::vector<std::string> dangling = { "--adapter" };
    EXPECT_EQ(Kataglyphis::splitAdapterArgument(dangling).adapter, std::nullopt);
    EXPECT_TRUE(Kataglyphis::splitAdapterArgument(dangling).rest.empty());
    // The C++ flags beside it stay, --gpu among them: the name goes first, and --gpu only decides when none matches.
    const std::vector<std::string> flags = { "--gpu=integrated", "--adapter=", "--check_resources=false" };
    EXPECT_EQ(Kataglyphis::splitAdapterArgument(flags).adapter, std::nullopt) << "a blank adapter names none";
    EXPECT_EQ(Kataglyphis::relaunchArguments(flags, "llvmpipe (LLVM 21.1.8, 256 bits) (Vulkan)"),
      (std::vector<std::string>{
        "--gpu=integrated", "--check_resources=false", "--adapter", "llvmpipe (LLVM 21.1.8, 256 bits) (Vulkan)" }));
}

// absl ends its flags at `--`: the new --adapter goes before it, and one after it is a positional argument.
TEST(AdapterChoicesUnit, ARelaunchPutsTheAdapterBeforeTheFlagTerminator)
{
    const std::vector<std::string> args = { "--adapter=uhd", "--", "--adapter", "scene.glb" };
    const Kataglyphis::SplitAdapterArgument split = Kataglyphis::splitAdapterArgument(args);
    EXPECT_EQ(split.adapter, "uhd");
    EXPECT_EQ(split.rest, (std::vector<std::string>{ "--", "--adapter", "scene.glb" }));
    EXPECT_EQ(split.terminator, 0U);
    EXPECT_EQ(Kataglyphis::relaunchArguments(args, "llvmpipe (Vulkan)"),
      (std::vector<std::string>{ "--adapter", "llvmpipe (Vulkan)", "--", "--adapter", "scene.glb" }));
    const std::vector<std::string> scene = { "--gpu=integrated", "--", "scene.glb" };
    EXPECT_EQ(Kataglyphis::relaunchArguments(scene, "uhd"),
      (std::vector<std::string>{ "--gpu=integrated", "--adapter", "uhd", "--", "scene.glb" }));
}

// Two identical GPUs, which the driver lists the other way round after the restart.
TEST(AdapterChoicesUnit, ARelaunchOnATwinFindsItsCardInAnyOrder)
{
    using T = vk::PhysicalDeviceType;
    std::vector<AdapterEntry> adapters = { adapter("Intel(R) UHD Graphics", T::eIntegratedGpu, true, "0000:00:02.0"),
        adapter("NVIDIA GeForce RTX 4090", T::eDiscreteGpu, true, "0000:01:00.0"),
        adapter("NVIDIA GeForce RTX 4090", T::eDiscreteGpu, true, "0000:41:00.0") };
    Kataglyphis::nameAdapterEntries(adapters);
    EXPECT_EQ(adapters[0].entryLabel, "Intel(R) UHD Graphics (Vulkan)");
    EXPECT_EQ(adapters[0].relaunchName, adapters[0].entryLabel) << "a card of its own keeps its readable name";
    EXPECT_EQ(adapters[1].entryLabel, "NVIDIA GeForce RTX 4090 (Vulkan) #1");
    EXPECT_EQ(adapters[2].entryLabel, "NVIDIA GeForce RTX 4090 (Vulkan) #2");
    const std::string right = adapters[2].relaunchName;
    EXPECT_EQ(right, "NVIDIA GeForce RTX 4090 (Vulkan) [0000:41:00.0]");

    std::swap(adapters[1], adapters[2]);
    EXPECT_EQ(pick(adapters, right.c_str()), AdapterChoice{ .index = 1 });
    EXPECT_EQ(pick(adapters, "NVIDIA GeForce RTX 4090 (Vulkan) #2").index, 2U) << "an old name counts as listed";
    adapters.erase(adapters.begin() + 1);
    EXPECT_EQ(pick(adapters, right.c_str()), (AdapterChoice{ .index = 1, .standIn = true }));
    EXPECT_FALSE(pick(adapters, right.c_str(), GpuSelectionMode::Integrated).unmatchedMode) << "a name goes first";
}

TEST(AdapterChoicesUnit, APciAddressReadsAsWgpuWritesIt)
{
    vk::PhysicalDevicePCIBusInfoPropertiesEXT pci{};
    EXPECT_EQ(Kataglyphis::pciBusId(pci), "") << "no address";
    pci.pciBus = 0x41;
    EXPECT_EQ(Kataglyphis::pciBusId(pci), "0000:41:00.0");
    pci.pciDomain = 0x10000;
    pci.pciBus = 0;
    pci.pciDevice = 0x1f;
    pci.pciFunction = 7;
    EXPECT_EQ(Kataglyphis::pciBusId(pci), "10000:00:1f.7");
}

TEST(AdapterChoicesUnit, TheWindowsCommandLineSplitsBackIntoTheSameArguments)
{
    const std::vector<std::string> args = { R"(C:\Program Files\BeschleunigerBallett\bin\BeschleunigerBallett.exe)",
        "scene.glb",
        "--adapter",
        "NVIDIA RTX 2000 Ada Generation Laptop GPU (Vulkan)",
        "",
        R"(a"b)",
        R"(C:\my scenes\)",
        R"(a\\"b)",
        R"(plain\dir\)" };
    const std::string line = Kataglyphis::windowsCommandLine(args);
    EXPECT_EQ(line,
      R"x("C:\Program Files\BeschleunigerBallett\bin\BeschleunigerBallett.exe" scene.glb --adapter )x"
      R"x("NVIDIA RTX 2000 Ada Generation Laptop GPU (Vulkan)" "" "a\"b" "C:\my scenes\\" "a\\\\\"b" plain\dir\)x");
    EXPECT_EQ(splitLikeCommandLineToArgvW(line), args);
}

TEST(AdapterChoicesUnit, TheUnusableReasonListsEverythingTheDeviceLacks)
{
    using Kataglyphis::AdapterFacts;
    const AdapterFacts usable{ .apiVersion = vk::makeApiVersion(0, 1, 4, 0),
        .dynamicRendering = VK_TRUE,
        .synchronization2 = VK_TRUE,
        .timelineSemaphore = VK_TRUE,
        .imageCubeArray = VK_TRUE,
        .swapchainExtension = true,
        .graphicsQueue = true,
        .computeQueue = true,
        .presentQueue = true,
        .surfaceFormatsAndModes = true };
    EXPECT_EQ(Kataglyphis::adapterUnusableReason(usable), "");

    AdapterFacts old = usable;
    old.apiVersion = vk::makeApiVersion(0, 1, 2, 0);
    old.dynamicRendering = VK_FALSE;
    old.synchronization2 = VK_FALSE;
    EXPECT_EQ(Kataglyphis::adapterUnusableReason(old), "no Vulkan 1.3, no dynamicRendering, no synchronization2");

    AdapterFacts headless = usable;
    headless.swapchainExtension = false;
    headless.surfaceFormatsAndModes = false;
    headless.presentQueue = false;
    EXPECT_EQ(Kataglyphis::adapterUnusableReason(headless), "no VK_KHR_swapchain, no presentation to the window")
      << "a device without the swapchain extension was never asked for surface formats";

    AdapterFacts partial = usable;
    partial.imageCubeArray = VK_FALSE;
    partial.computeQueue = false;
    partial.surfaceFormatsAndModes = false;
    EXPECT_EQ(Kataglyphis::adapterUnusableReason(partial),
      "no imageCubeArray, no compute queue, no surface format or present mode");

    // The upload queue counts its fills on a timeline semaphore.
    AdapterFacts untimed = usable;
    untimed.timelineSemaphore = VK_FALSE;
    EXPECT_EQ(Kataglyphis::adapterUnusableReason(untimed), "no timelineSemaphore");
}

TEST(AdapterChoicesUnit, ANamelessAdapterIsLabelledFromItsPciIdsAndDriver)
{
    using Kataglyphis::adapterLabel;
    EXPECT_EQ(adapterLabel("", 0x8086, 0x9a49, "Intel open-source Mesa driver"),
      "Intel 0x9a49 (Intel open-source Mesa driver)");
    EXPECT_EQ(adapterLabel("", 0xabcd, 0x9a49, ""), "vendor 0xabcd 0x9a49");
    EXPECT_EQ(adapterLabel("", 0x10de, 0x10, ""), "NVIDIA 0x0010");
    EXPECT_EQ(adapterLabel("  Named GPU ", 0x8086, 0x9a49, ""), "Named GPU");
    EXPECT_EQ(adapterLabel("", 0, 0, " "), "unknown adapter");
    EXPECT_EQ(Kataglyphis::adapterEntryLabel("Intel(R) UHD Graphics"), "Intel(R) UHD Graphics (Vulkan)");
}

TEST(AdapterChoicesUnit, EachDeviceTypeHasItsClassAndAName)
{
    using T = vk::PhysicalDeviceType;
    EXPECT_EQ(Kataglyphis::adapterClassOf(T::eDiscreteGpu), AdapterClass::Discrete);
    EXPECT_EQ(Kataglyphis::adapterClassOf(T::eIntegratedGpu), AdapterClass::Integrated);
    EXPECT_EQ(Kataglyphis::adapterClassOf(T::eVirtualGpu), AdapterClass::Virtual);
    EXPECT_EQ(Kataglyphis::adapterClassOf(T::eCpu), AdapterClass::Cpu);
    EXPECT_EQ(Kataglyphis::adapterClassOf(T::eOther), AdapterClass::Unknown);
    EXPECT_STREQ(Kataglyphis::adapterClassName(AdapterClass::Cpu), "CPU");
    EXPECT_STREQ(Kataglyphis::adapterClassName(AdapterClass::Discrete), "Discrete GPU");
}

TEST(AdapterChoicesUnit, TheHintNamesTheSwitchOnlyWhileAUsableDiscreteGpuIsListed)
{
    const std::optional<Kataglyphis::AdapterHint> hint = Kataglyphis::adapterHint(laptop(), 1);
    ASSERT_TRUE(hint.has_value());
    EXPECT_STREQ(hint->text, "Integrated GPU");
    EXPECT_NE(std::string_view(hint->tooltip).find("--adapter"), std::string_view::npos) << hint->tooltip;
    EXPECT_FALSE(Kataglyphis::adapterHint(laptop({ true, true, false, true, false }), 1).has_value());
    EXPECT_FALSE(Kataglyphis::adapterHint(laptop(), 2).has_value()) << "a discrete adapter needs no hint";
    EXPECT_FALSE(Kataglyphis::adapterHint(laptop(), 0).has_value());
    EXPECT_FALSE(Kataglyphis::adapterHint(laptop(), 7).has_value());
}

// Use moves to the card somebody pressed: a part of a label, another adapter or an unusable one is no answer to it.
TEST(AdapterChoicesUnit, AMoveTakesTheWholeEntryAndSaysWhyItCannotHaveIt)
{
    std::vector<AdapterEntry> adapters = laptop({ true, true, false, true, true });
    Kataglyphis::nameAdapterEntries(adapters);
    const Kataglyphis::NamedAdapter named = Kataglyphis::namedAdapter(adapters, adapters[3].relaunchName);
    EXPECT_EQ(named.index, 3U);
    EXPECT_TRUE(named.refusal.empty()) << named.refusal;

    EXPECT_EQ(Kataglyphis::namedAdapter(adapters, "uhd").index, std::nullopt) << "a part of a label names no row";
    EXPECT_EQ(Kataglyphis::namedAdapter(adapters, "Radeon Graphics (Vulkan)").refusal, "it is not listed any more");
    const Kataglyphis::NamedAdapter unusable = Kataglyphis::namedAdapter(adapters, adapters[2].relaunchName);
    EXPECT_EQ(unusable.index, std::nullopt);
    EXPECT_TRUE(unusable.refusal.ends_with(adapters[2].unusableReason)) << unusable.refusal;
    EXPECT_EQ(Kataglyphis::adapterRefusedText("A (Vulkan)", "it is not listed any more"),
      "Could not switch to A (Vulkan): it is not listed any more");
}

// A restart settles for the other of two identical cards; a move that does not find the pressed one stays where it is.
TEST(AdapterChoicesUnit, AMoveFindsATwinByItsPlaceAndTakesNoOtherForIt)
{
    using T = vk::PhysicalDeviceType;
    std::vector<AdapterEntry> adapters = { adapter("NVIDIA GeForce RTX 4090", T::eDiscreteGpu, true, "0000:41:00.0"),
        adapter("NVIDIA GeForce RTX 4090", T::eDiscreteGpu, true, "0000:01:00.0") };
    Kataglyphis::nameAdapterEntries(adapters);
    const std::string left = adapters[1].relaunchName;
    EXPECT_EQ(Kataglyphis::namedAdapter(adapters, left).index, 1U);
    adapters.erase(adapters.begin());
    Kataglyphis::nameAdapterEntries(adapters);
    EXPECT_EQ(Kataglyphis::namedAdapter(adapters, left).index, 0U) << "the card is still there, only its twin is gone";
    adapters[0].pciBusId = "0000:41:00.0";
    EXPECT_EQ(Kataglyphis::namedAdapter(adapters, left).refusal, "it is not listed any more");
}
