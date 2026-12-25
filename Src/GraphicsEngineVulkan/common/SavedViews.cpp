// Saved views and flights from OxidANT; a plain translation unit, as the bridge header needs.
#include "common/SavedViews.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "oxidant_bridge/views.h"

namespace Kataglyphis {

namespace bridge = kataglyphis::oxidant::views;

namespace {

    // The one list of modes both ways go by; a number the bridge does not know is forward there and here.
    constexpr std::array kModes = {
        std::pair{ ViewMode::Forward, bridge::ViewMode::Forward },
        std::pair{ ViewMode::Deferred, bridge::ViewMode::Deferred },
        std::pair{ ViewMode::RayTraced, bridge::ViewMode::RayTraced },
        std::pair{ ViewMode::PathTraced, bridge::ViewMode::PathTraced },
    };

    auto toBridge(ViewMode mode) -> bridge::ViewMode
    {
        for (const auto &[ours, theirs] : kModes) {
            if (ours == mode) { return theirs; }
        }
        return bridge::ViewMode::Forward;
    }

    auto fromBridge(bridge::ViewMode mode) -> ViewMode
    {
        for (const auto &[ours, theirs] : kModes) {
            if (theirs == mode) { return ours; }
        }
        return ViewMode::Forward;
    }

    auto toBridge(const ViewCamera &camera) -> bridge::ViewCamera
    {
        return bridge::ViewCamera{ .eye = camera.eye,
            .yaw_deg = camera.yaw,
            .pitch_deg = camera.pitch,
            .fov_y_deg = camera.fov,
            .near_plane = camera.nearPlane,
            .far_plane = camera.farPlane };
    }

    auto fromBridge(const bridge::ViewCamera &camera) -> ViewCamera
    {
        return ViewCamera{ .eye = camera.eye,
            .yaw = camera.yaw_deg,
            .pitch = camera.pitch_deg,
            .fov = camera.fov_y_deg,
            .nearPlane = camera.near_plane,
            .farPlane = camera.far_plane };
    }

    auto fromBridge(const bridge::SavedView &view) -> SavedView
    {
        SavedView saved;
        saved.name = std::string(view.name);
        saved.camera = fromBridge(view.camera);
        if (view.has_sun) { saved.towardSun = view.toward_sun; }
        if (view.has_mode) { saved.mode = fromBridge(view.mode); }
        return saved;
    }

    auto utf8Bytes(const std::filesystem::path &text) -> std::vector<std::uint8_t>
    {
        const std::u8string utf8 = text.u8string();
        return { utf8.begin(), utf8.end() };
    }

    auto slice(const std::vector<std::uint8_t> &bytes) -> rust::Slice<const std::uint8_t>
    { return { bytes.data(), bytes.size() }; }

}// namespace

auto loadView(const std::filesystem::path &address) -> LoadedView
{
    const std::vector<std::uint8_t> bytes = utf8Bytes(address);
    const bridge::LoadedView loaded = bridge::load_view(slice(bytes));
    if (!loaded.problem.empty()) { return LoadedView{ .view = {}, .problem = std::string(loaded.problem) }; }
    return LoadedView{ .view = fromBridge(loaded.view), .problem = {} };
}

auto sceneName(const std::filesystem::path &modelFile) -> std::string
{ return std::string(bridge::scene_name(slice(utf8Bytes(modelFile)))); }

struct ViewBook::Impl
{ rust::Box<bridge::ViewBook> book; };

ViewBook::ViewBook() : ViewBook(std::filesystem::path{}) {}

ViewBook::ViewBook(const std::filesystem::path &folder)
  : impl(std::make_unique<Impl>(Impl{ .book = bridge::new_view_book(slice(utf8Bytes(folder))) }))
{}

ViewBook::ViewBook(ViewBook &&) noexcept = default;
ViewBook &ViewBook::operator=(ViewBook &&) noexcept = default;
ViewBook::~ViewBook() = default;

auto ViewBook::openScene(std::string_view name) -> std::string
{
    const std::vector<std::uint8_t> bytes(name.begin(), name.end());
    return std::string(impl->book->open_scene(slice(bytes)));
}

auto ViewBook::views() const -> std::vector<SavedView>
{
    std::vector<SavedView> saved;
    for (const bridge::SavedView &view : impl->book->saved_views()) { saved.push_back(fromBridge(view)); }
    return saved;
}

auto ViewBook::add(const ViewCamera &camera, const std::array<float, 3> &towardSun, ViewMode mode) -> std::string
{ return std::string(impl->book->add_view(toBridge(camera), towardSun, toBridge(mode))); }

auto ViewBook::remove(std::size_t row) -> std::string { return std::string(impl->book->remove_view(row)); }

void ViewBook::toggleFlight(const ViewCamera &camera) { impl->book->toggle_flight(toBridge(camera)); }

void ViewBook::endFlight() { impl->book->end_flight(); }

auto ViewBook::isFlying() const -> bool { return impl->book->is_flying(); }

auto ViewBook::fly(double seconds, const ViewCamera &camera) -> std::optional<ViewCamera>
{
    const bridge::FlightStep step = impl->book->fly(seconds, toBridge(camera));
    if (!step.moves) { return std::nullopt; }
    return fromBridge(step.camera);
}

}// namespace Kataglyphis
