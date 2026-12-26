// SavedViews.hpp: OxidANT's view book through the bridge, with each number and text where the C++ side expects it.

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include "ScopedTempDir.hpp"
#include "common/SavedViews.hpp"

import kataglyphis.vulkan.gui_scene_shared_vars;

namespace {

using Kataglyphis::loadView;
using Kataglyphis::SavedView;
using Kataglyphis::ViewBook;
using Kataglyphis::ViewCamera;
using Kataglyphis::ViewMode;
using Kataglyphis::TestSupport::ScopedTempDir;

// Every number its own, so two that change places show.
constexpr ViewCamera kGate{ .eye = { 1.5F, -2.0F, 30.0F },
    .yaw = -75.0F,
    .pitch = 12.0F,
    .fov = 33.0F,
    .nearPlane = 0.25F,
    .farPlane = 640.0F };
constexpr ViewCamera kTower{ .eye = { 9.0F, 20.0F, -4.0F },
    .yaw = 100.0F,
    .pitch = -40.0F,
    .fov = 70.0F,
    .nearPlane = 0.5F,
    .farPlane = 900.0F };
constexpr std::array<float, 3> kSun{ 0.25F, 1.0F, -0.5F };

std::filesystem::path at(const std::filesystem::path &file, const char *name)
{ return std::filesystem::path(file).concat(name); }

}// namespace

// The cases of the Rust app's own test, by the function it calls: both renderers look for a scene's views in one file.
TEST(SavedViewsUnit, ASceneHasTheNameThatTheRustAppGivesIt)
{
    using Kataglyphis::sceneName;
    EXPECT_EQ(sceneName("Models/Sponza/Sponza.gltf"), "Sponza/Sponza");
    EXPECT_EQ(sceneName("Models/plane.obj"), "Models/plane") << "directly in the library's folder";
    EXPECT_EQ(sceneName("Models/A/B/c.gltf"), "B/c") << "nested deeper";
    EXPECT_EQ(sceneName("/tmp/some folder/The Arena.v2.glb"), "some folder/The Arena.v2") << "outside the library";
    EXPECT_EQ(sceneName("C:\\scenes\\arena.obj"), "scenes/arena") << "with Windows' separators";
    EXPECT_EQ(sceneName(std::filesystem::path(u8"Models/B\u00E4ume/linde.gltf")), "B\xC3\xA4ume/linde") << "UTF-8";
    EXPECT_EQ(sceneName(""), "") << "no scene, no name";

    // A file's place does not matter, so what one renderer opens from its library the other may open by its path.
    const ScopedTempDir dir("scene-names");
    ViewBook listed(dir.path());
    EXPECT_EQ(listed.openScene(sceneName("Models/A/B/c.gltf")), "");
    EXPECT_EQ(listed.add(kGate, kSun, ViewMode::Forward), "");
    ViewBook opened(dir.path());
    EXPECT_EQ(opened.openScene(sceneName("/home/someone/Models/A/B/c.gltf")), "");
    EXPECT_EQ(opened.views(), listed.views());
    EXPECT_EQ(opened.views().size(), 1U);
}

TEST(SavedViewsUnit, AViewIsReadBackByItsAddressAndInTheNextRun)
{
    const ScopedTempDir dir("saved-views");
    ASSERT_FALSE(dir.path().empty());
    // No ASCII: a narrow name on Windows is in another code page than Rust's UTF-8.
    const std::filesystem::path folder = dir.path() / std::filesystem::path(u8"Ansichten \u00E4");
    ViewBook book(folder);
    EXPECT_EQ(book.openScene("Arena/The Arena.gltf"), "");
    EXPECT_TRUE(book.views().empty());
    EXPECT_FALSE(std::filesystem::exists(folder)) << "only a saved view makes the folder";
    EXPECT_EQ(book.add(kGate, kSun, ViewMode::RayTraced), "");
    EXPECT_EQ(book.add(kTower, kSun, ViewMode::Deferred), "");

    const std::filesystem::path file = folder / "arena-the-arena.json";
    const SavedView gate{ .name = "View", .camera = kGate, .towardSun = kSun, .mode = ViewMode::RayTraced };
    const SavedView tower{ .name = "View 2", .camera = kTower, .towardSun = kSun, .mode = ViewMode::Deferred };
    EXPECT_EQ(loadView(file).view, gate) << "without a name the file's first";
    EXPECT_EQ(loadView(at(file, "#View 2")).view, tower);

    ViewBook next(folder);
    EXPECT_EQ(next.openScene("Arena/The Arena.gltf"), "");
    EXPECT_EQ(next.views(), (std::vector<SavedView>{ gate, tower }));
    EXPECT_EQ(next.remove(0), "");
    EXPECT_EQ(next.remove(7), "") << "a row there is not";
    EXPECT_EQ(next.views(), (std::vector<SavedView>{ tower }));
    EXPECT_EQ(loadView(file).view, tower) << "the removed view is still in the file";
    EXPECT_EQ(next.openScene("another"), "");
    EXPECT_TRUE(next.views().empty());
}

