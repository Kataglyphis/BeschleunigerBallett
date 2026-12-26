module;

#include <glm/geometric.hpp>
#include <glm/glm.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>

export module kataglyphis.shared.frontend.camera_controller;

import kataglyphis.shared.frontend.key_bindings;

export namespace Kataglyphis::Frontend {

struct CameraControllerState
{
    glm::vec3 &position;
    glm::vec3 &front;
    glm::vec3 const &world_up;
    glm::vec3 &right;
    glm::vec3 &up;
    float &yaw;
    float &pitch;
    float movement_speed;
    float turn_speed;
};

inline void update_camera_vectors(CameraControllerState state)
{
    state.front.x = std::cos(glm::radians(state.pitch)) * std::cos(glm::radians(state.yaw));
    state.front.y = std::sin(glm::radians(state.pitch));
    state.front.z = std::cos(glm::radians(state.pitch)) * std::sin(glm::radians(state.yaw));
    state.front = glm::normalize(state.front);

    state.right = glm::normalize(glm::cross(state.front, state.world_up));
    state.up = glm::normalize(glm::cross(state.right, state.front));
}

// Degrees per second of keyboard-driven yaw. Deliberately not `turn_speed`
// (degrees per pixel of mouse travel - a different unit) and not
// `movement_speed` (world units per second of translation).
inline constexpr float kKeyboardTurnDegreesPerSecond = 90.0F;

// A control without a key reads -1, which no key array reaches.
inline bool is_held(Control control, std::span<const bool> keys)
{
    const int key = glfwKeyOf(control);
    return key >= 0 && static_cast<std::size_t>(key) < keys.size() && keys[static_cast<std::size_t>(key)];
}

// Any key that flies or turns the camera, even two that cancel out.
inline bool is_fly_key_held(std::span<const bool> keys)
{
    constexpr std::array kFlyControls = { Control::MoveForward,
        Control::MoveBack,
        Control::MoveLeft,
        Control::MoveRight,
        Control::TurnLeft,
        Control::TurnRight };
    return std::ranges::any_of(kFlyControls, [keys](Control control) { return is_held(control, keys); });
}

inline void apply_keyboard_input(CameraControllerState state, std::span<const bool> keys, float delta_time)
{
    float const velocity = state.movement_speed * delta_time;
    float const turn = kKeyboardTurnDegreesPerSecond * delta_time;

    if (is_held(Control::MoveForward, keys)) { state.position += state.front * velocity; }
    if (is_held(Control::MoveRight, keys)) { state.position += state.right * velocity; }
    if (is_held(Control::MoveLeft, keys)) { state.position += -state.right * velocity; }
    if (is_held(Control::MoveBack, keys)) { state.position += -state.front * velocity; }
    if (is_held(Control::TurnLeft, keys)) { state.yaw += -turn; }
    if (is_held(Control::TurnRight, keys)) { state.yaw += turn; }

    update_camera_vectors(state);
}

// Rust's OrbitController and fly camera clamp the pitch alike, which keeps the view off the poles.
inline constexpr float kPitchLimitDegrees = 89.0F;

inline void apply_mouse_input(CameraControllerState state, float x_change, float y_change)
{
    x_change *= state.turn_speed;
    y_change *= state.turn_speed;

    state.yaw += x_change;
    state.pitch += y_change;// Y-axis aligned for look behavior

    state.pitch = std::clamp(state.pitch, -kPitchLimitDegrees, kPitchLimitDegrees);

    update_camera_vectors(state);
}

/// Rust's orbit drag: `dx_points` right and `dy_points` down turn the eye about the target `radius` ahead of it.
inline void
  apply_orbit_drag(CameraControllerState state, float radius, float dx_points, float dy_points, float degrees_per_point)
{
    const glm::vec3 target = state.position + state.front * radius;
    // Rust's orbit yaw is this yaw - 180 and its pitch this one negated: a drag right adds yaw, one down takes pitch.
    state.yaw += dx_points * degrees_per_point;
    state.pitch = std::clamp(state.pitch - dy_points * degrees_per_point, -kPitchLimitDegrees, kPitchLimitDegrees);
    update_camera_vectors(state);
    state.position = target - state.front * radius;
}

/// Moves the eye along its view from `radius` to `new_radius` ahead of the target, which stays put.
inline void dolly_to_radius(CameraControllerState state, float radius, float new_radius)
{ state.position += state.front * (radius - new_radius); }

}// namespace Kataglyphis::Frontend
