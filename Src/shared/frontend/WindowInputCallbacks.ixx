module;

#include <GLFW/glfw3.h>
#include <imgui.h>

#include <cmath>

#include "WindowInputState.hpp"

export module kataglyphis.shared.frontend.window_input_callbacks;

import kataglyphis.shared.frontend.key_bindings;

export namespace Kataglyphis::Frontend {

using Kataglyphis::Frontend::window_key_count;

inline void reset_window_keys(bool *keys)
{
    for (std::size_t index = 0; index < window_key_count; ++index) { keys[index] = false; }
}

inline void handle_focus_lost(bool *keys, bool &mouse_first_moved, bool &look_mode_active)
{
    reset_window_keys(keys);
    mouse_first_moved = true;
    look_mode_active = false;
}

// A release outside the window never arrives, so a drag ends with the focus, as Rust's controller forgets its pointers.
inline void handle_orbit_focus_lost(OrbitDragState &drag) { drag.active = false; }

// Producers (handle_mouse_callback) accumulate into axis_change so several
// cursor events landing in one frame - a 1000 Hz mouse at 60 FPS delivers
// ~16 - are not lost; the frame loop consumes exactly once per frame via
// this function, which reads the total and resets it for the next frame.
inline float consume_axis_delta(float &axis_change)
{
    float const delta = axis_change;
    axis_change = 0.0F;
    return delta;
}

inline bool imgui_wants_keyboard_capture()
{ return ImGui::GetCurrentContext() != nullptr && ImGui::GetIO().WantCaptureKeyboard; }

// A focused panel or an open popup keeps Esc, so the first press leaves it and only the next one quits.
inline bool imgui_holds_escape()
{
    return ImGui::GetCurrentContext() != nullptr
           && (ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow) || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup));
}

inline void handle_key_callback(GLFWwindow *window, bool *keys, int key, int action)
{
    bool const captured = imgui_wants_keyboard_capture();

    // RELEASE must always fall through, even while ImGui holds capture -
    // otherwise a key held when a widget grabs focus is never released and
    // the camera keeps moving forever.
    if (action == GLFW_RELEASE) {
        if (key >= 0 && static_cast<std::size_t>(key) < window_key_count) { keys[key] = false; }
        return;
    }

    if (captured) { return; }

    if (key == glfwKeyOf(Control::Quit) && action == GLFW_PRESS && !imgui_holds_escape()) {
        glfwSetWindowShouldClose(window, GLFW_TRUE);
    }

    if (key >= 0 && static_cast<std::size_t>(key) < window_key_count) {
        if (action == GLFW_PRESS) { keys[key] = true; }
    }
}

inline void handle_mouse_callback(GLFWwindow *window,
  float &last_x,
  float &last_y,
  float &x_change,
  float &y_change,
  bool &mouse_first_moved,
  bool look_mode_active,
  double x_pos,
  double y_pos)
{
    (void)window;
    if (ImGui::GetCurrentContext() != nullptr && ImGui::GetIO().WantCaptureMouse) {
        // Keep tracking the raw cursor position while ImGui holds capture,
        // even though no delta is emitted - otherwise last_x/last_y go stale
        // at the pre-panel position and the first event after capture ends
        // differences against it, snapping the camera by the distance
        // crossed while hovering the panel.
        last_x = static_cast<float>(x_pos);
        last_y = static_cast<float>(y_pos);
        return;
    }

    if (!look_mode_active) {
        // The cursor-pos callback is installed unconditionally (ImGui backend
        // requirement), so events keep arriving outside look mode too. Track
        // position without emitting a delta, for the same reason as the
        // ImGui-capture branch above: otherwise the first event after look
        // mode resumes differences against a stale position and snaps.
        last_x = static_cast<float>(x_pos);
        last_y = static_cast<float>(y_pos);
        return;
    }

    // Re-seeding first, then accumulating below, makes the "first event after
    // (re)capture produces no delta" property hold by construction: the diff
    // against the just-seeded last position is exactly zero, so it adds
    // nothing to whatever x_change/y_change already hold.
    if (mouse_first_moved) {
        last_x = static_cast<float>(x_pos);
        last_y = static_cast<float>(y_pos);
        mouse_first_moved = false;
    }

    x_change += static_cast<float>(x_pos) - last_x;
    y_change += last_y - static_cast<float>(y_pos);

    last_x = static_cast<float>(x_pos);
    last_y = static_cast<float>(y_pos);
}

