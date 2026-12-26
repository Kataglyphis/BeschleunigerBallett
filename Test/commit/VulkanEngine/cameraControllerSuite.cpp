// Guards CameraControllerState's field mapping: a reorder that rebinds right/up or yaw/pitch fails an axis check.

#include <glm/geometric.hpp>
#include <gtest/gtest.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <glm/glm.hpp>
#include <span>
#include <utility>

import kataglyphis.shared.frontend.camera_controller;

namespace {

constexpr float kEpsilon = 1e-4F;

void expect_vec3_near(const glm::vec3 &actual, const glm::vec3 &expected, float epsilon = kEpsilon)
{
    EXPECT_NEAR(actual.x, expected.x, epsilon);
    EXPECT_NEAR(actual.y, expected.y, epsilon);
    EXPECT_NEAR(actual.z, expected.z, epsilon);
}

// Stand-in for CameraState: each test owns the storage that `state(rig)` binds a reference aggregate to.
struct Rig
{
    glm::vec3 position{};
    glm::vec3 front{};
    glm::vec3 world_up{ 0.0F, 1.0F, 0.0F };
    glm::vec3 right{};
    glm::vec3 up{};
    float yaw = -90.0F;
    float pitch = 0.0F;
    float movement_speed = 10.0F;
    float turn_speed = 0.25F;
};

Kataglyphis::Frontend::CameraControllerState state(Rig &rig)
{
    return { .position = rig.position,
        .front = rig.front,
        .world_up = rig.world_up,
        .right = rig.right,
        .up = rig.up,
        .yaw = rig.yaw,
        .pitch = rig.pitch,
        .movement_speed = rig.movement_speed,
        .turn_speed = rig.turn_speed };
}

}// namespace

TEST(CameraControllerUnit, WKeyMovesAlongFrontAndSAlongMinusFront)
{
    Rig rig;
    Kataglyphis::Frontend::update_camera_vectors(state(rig));

    const glm::vec3 start = rig.position;
    const glm::vec3 front = rig.front;
    constexpr float kDeltaTime = 0.5F;
    const float kStep = rig.movement_speed * kDeltaTime;

    std::array<bool, GLFW_KEY_LAST + 1> keys{};
    keys[GLFW_KEY_W] = true;
    Kataglyphis::Frontend::apply_keyboard_input(state(rig), keys, kDeltaTime);
    expect_vec3_near(rig.position, start + front * kStep);

    keys[GLFW_KEY_W] = false;
    keys[GLFW_KEY_S] = true;
    Kataglyphis::Frontend::apply_keyboard_input(state(rig), keys, kDeltaTime);
    expect_vec3_near(rig.position, start);
}

TEST(CameraControllerUnit, DKeyMovesAlongRightAndAAlongMinusRight)
{
    Rig rig;
    Kataglyphis::Frontend::update_camera_vectors(state(rig));

    const glm::vec3 start = rig.position;
    const glm::vec3 right = rig.right;
    constexpr float kDeltaTime = 0.5F;
    const float kStep = rig.movement_speed * kDeltaTime;

    std::array<bool, GLFW_KEY_LAST + 1> keys{};
    keys[GLFW_KEY_D] = true;
    Kataglyphis::Frontend::apply_keyboard_input(state(rig), keys, kDeltaTime);
    // A right/up rebind would move along `up` (mostly +Y) instead, which this catches.
    expect_vec3_near(rig.position, start + right * kStep);

    keys[GLFW_KEY_D] = false;
    keys[GLFW_KEY_A] = true;
    Kataglyphis::Frontend::apply_keyboard_input(state(rig), keys, kDeltaTime);
    expect_vec3_near(rig.position, start);
}

TEST(CameraControllerUnit, QAndEChangeYawInOppositeDirections)
{
    Rig rig;
    const float start_yaw = rig.yaw;
    constexpr float kDeltaTime = 1.0F;

    std::array<bool, GLFW_KEY_LAST + 1> keys{};
    keys[GLFW_KEY_Q] = true;
    Kataglyphis::Frontend::apply_keyboard_input(state(rig), keys, kDeltaTime);
    EXPECT_LT(rig.yaw, start_yaw);

    rig.yaw = start_yaw;
    keys[GLFW_KEY_Q] = false;
    keys[GLFW_KEY_E] = true;
    Kataglyphis::Frontend::apply_keyboard_input(state(rig), keys, kDeltaTime);
    EXPECT_GT(rig.yaw, start_yaw);
}

