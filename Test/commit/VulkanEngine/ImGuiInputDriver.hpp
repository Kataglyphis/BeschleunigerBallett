#pragma once

#ifndef GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_NONE
#endif
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Kataglyphis::TestSupport {

/// Sends input through the window's own GLFW callbacks, one press or release per frame; the display's events stay out.
class ImGuiInputDriver
{
  public:
    /// `layOutOneFrame` builds the interface and draws nothing: a search runs on it, or on whole frames without it.
    ImGuiInputDriver(GLFWwindow *window,
      std::function<void()> renderOneFrame,
      std::function<void()> layOutOneFrame = {})
      : window_(window), renderOneFrame_(std::move(renderOneFrame)), layOutOneFrame_(std::move(layOutOneFrame))
    {
        // Another test's window on the same display would take the pointer away between a hover and its press.
        cursorEnter_ = glfwSetCursorEnterCallback(window_, nullptr);
        cursorPos_ = glfwSetCursorPosCallback(window_, nullptr);
        mouseButton_ = glfwSetMouseButtonCallback(window_, nullptr);
        key_ = glfwSetKeyCallback(window_, nullptr);
        character_ = glfwSetCharCallback(window_, nullptr);
        scroll_ = glfwSetScrollCallback(window_, nullptr);
        drop_ = glfwSetDropCallback(window_, nullptr);
        focus_ = glfwSetWindowFocusCallback(window_, nullptr);
        // A pointer outside the window makes ImGui's backend poll the OS cursor, which would undo every move here.
        if (cursorEnter_ != nullptr) { cursorEnter_(window_, GLFW_TRUE); }
    }
    ImGuiInputDriver(const ImGuiInputDriver &) = delete;
    ImGuiInputDriver &operator=(const ImGuiInputDriver &) = delete;
    ~ImGuiInputDriver()
    {
        glfwSetCursorEnterCallback(window_, cursorEnter_);
        glfwSetCursorPosCallback(window_, cursorPos_);
        glfwSetMouseButtonCallback(window_, mouseButton_);
        glfwSetKeyCallback(window_, key_);
        glfwSetCharCallback(window_, character_);
        glfwSetScrollCallback(window_, scroll_);
        glfwSetDropCallback(window_, drop_);
        glfwSetWindowFocusCallback(window_, focus_);
    }

    /// False if the window installed no input callbacks, so nothing sent here could reach ImGui.
    [[nodiscard]] bool wired() const
    {
        return cursorEnter_ != nullptr && cursorPos_ != nullptr && mouseButton_ != nullptr && key_ != nullptr
               && scroll_ != nullptr && drop_ != nullptr;
    }

    /// Its frames come from `renderOneFrame` from here on; a second driver would find the callbacks gone.
    void drawWith(std::function<void()> renderOneFrame, std::function<void()> layOutOneFrame = {})
    {
        renderOneFrame_ = std::move(renderOneFrame);
        layOutOneFrame_ = std::move(layOutOneFrame);
    }

    void frames(int count)
    {
        for (int frame = 0; frame < count; ++frame) { renderOneFrame_(); }
    }

    /// `count` frames for ImGui's hit test, which needs no picture; a software GPU takes 0.2 s and more to draw one.
    void layOut(int count)
    {
        const std::function<void()> &lay_out = layOutOneFrame_ ? layOutOneFrame_ : renderOneFrame_;
        for (int frame = 0; frame < count; ++frame) { lay_out(); }
    }

    void moveTo(ImVec2 point)
    {
        cursorPos_(window_, static_cast<double>(point.x), static_cast<double>(point.y));
        frames(1);
    }

    // The hover frame first: a row that allows overlap only takes a press it was hovered for the frame before.
    void click(ImVec2 point)
    {
        moveTo(point);
        button(GLFW_PRESS);
        button(GLFW_RELEASE);
    }

    void doubleClick(ImVec2 point)
    {
        moveTo(point);
        for (int press = 0; press < 2; ++press) {
            button(GLFW_PRESS);
            button(GLFW_RELEASE);
        }
    }

    /// A left drag from `from` to `to` in `steps` moves of a frame each, then the release.
    void drag(ImVec2 from, ImVec2 to, int steps)
    {
        moveTo(from);
        button(GLFW_PRESS);
        for (int step = 1; step <= steps; ++step) {
            const float t = static_cast<float>(step) / static_cast<float>(steps);
            moveTo(ImVec2(from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t));
        }
        button(GLFW_RELEASE);
    }

    /// Holds `glfwButton` down over `point`, from the frame after the hover until release().
    void press(ImVec2 point, int glfwButton)
    {
        moveTo(point);
        button(GLFW_PRESS, glfwButton);
    }

    void release(int glfwButton) { button(GLFW_RELEASE, glfwButton); }

    /// The wheel over `point`, `notches` toward the bottom when negative, as GLFW reports a mouse wheel.
    void wheel(ImVec2 point, double notches)
    {
        moveTo(point);
        scroll_(window_, 0.0, notches);
        frames(1);
    }

    void pressKey(int glfwKey)
    {
        sendKey(glfwKey, GLFW_PRESS);
        sendKey(glfwKey, GLFW_RELEASE);
    }

    /// Files dropped on the window at once, as UTF-8 paths, then one frame.
    void drop(std::span<const char *const> paths)
    {
        std::vector<const char *> list(paths.begin(), paths.end());
        drop_(window_, static_cast<int>(list.size()), list.data());
        frames(1);
    }

    /// The first point on `from`..`to`, `step` px apart, where ImGui's hit test reports `id` hovered.
    std::optional<ImVec2> pointAt(ImGuiID id, ImVec2 from, ImVec2 to, float step)
    {
        const float length = std::hypot(to.x - from.x, to.y - from.y);
        const int samples = 1 + static_cast<int>(length / step);
        for (int sample = 0; sample <= samples; ++sample) {
            const float t = (samples > 0) ? static_cast<float>(sample) / static_cast<float>(samples) : 0.0F;
            const ImVec2 point(from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t);
            cursorPos_(window_, static_cast<double>(point.x), static_cast<double>(point.y));
            layOut(1);
            if (ImGui::GetCurrentContext()->HoveredId == id) { return point; }
        }
        return std::nullopt;
    }

    /// pointAt down `area` at `x`; half a frame height apart, no row can fall between two points.
    std::optional<ImVec2> pointAtOnVertical(ImGuiID id, const ImRect &area, float x)
    {
        return pointAt(id,
          ImVec2(x, area.Min.y + 1.0F),
          ImVec2(x, area.Max.y - 1.0F),
          std::max(1.0F, ImGui::GetFrameHeight() * 0.5F));
    }

  private:
    void button(int action, int glfwButton = GLFW_MOUSE_BUTTON_LEFT)
    {
        mouseButton_(window_, glfwButton, action, 0);
        frames(1);
    }

    void sendKey(int glfwKey, int action)
    {
        key_(window_, glfwKey, glfwGetKeyScancode(glfwKey), action, 0);
        frames(1);
    }

    GLFWwindow *window_;
    std::function<void()> renderOneFrame_;
    std::function<void()> layOutOneFrame_;
    GLFWcursorenterfun cursorEnter_ = nullptr;
    GLFWcursorposfun cursorPos_ = nullptr;
    GLFWmousebuttonfun mouseButton_ = nullptr;
    GLFWkeyfun key_ = nullptr;
    GLFWcharfun character_ = nullptr;
    GLFWscrollfun scroll_ = nullptr;
    GLFWdropfun drop_ = nullptr;
    GLFWwindowfocusfun focus_ = nullptr;
};

/// The child `childStrId` of `parentName` drawn last frame; a tab's child exists per tab, only the shown one active.
inline ImGuiWindow *activeChildWindow(const char *parentName, const char *childStrId)
{
    ImGuiWindow *parent = ImGui::FindWindowByName(parentName);
    if (parent == nullptr) { return nullptr; }
    // BeginChild names a child "<parent>/<str_id>_<id>".
    const std::string prefix = std::string(parent->Name) + "/" + childStrId + "_";
    for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
        if (window->Active && window->ParentWindow == parent && std::string_view(window->Name).starts_with(prefix)) {
            return window;
        }
    }
    return nullptr;
}

}// namespace Kataglyphis::TestSupport
