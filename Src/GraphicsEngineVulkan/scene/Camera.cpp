module;

#include <glm/geometric.hpp>

#include "../../shared/frontend/CameraState.hpp"

#include <algorithm>
#include <cmath>
#include <glm/ext/matrix_float4x4.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/trigonometric.hpp>
#include <span>

module kataglyphis.vulkan.camera;

import kataglyphis.shared.frontend.camera_controller;

namespace {

// Kept out of Camera's interface, so a module importing the camera does not import the controller.
auto controllerState(Kataglyphis::Frontend::CameraState &s) -> Kataglyphis::Frontend::CameraControllerState
{
    return { .position = s.position,
        .front = s.front,
        .world_up = s.world_up,
        .right = s.right,
        .up = s.up,
        .yaw = s.yaw,
        .pitch = s.pitch,
        .movement_speed = s.movement_speed,
        .turn_speed = s.turn_speed };
}

// GUISceneSharedVars::shadow_distance's default, which every fixed pose was tuned with.
constexpr float kFixedShadowDistance = 60.0F;

}// namespace

// Debug frames the Dinosaurs scene; its far_plane must stay above shadowDistance, as shadowFar = min(both).
Camera::Camera()
  :
#if NDEBUG
    // Release loads crytek-sponza, which needs the wide-open defaults.
    camera_state{ .position = glm::vec3(0.0F, 2.0F, 0.0F),
        .front = {},
        .world_up = glm::vec3(0.0F, 1.0F, 0.0F),
        .right = {},
        .up = {},
        .yaw = -90.F,
        .pitch = 0.0F,
        .movement_speed = 10.F,
        .turn_speed = 0.25F,
        .near_plane = 0.1F,
        .far_plane = 4000.F,
        .fov = 45.F }
#else
    camera_state{ .position = glm::vec3(0.0F, 6.0F, 26.0F),
        .front = {},
        .world_up = glm::vec3(0.0F, 1.0F, 0.0F),
        .right = {},
        .up = {},
        .yaw = -90.F,
        .pitch = -10.0F,
        .movement_speed = 10.F,
        .turn_speed = 0.25F,
        .near_plane = 0.1F,
        .far_plane = 150.F,
        .fov = 45.F }
#endif
{
    update();
    fixedPose = pose(kFixedShadowDistance);
    // A placeholder 1 m out until the first scene loads, Rust's at_camera without a scene.
    orbit = Kataglyphis::OrbitReach{ .radius = 1.0F, .radiusMin = 0.0F, .radiusMax = 0.0F };
    set_orbit(Kataglyphis::orbitReach(fixedPose, Kataglyphis::SceneBounds{}));
    orbitDegreesPerPoint = Kataglyphis::orbitControls().degreesPerPoint;
}

void Camera::key_control(std::span<const bool> keys, float delta_time)
{
    const glm::vec3 before = camera_state.position;
    Kataglyphis::Frontend::apply_keyboard_input(controllerState(camera_state), keys, delta_time);
    // Rust's fly controls end the idle spin once they move the eye.
    if (camera_state.position != before) { autoOrbit = false; }
    update();
}

void Camera::mouse_control(float x_change, float y_change)
{
    if (x_change != 0.0F || y_change != 0.0F) { autoOrbit = false; }
    Kataglyphis::Frontend::apply_mouse_input(controllerState(camera_state), x_change, y_change);
}

void Camera::advance_auto_orbit(float delta_time)
{
    // Rust's AUTO_ORBIT_DEG_PER_S; a non-positive or NaN step turns nothing.
    constexpr float kAutoOrbitDegreesPerSecond = 30.0F;
    if (!autoOrbit || !(delta_time > 0.0F)) { return; }
    Kataglyphis::Frontend::apply_orbit_drag(
      controllerState(camera_state), orbit.radius, kAutoOrbitDegreesPerSecond * delta_time, 0.0F, 1.0F);
}

void Camera::orbit_control(float dx_points, float dy_points)
{
    // GLFW reports a still cursor too; a non-finite delta would poison the pose for good.
    if ((dx_points == 0.0F && dy_points == 0.0F) || !std::isfinite(dx_points) || !std::isfinite(dy_points)) { return; }
    autoOrbit = false;
    Kataglyphis::Frontend::apply_orbit_drag(
      controllerState(camera_state), orbit.radius, dx_points, dy_points, orbitDegreesPerPoint);
}

void Camera::zoom_control(float notches)
{
    if (notches == 0.0F) { return; }
    const float radius = Kataglyphis::zoomedRadius(orbit.radius, notches, orbit);
    Kataglyphis::Frontend::dolly_to_radius(controllerState(camera_state), orbit.radius, radius);
    orbit.radius = radius;
}

void Camera::set_orbit(const Kataglyphis::OrbitReach &reach)
{
    const float radius = std::isfinite(reach.radius) && reach.radius > 0.0F ? reach.radius : orbit.radius;
    orbit = Kataglyphis::OrbitReach{ .radius = radius, .radiusMin = reach.radiusMin, .radiusMax = reach.radiusMax };
}

auto Camera::pose(float shadowDistance) const -> Kataglyphis::CameraPose
{
    return Kataglyphis::CameraPose{ .eye = camera_state.position,
        .yaw = camera_state.yaw,
        .pitch = camera_state.pitch,
        .fov = camera_state.fov,
        .nearPlane = camera_state.near_plane,
        .farPlane = camera_state.far_plane,
        .movementSpeed = camera_state.movement_speed,
        .shadowDistance = shadowDistance };
}

void Camera::apply_pose(const Kataglyphis::CameraPose &newPose)
{
    camera_state.position = newPose.eye;
    camera_state.fov = newPose.fov;
    camera_state.near_plane = newPose.nearPlane;
    camera_state.far_plane = newPose.farPlane;
    camera_state.movement_speed = newPose.movementSpeed;
    set_orientation(newPose.yaw, newPose.pitch);
}

void Camera::set_near_plane(float near_plane) { camera_state.near_plane = near_plane; }

void Camera::set_far_plane(float far_plane) { camera_state.far_plane = far_plane; }

void Camera::set_fov(float fov) { camera_state.fov = fov; }

void Camera::set_movement_speed(float speed) { camera_state.movement_speed = speed; }

void Camera::set_camera_position(glm::vec3 new_camera_position) { camera_state.position = new_camera_position; }

void Camera::set_orientation(float yaw, float pitch)
{
    camera_state.yaw = yaw;
    camera_state.pitch = pitch;
    update();
}

auto Camera::calculate_viewmatrix() -> glm::mat4
{
    // very necessary for further calc
    return glm::lookAt(camera_state.position, camera_state.position + camera_state.front, camera_state.world_up);
}

Camera::~Camera() = default;

void Camera::update() { Kataglyphis::Frontend::update_camera_vectors(controllerState(camera_state)); }