// A flight through saved views ends on any of them, also where two held keys cancel out and nothing moves.
TEST(CameraControllerUnit, AFlyKeyIsHeldForEachOfTheSixAndNoOther)
{
    std::array<bool, GLFW_KEY_LAST + 1> keys{};
    EXPECT_FALSE(Kataglyphis::Frontend::is_fly_key_held(keys));
    for (const int key : { GLFW_KEY_W, GLFW_KEY_A, GLFW_KEY_S, GLFW_KEY_D, GLFW_KEY_Q, GLFW_KEY_E }) {
        keys.at(static_cast<std::size_t>(key)) = true;
        EXPECT_TRUE(Kataglyphis::Frontend::is_fly_key_held(keys)) << "key " << key;
        keys.at(static_cast<std::size_t>(key)) = false;
    }
    keys[GLFW_KEY_F1] = true;
    EXPECT_FALSE(Kataglyphis::Frontend::is_fly_key_held(keys)) << "F1 shows the editor";
    keys[GLFW_KEY_W] = true;
    keys[GLFW_KEY_S] = true;
    EXPECT_TRUE(Kataglyphis::Frontend::is_fly_key_held(keys));
    EXPECT_FALSE(Kataglyphis::Frontend::is_fly_key_held(std::span<const bool>{})) << "no key array";
}

TEST(CameraControllerUnit, KeyboardYawRateIsIndependentOfMovementSpeed)
{
    Rig slow_rig;
    slow_rig.movement_speed = 10.0F;
    Rig fast_rig;
    fast_rig.movement_speed = 100.0F;
    constexpr float kDeltaTime = 0.5F;

    std::array<bool, GLFW_KEY_LAST + 1> keys{};
    keys[GLFW_KEY_Q] = true;
    Kataglyphis::Frontend::apply_keyboard_input(state(slow_rig), keys, kDeltaTime);
    Kataglyphis::Frontend::apply_keyboard_input(state(fast_rig), keys, kDeltaTime);

    const float expected_yaw = -90.0F - Kataglyphis::Frontend::kKeyboardTurnDegreesPerSecond * kDeltaTime;
    EXPECT_NEAR(slow_rig.yaw, expected_yaw, kEpsilon);
    EXPECT_NEAR(fast_rig.yaw, expected_yaw, kEpsilon);
}

TEST(CameraControllerUnit, KeyboardYawUpdatesTheBasis)
{
    Rig rig;
    Kataglyphis::Frontend::update_camera_vectors(state(rig));
    const glm::vec3 start_front = rig.front;

    std::array<bool, GLFW_KEY_LAST + 1> keys{};
    keys[GLFW_KEY_Q] = true;
    Kataglyphis::Frontend::apply_keyboard_input(state(rig), keys, 1.0F);

    EXPECT_GT(glm::length(rig.front - start_front), kEpsilon);
}

TEST(CameraControllerUnit, PitchClampsAtPlusMinus89)
{
    Rig rig;
    Kataglyphis::Frontend::apply_mouse_input(state(rig), 0.0F, 100000.0F);

    const float expected_y = std::sin(glm::radians(89.0F));
    EXPECT_NEAR(rig.pitch, 89.0F, kEpsilon);
    EXPECT_NEAR(rig.front.y, expected_y, kEpsilon);

    Kataglyphis::Frontend::apply_mouse_input(state(rig), 0.0F, -200000.0F);
    EXPECT_NEAR(rig.pitch, -89.0F, kEpsilon);
    EXPECT_NEAR(rig.front.y, -expected_y, kEpsilon);
}

