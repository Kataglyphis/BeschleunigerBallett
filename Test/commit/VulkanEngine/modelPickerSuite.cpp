// OxidANT finds what a click meets and holds the handles; its own tests hold both. Here: what crosses the bridge.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <utility>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>

#include "RepoFiles.hpp"
#include "gui/SceneTools.hpp"
#include "scene/ModelPicker.hpp"

import kataglyphis.vulkan.gltf_loader;

using Kataglyphis::PickedMesh;
using Kataglyphis::PickedPart;
using Kataglyphis::PickRay;
using Kataglyphis::TestSupport::oxidantGltfFixture;

TEST(ModelPickerUnit, ARayFromAbovePicksThePartWhereTheModelStands)
{
    Kataglyphis::GltfLoader loader;
    EXPECT_EQ(loader.getPicker(), nullptr) << "nothing parsed yet";
    ASSERT_TRUE(loader.parseCpu(oxidantGltfFixture("cube_on_plane.gltf"))) << loader.getParseError();
    ASSERT_NE(loader.getPicker(), nullptr);
    const Kataglyphis::ModelPicker &picker = *loader.getPicker();

    const glm::vec3 offset(3.0F, -2.0F, 7.0F);
    const glm::mat4 root = glm::translate(glm::mat4(1.0F), offset);
    const PickRay down{ .origin = offset + glm::vec3(0.0F, 50.0F, 0.0F), .toward = { 0.0F, -1.0F, 0.0F } };
    const std::optional<PickedMesh> picked = picker.pick(down, root, nullptr);
    ASSERT_TRUE(picked.has_value());
    EXPECT_FALSE(picker.pick(PickRay{ .origin = down.origin, .toward = -down.toward }, root, nullptr).has_value());

    const std::optional<PickedPart> there = picker.locate(*picked, root, nullptr);
    const std::optional<PickedPart> home = picker.locate(*picked, glm::mat4(1.0F), nullptr);
    ASSERT_TRUE(there.has_value() && home.has_value());
    for (std::size_t i = 0; i < there->corners.size(); ++i) {
        const auto axis = static_cast<glm::length_t>(i % 3);
        EXPECT_NEAR(there->corners.at(i), home->corners.at(i) + offset[axis], 1e-4F) << i;
        // The handles sit in the box's middle, in the model's own space.
        const float middle = 0.5F * (home->corners.at(i % 3) + home->corners.at(21 + i % 3));
        EXPECT_NEAR(there->pivot.at(i % 3), middle, 1e-4F) << i;
    }
    EXPECT_FALSE(picker.locate(PickedMesh{ .part = 999 }, root, nullptr).has_value());
}

// The program parses on a worker and uploads from another loader, so a click finds only what the hand-over brings.
TEST(ModelPickerUnit, AParseHandsItsPickerOverAndForgetsIt)
{
    Kataglyphis::GltfLoader worker;
    ASSERT_TRUE(worker.parseCpu(oxidantGltfFixture("cube_on_plane.gltf"))) << worker.getParseError();
    const Kataglyphis::ModelPicker *const parsed = worker.getPicker().get();
    ASSERT_NE(parsed, nullptr);

    Kataglyphis::GltfLoader uploader;
    uploader.adoptParsed(std::move(worker));
    EXPECT_EQ(uploader.getPicker().get(), parsed);
    EXPECT_EQ(worker.getPicker(), nullptr) << "the worker still holds the picker it gave away";

    EXPECT_FALSE(uploader.parseCpu("missing.gltf"));
    EXPECT_EQ(uploader.getPicker(), nullptr) << "a failed parse left the last file's picker";
}

// Without a renderer: the frames only read input and fill the background draw list.
TEST(SceneToolsUnit, AClickAsksForAPickAndAHandleMovesTheModel)
{
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *context = ImGui::CreateContext();
    // CreateContext keeps a context that is already current, such as a GUI's.
    ImGui::SetCurrentContext(context);
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(800.0F, 600.0F);
    // Lets a frame run without a renderer backend uploading the font atlas.
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

    Kataglyphis::Frontend::SceneTools tools;
    const Kataglyphis::Frontend::ToolCamera camera{
        .position = { 0.0F, 0.0F, 10.0F }, .direction = { 0.0F, 0.0F, -1.0F }, .fovDegrees = 45.0F
    };
    PickedPart cube{ .part = 1 };
    for (std::size_t i = 0; i < cube.corners.size(); ++i) {
        cube.corners.at(i) = ((i / 3) >> (i % 3) & 1U) != 0 ? 0.5F : -0.5F;
    }
    std::array<float, 3> position{};
    std::array<float, 3> rotation{};
    int lines = 0;
    const auto frame = [&](const std::optional<PickedPart> &picked) {
        ImGui::NewFrame();
        const int before = ImGui::GetBackgroundDrawList()->VtxBuffer.Size;
        const Kataglyphis::Frontend::ToolRequest request = tools.frame(
          ImVec2(0.0F, 0.0F), ImVec2(800.0F, 600.0F), 1.0F, camera, picked, { position.data(), rotation.data() });
        lines = ImGui::GetBackgroundDrawList()->VtxBuffer.Size - before;
        ImGui::EndFrame();
        return request;
    };
    const auto at = [&](float x, float y) { io.AddMousePosEvent(x, y); };
    const auto button = [&](bool down) { io.AddMouseButtonEvent(ImGuiMouseButton_Left, down); };

    at(400.0F, 300.0F);
    frame(std::nullopt);
    button(true);
    EXPECT_FALSE(frame(std::nullopt).pick.has_value()) << "not before the button is up";
    button(false);
    const std::optional<PickRay> ray = frame(std::nullopt).pick;
    ASSERT_TRUE(ray.has_value());
    EXPECT_NEAR(glm::distance(glm::normalize(ray->toward), camera.direction), 0.0F, 1e-5F);
    EXPECT_EQ(lines, 0) << "nothing is picked, so nothing is drawn";

    button(true);
    frame(std::nullopt);
    at(460.0F, 300.0F);
    frame(std::nullopt);
    button(false);
    EXPECT_FALSE(frame(std::nullopt).pick.has_value()) << "a drag is the camera's";

    // The y arrow runs up from the middle.
    at(400.0F, 240.0F);
    EXPECT_FALSE(frame(cube).holdsPointer);
    EXPECT_GT(lines, 0) << "the handles";
    // The renderer's outline marks the part, so no line runs to the corner of its box.
    const float corner = 0.5F * 300.0F / (9.5F * std::tan(glm::radians(22.5F)));
    EXPECT_TRUE(std::ranges::none_of(ImGui::GetBackgroundDrawList()->VtxBuffer,
      [&](const ImDrawVert &vertex) {
          return std::hypot(vertex.pos.x - (400.0F + corner), vertex.pos.y - (300.0F - corner)) < 3.0F;
      }))
      << "the tools still draw the box";
    button(true);
    EXPECT_TRUE(frame(cube).holdsPointer);
    at(400.0F, 200.0F);
    EXPECT_TRUE(frame(cube).moved);
    EXPECT_GT(position[1], 0.1F);
    EXPECT_NEAR(position[0], 0.0F, 1e-4F);
    tools.letGo();
    EXPECT_FALSE(frame(cube).holdsPointer);
    button(false);
    frame(cube);

    ImGui::DestroyContext(context);
    ImGui::SetCurrentContext(previous);
}
