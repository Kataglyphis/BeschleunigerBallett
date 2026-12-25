module;

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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