TEST(CameraControllerUnit, FrontIsNormalizedAndRightIsPerpendicularToFront)
{
    Rig rig;
    Kataglyphis::Frontend::apply_mouse_input(state(rig), 123.0F, -37.0F);

    EXPECT_NEAR(glm::length(rig.front), 1.0F, kEpsilon);
    EXPECT_NEAR(glm::length(rig.right), 1.0F, kEpsilon);
    EXPECT_NEAR(glm::length(rig.up), 1.0F, kEpsilon);
    EXPECT_NEAR(glm::dot(rig.front, rig.right), 0.0F, kEpsilon);
    EXPECT_NEAR(glm::dot(rig.front, rig.up), 0.0F, kEpsilon);
    EXPECT_NEAR(glm::dot(rig.right, rig.up), 0.0F, kEpsilon);
}

TEST(CameraControllerUnit, AShortKeySpanIsIgnoredRatherThanReadPastTheEnd)
{
    Rig rig;
    Kataglyphis::Frontend::update_camera_vectors(state(rig));
    const glm::vec3 start_position = rig.position;
    const float start_yaw = rig.yaw;

    // Every movement key is >= 65, past this span's end; ASan catches a read there, so they must count as released.
    const std::array<bool, 4> short_keys{ true, true, true, true };
    Kataglyphis::Frontend::apply_keyboard_input(state(rig), short_keys, 1.0F);

    expect_vec3_near(rig.position, start_position);
    EXPECT_NEAR(rig.yaw, start_yaw, kEpsilon);
}

namespace {

// Rust's OrbitCamera::eye for an orbit about `target`: yaw and pitch of the offset toward the eye, in degrees.
glm::vec3 rust_orbit_eye(const glm::vec3 &target, float radius, float yaw_deg, float pitch_deg)
{
    const float yaw = glm::radians(yaw_deg);
    const float pitch = glm::radians(std::clamp(pitch_deg, -89.0F, 89.0F));
    return target
           + radius * glm::vec3(std::cos(pitch) * std::cos(yaw), std::sin(pitch), std::cos(pitch) * std::sin(yaw));
}

}// namespace

TEST(CameraControllerUnit, AnOrbitDragTurnsAboutTheTargetAsRustsOrbitDoes)
{
    Rig rig;
    rig.position = glm::vec3(0.0F, 6.0F, 26.0F);
    rig.pitch = -10.0F;
    Kataglyphis::Frontend::update_camera_vectors(state(rig));
    constexpr float kRadius = 20.0F;
    constexpr float kDegreesPerPoint = 0.25F;
    const glm::vec3 target = rig.position + rig.front * kRadius;
    // The orbit camera's angles point from the target back at the eye.
    float orbit_yaw = rig.yaw - 180.0F;
    float orbit_pitch = -rig.pitch;

    // Right 40 and down 20 points, then far enough down to reach the clamp.
    for (const auto &[dx, dy] : { std::pair{ 40.0F, 0.0F }, std::pair{ 0.0F, 20.0F }, std::pair{ -12.0F, 900.0F } }) {
        const float height = rig.position.y;
        Kataglyphis::Frontend::apply_orbit_drag(state(rig), kRadius, dx, dy, kDegreesPerPoint);
        orbit_yaw += dx * kDegreesPerPoint;
        orbit_pitch = std::clamp(orbit_pitch + dy * kDegreesPerPoint, -89.0F, 89.0F);
        expect_vec3_near(rig.position, rust_orbit_eye(target, kRadius, orbit_yaw, orbit_pitch), 1e-3F);
        expect_vec3_near(rig.position + rig.front * kRadius, target, 1e-3F);
        if (dy > 0.0F) { EXPECT_GT(rig.position.y, height) << "a drag down lifts the eye over the target"; }
    }
    EXPECT_FLOAT_EQ(rig.pitch, -89.0F);
    EXPECT_NEAR(rig.yaw, -90.0F + 28.0F * kDegreesPerPoint, kEpsilon);
}

TEST(CameraControllerUnit, ADollyMovesTheEyeAlongItsViewAndKeepsTheTarget)
{
    Rig rig;
    rig.yaw = 30.0F;
    rig.pitch = 20.0F;
    Kataglyphis::Frontend::update_camera_vectors(state(rig));
    const glm::vec3 front = rig.front;
    const glm::vec3 target = rig.position + front * 8.0F;
    Kataglyphis::Frontend::dolly_to_radius(state(rig), 8.0F, 3.0F);
    expect_vec3_near(rig.position + front * 3.0F, target);
    expect_vec3_near(rig.front, front);
}