// A hand-written file may name a camera alone; the sun and the mode then stay the editor's.
TEST(SavedViewsUnit, AViewWithoutASunOrAModeNamesNeither)
{
    const ScopedTempDir dir("view-without-sun");
    const std::filesystem::path file = dir.path() / "plain.json";
    std::ofstream(file) << R"({ "version": 1, "scene": "plain", "views": [ { "name": "a", "camera": {
        "eye": [1, 2, 3], "yaw_deg": 4, "pitch_deg": 5, "fov_y_deg": 6, "near": 7, "far": 8 } } ] })";
    const Kataglyphis::LoadedView loaded = loadView(file);
    ASSERT_TRUE(loaded.view.has_value()) << loaded.problem;
    EXPECT_EQ(loaded.view->camera,
      (ViewCamera{
        .eye = { 1.0F, 2.0F, 3.0F }, .yaw = 4.0F, .pitch = 5.0F, .fov = 6.0F, .nearPlane = 7.0F, .farPlane = 8.0F }));
    EXPECT_FALSE(loaded.view->towardSun.has_value());
    EXPECT_FALSE(loaded.view->mode.has_value());
}

TEST(SavedViewsUnit, WhatFailsSaysWhyAndLeavesTheFileAlone)
{
    const ScopedTempDir dir("unread-views");
    const std::filesystem::path file = dir.path() / "arena.json";
    const Kataglyphis::LoadedView missing = loadView(file);
    EXPECT_FALSE(missing.view.has_value());
    EXPECT_NE(missing.problem.find("arena.json"), std::string::npos) << missing.problem;

    std::ofstream(file) << "{}";
    ViewBook book(dir.path());
    EXPECT_NE(book.openScene("arena").find("arena.json"), std::string::npos);
    EXPECT_NE(book.add(kGate, kSun, ViewMode::Forward), "") << "someone's file was written over";
    EXPECT_EQ(book.views().size(), 1U) << "the view lasts for the run all the same";
    std::string text;
    std::getline(std::ifstream(file), text);
    EXPECT_EQ(text, "{}");
}

// The renderer's own bounds of a view's lens are the file's: one step past either is no view.
TEST(SavedViewsUnit, TheLensBoundsAreTheViewFiles)
{
    const ScopedTempDir dir("view-lens");
    const auto saves = [&dir](float fov) {
        ViewBook book(dir.path());
        EXPECT_EQ(book.openScene("lens " + std::to_string(fov)), "");
        ViewCamera camera = kGate;
        camera.fov = fov;
        return book.add(camera, kSun, ViewMode::Forward).empty();
    };
    EXPECT_TRUE(saves(kMinViewFov));
    EXPECT_TRUE(saves(kMaxViewFov));
    EXPECT_FALSE(saves(kMinViewFov - 0.5F));
    EXPECT_FALSE(saves(kMaxViewFov + 0.5F));
    EXPECT_LT(kMinViewFov, kMinCameraFov);
    EXPECT_GT(kMaxViewFov, kMaxCameraFov);
}

TEST(SavedViewsUnit, AFlightGoesFromTheFirstViewToTheLastAndEndsThereOrWhereTheCameraIsMoved)
{
    ViewBook book;
    EXPECT_EQ(book.add(kGate, kSun, ViewMode::Forward), "");
    book.toggleFlight(kTower);
    EXPECT_FALSE(book.isFlying()) << "one view leads nowhere";
    EXPECT_EQ(book.add(kTower, kSun, ViewMode::Forward), "");
    EXPECT_EQ(book.fly(0.0, kTower), std::nullopt) << "nobody asked for a flight";

    book.toggleFlight(kTower);
    ASSERT_TRUE(book.isFlying());
    const auto near_view = [](const ViewCamera &camera, const ViewCamera &view) {
        for (std::size_t axis = 0; axis < 3; ++axis) { EXPECT_NEAR(camera.eye[axis], view.eye[axis], 1e-3F); }
        EXPECT_NEAR(camera.yaw, view.yaw, 1e-2F);
        EXPECT_NEAR(camera.pitch, view.pitch, 1e-2F);
        EXPECT_NEAR(camera.fov, view.fov, 1e-2F);
        EXPECT_NEAR(camera.nearPlane, view.nearPlane, 1e-3F);
        EXPECT_NEAR(camera.farPlane, view.farPlane, 0.5F);
    };
    // The clock starts at the first frame, whatever the app's shows.
    const std::optional<ViewCamera> first = book.fly(100.0, kTower);
    ASSERT_TRUE(first.has_value());
    near_view(*first, kGate);
    const std::optional<ViewCamera> middle = book.fly(101.5, *first);
    ASSERT_TRUE(middle.has_value());
    EXPECT_GT(middle->eye[1], kGate.eye[1] + 1.0F);
    EXPECT_LT(middle->eye[1], kTower.eye[1] - 1.0F);
    const std::optional<ViewCamera> last = book.fly(200.0, *middle);
    ASSERT_TRUE(last.has_value());
    near_view(*last, kTower);
    EXPECT_FALSE(book.isFlying());

    book.toggleFlight(*last);
    const std::optional<ViewCamera> again = book.fly(300.0, *last);
    ASSERT_TRUE(again.has_value());
    ViewCamera moved = *again;
    moved.yaw += 1.0F;
    EXPECT_EQ(book.fly(300.5, moved), std::nullopt) << "the flight took the camera back from its user";
    EXPECT_FALSE(book.isFlying());

    book.toggleFlight(moved);
    book.endFlight();
    EXPECT_FALSE(book.isFlying());
}