inline bool imgui_wants_mouse_capture()
{ return ImGui::GetCurrentContext() != nullptr && ImGui::GetIO().WantCaptureMouse; }

inline int cursor_input_mode_for(bool look_mode_active)
{ return look_mode_active ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL; }

inline bool should_capture_cursor(int button, int action)
{ return (action == GLFW_PRESS) && (button == glfwButtonOf(Control::Look)); }

// Start and stop cannot share one predicate: "not a right-press" also
// matches unrelated buttons (left click, middle click, ...), so treating
// its negation as "release look mode" ends look mode on input that never
// started it.
inline bool should_release_cursor(int button, int action)
{ return (action == GLFW_RELEASE) && (button == glfwButtonOf(Control::Look)); }

inline void handle_mouse_button_callback(GLFWwindow *window,
  bool &mouse_first_moved,
  bool &look_mode_active,
  int button,
  int action)
{
    (void)window;
    if (should_capture_cursor(button, action)) {
        if (imgui_wants_mouse_capture()) { return; }
        // Entering look mode must always re-seed, not just leaving it -
        // otherwise the first drag of every run snaps the camera by the
        // cursor's absolute screen position.
        mouse_first_moved = true;
        look_mode_active = true;
    } else if (should_release_cursor(button, action)) {
        // A release must always end look mode, even while ImGui holds
        // capture - otherwise releasing the mouse over a panel keeps
        // steering the camera forever.
        mouse_first_moved = true;
        look_mode_active = false;
    }
}

// A press over a panel is ImGui's; a release always ends the drag, as a look's does, wherever the cursor is.
inline void handle_orbit_button(OrbitDragState &drag, int button, int action, bool imgui_captured)
{
    if (button != glfwButtonOf(Control::Orbit)) { return; }
    if (action == GLFW_PRESS && !imgui_captured) {
        drag.active = true;
        drag.seeded = false;
    } else if (action == GLFW_RELEASE) {
        drag.active = false;
    }
}

// The press decided whose drag it is: ImGui keeps no capture of a drag that began over the scene.
inline void handle_orbit_motion(OrbitDragState &drag, double x_pos, double y_pos)
{
    if (!drag.active) { return; }
    const auto x = static_cast<float>(x_pos);
    const auto y = static_cast<float>(y_pos);
    if (drag.seeded) {
        drag.x_change += x - drag.last_x;
        drag.y_change += y - drag.last_y;
    }
    drag.last_x = x;
    drag.last_y = y;
    drag.seeded = true;
}

// GLFW reports a mouse wheel in notches, positive away from the user, which zooms in as Rust's LineDelta does.
inline void handle_scroll(float &scroll_change, double y_offset, bool imgui_captured)
{
    static_assert(inputOf(Control::Zoom).kind == InputKind::Wheel, "the table binds the zoom to the wheel");
    if (!imgui_captured && std::isfinite(y_offset)) { scroll_change += static_cast<float>(y_offset); }
}

/// Cursor units per logical point: Win32 and X11 report pixels, Cocoa and Wayland logical units already.
inline float cursor_units_per_point(int platform, float content_scale)
{
    const bool pixel_sized = platform == GLFW_PLATFORM_WIN32 || platform == GLFW_PLATFORM_X11;
    return (pixel_sized && std::isfinite(content_scale) && content_scale > 0.0F) ? content_scale : 1.0F;
}

}// namespace Kataglyphis::Frontend
