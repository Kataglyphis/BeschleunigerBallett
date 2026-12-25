// The key table: every control bound once, its keys reach ImGui as named, and the CONTROLS list draws its rows.

#include <gtest/gtest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <cstddef>
#include <sstream>
#include <string>
#include <vector>

import kataglyphis.shared.frontend.common_gui_panels;
import kataglyphis.shared.frontend.key_bindings;

namespace {

using Kataglyphis::Frontend::BoundInput;
using Kataglyphis::Frontend::Control;
using Kataglyphis::Frontend::InputKind;
using Kataglyphis::Frontend::KeyBinding;
using Kataglyphis::Frontend::kKeyBindings;

// "W A S D" and "Move forward, back and sideways" for the first row.
std::vector<std::string> table_cells()
{
    std::vector<std::string> cells;
    for (const KeyBinding &binding : kKeyBindings) {
        std::string keys;
        for (const BoundInput &input : binding.inputs) {
            if (input.label == nullptr) { continue; }
            keys += (keys.empty() ? "" : " ") + std::string(input.label);
        }
        cells.push_back(keys);
        cells.emplace_back(binding.action);
    }
    return cells;
}

// What the CONTROLS list draws, from ImGui's text log: each table cell opens with a '|', and words keep one space.
std::vector<std::string> drawn_cells()
{
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(640.0F, 480.0F);
    // Lets a frame run without a renderer backend uploading the font atlas.
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    std::string log;
    // A window's first frame only measures, so the second one draws and logs.
    for (int frame = 0; frame < 2; ++frame) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize(ImVec2(600.0F, 440.0F));
        ImGui::Begin("controls");
        if (frame == 1) { ImGui::LogToBuffer(); }
        Kataglyphis::Frontend::renderCommonKeyBindings();
        if (frame == 1) {
            log = ctx->LogBuffer.c_str();
            ImGui::LogFinish();
        }
        ImGui::End();
        ImGui::Render();
    }
    ImGui::DestroyContext(ctx);
    ImGui::SetCurrentContext(previous);

    std::vector<std::string> cells;
    std::istringstream pieces(log);
    std::string piece;
    while (std::getline(pieces, piece, '|')) {
        std::istringstream words(piece);
        std::string word;
        std::string cell;
        while (words >> word) { cell += (cell.empty() ? "" : " ") + word; }
        if (!cell.empty()) { cells.push_back(cell); }
    }
    return cells;
}

}// namespace

TEST(KeyBindingsUnit, EveryControlHasExactlyOneInput)
{
    std::array<int, Kataglyphis::Frontend::kControlCount> bound{};
    for (const KeyBinding &binding : kKeyBindings) {
        for (const BoundInput &input : binding.inputs) {
            if (input.label != nullptr && input.kind != InputKind::Modifier) {
                ++bound.at(static_cast<std::size_t>(input.control));
            }
        }
    }
    for (std::size_t control = 0; control < bound.size(); ++control) {
        EXPECT_EQ(bound.at(control), 1) << "control " << control;
    }
    // Only the wheel has no GLFW code, and a key's code is no button's.
    for (const KeyBinding &binding : kKeyBindings) {
        for (const BoundInput &input : binding.inputs) {
            if (input.label == nullptr) { continue; }
            EXPECT_EQ(input.code < 0, input.kind == InputKind::Wheel) << input.label;
        }
    }
    EXPECT_EQ(Kataglyphis::Frontend::glfwKeyOf(Control::Look), -1) << "a button is no key";
    EXPECT_EQ(Kataglyphis::Frontend::glfwButtonOf(Control::Quit), -1) << "a key is no button";
}

// The editor reads the function keys, ESC and the look's button through ImGui, which must report what the table binds.
TEST(KeyBindingsUnit, TheEditorsKeysAndButtonsReachImGuiAsBound)
{
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);
    for (const Control control : { Control::ToggleEditor, Control::ReloadShaders, Control::Screenshot }) {
        const ImGuiKey key = Kataglyphis::Frontend::imguiKeyOf(control);
        ASSERT_NE(key, ImGuiKey_None) << Kataglyphis::Frontend::inputOf(control).label;
        EXPECT_STREQ(ImGui::GetKeyName(key), Kataglyphis::Frontend::inputOf(control).label);
    }
    EXPECT_EQ(Kataglyphis::Frontend::imguiKeyOf(Control::Quit), ImGuiKey_Escape);
    EXPECT_EQ(Kataglyphis::Frontend::imguiKeyOf(Control::Undo), ImGuiKey_Z) << "Ctrl Z";
    EXPECT_EQ(Kataglyphis::Frontend::imguiKeyOf(Control::Redo), ImGuiKey_Y) << "Ctrl Y";
    EXPECT_TRUE(Kataglyphis::Frontend::needsCtrl(Control::Undo) && Kataglyphis::Frontend::needsCtrl(Control::Redo));
    EXPECT_FALSE(Kataglyphis::Frontend::needsCtrl(Control::MoveForward));
    EXPECT_EQ(Kataglyphis::Frontend::imguiKeyOf(Control::MoveForward), ImGuiKey_None)
      << "W is the camera's, not ImGui's";
    // ImGui's GLFW backend passes a button's GLFW index through.
    EXPECT_EQ(Kataglyphis::Frontend::imguiButtonOf(Control::Look), ImGuiMouseButton_Right) << "Right mouse";
    EXPECT_EQ(Kataglyphis::Frontend::imguiButtonOf(Control::Orbit), ImGuiMouseButton_Left) << "Left drag";
    EXPECT_EQ(Kataglyphis::Frontend::imguiButtonOf(Control::Zoom), -1) << "the wheel is no button";
    ImGui::DestroyContext(ctx);
    ImGui::SetCurrentContext(previous);
}

TEST(KeyBindingsUnit, TheControlsListDrawsExactlyTheTablesRows)
{
    const std::vector<std::string> drawn = drawn_cells();
    const std::vector<std::string> table = table_cells();
    ASSERT_GE(table.size(), 24U) << "the table lost rows";
    EXPECT_EQ(drawn, table);
}
