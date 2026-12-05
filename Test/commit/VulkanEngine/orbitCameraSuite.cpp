// The camera's orbit and wheel zoom with the Rust editor's constants and its reach on a scene, through the bridge.

#include <gtest/gtest.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/glm.hpp>
#include <limits>

import kataglyphis.vulkan.camera;

namespace {

void expect_near(const glm::vec3 &actual, const glm::vec3 &expected, float tolerance)
{
    EXPECT_LE(glm::distance(actual, expected), tolerance)
      << "(" << actual.x << ", " << actual.y << ", " << actual.z << ")";
}

// Rust's tests' room: 10 x 4 x 10 m, its centre 20 m down -Z from the Release start pose's eye.
constexpr Kataglyphis::SceneBounds kRoom{ .valid = true,
    .min = glm::vec3(-5.0F, 0.0F, -25.0F),
    .max = glm::vec3(5.0F, 4.0F, -15.0F) };

Kataglyphis::CameraPose release_pose()
{
    return Kataglyphis::CameraPose{ .eye = glm::vec3(0.0F, 2.0F, 0.0F),
        .yaw = -90.0F,
        .pitch = 0.0F,
        .fov = 45.0F,
        .nearPlane = 0.1F,
        .farPlane = 4000.0F,
        .movementSpeed = 10.0F,
        .shadowDistance = 60.0F };
}

}// namespace

// OxidANT's orbit_controls, the values its OrbitController and its bridge test name.
TEST(OrbitCameraUnit, TheControlsAreTheRustEditors)
{
    const Kataglyphis::OrbitControls controls = Kataglyphis::orbitControls();
    EXPECT_FLOAT_EQ(controls.degreesPerPoint, 0.25F);
    EXPECT_FLOAT_EQ(controls.zoomStep, 0.1F);
    EXPECT_FLOAT_EQ(controls.defaultRadiusMin, 0.2F);
    EXPECT_FLOAT_EQ(controls.defaultRadiusMax, 500.0F);
}

TEST(OrbitCameraUnit, AWheelNotchTakesRustsStepOffTowardTheTargetWithinTheRange)
{
    Camera camera;
    camera.set_orbit(Kataglyphis::OrbitReach{ .radius = 10.0F, .radiusMin = 1.0F, .radiusMax = 20.0F });
    const glm::vec3 target = camera.get_orbit_target();
    const glm::vec3 direction = camera.get_camera_direction();

    camera.zoom_control(1.0F);
    EXPECT_NEAR(camera.get_orbit().radius, 9.0F, 1e-4F);
    expect_near(camera.get_orbit_target(), target, 1e-4F);
    EXPECT_NEAR(glm::distance(camera.get_camera_position(), target), 9.0F, 1e-4F);
    EXPECT_NEAR(glm::dot(camera.get_camera_direction(), direction), 1.0F, 1e-6F);
    camera.zoom_control(-1.0F);
    EXPECT_NEAR(camera.get_orbit().radius, 10.0F, 1e-4F) << "in then out returns";
    camera.zoom_control(50.0F);
    EXPECT_FLOAT_EQ(camera.get_orbit().radius, 1.0F);
    camera.zoom_control(-50.0F);
    EXPECT_FLOAT_EQ(camera.get_orbit().radius, 20.0F);
    expect_near(camera.get_orbit_target(), target, 1e-3F);
    camera.zoom_control(std::numeric_limits<float>::quiet_NaN());
    EXPECT_FLOAT_EQ(camera.get_orbit().radius, 20.0F);

    // A reach without a range of its own holds to Rust's default one.
    camera.set_orbit(Kataglyphis::OrbitReach{ .radius = 10.0F, .radiusMin = 0.0F, .radiusMax = 0.0F });
    camera.zoom_control(-100.0F);
    EXPECT_FLOAT_EQ(camera.get_orbit().radius, 500.0F);
}

TEST(OrbitCameraUnit, ADragOrbitsTheTargetAtRustsDegreesPerPoint)
{
    Camera camera;
    camera.set_orbit(Kataglyphis::OrbitReach{ .radius = 5.0F, .radiusMin = 0.2F, .radiusMax = 500.0F });
    const glm::vec3 target = camera.get_orbit_target();
    const float yaw = camera.get_yaw();

    // Rust's controller test: a 10 point drag turns 10 x rotate_speed_deg_per_px.
    camera.orbit_control(10.0F, 0.0F);
    EXPECT_NEAR(camera.get_yaw() - yaw, 2.5F, 1e-4F);
    expect_near(camera.get_orbit_target(), target, 1e-4F);
    EXPECT_NEAR(glm::distance(camera.get_camera_position(), target), 5.0F, 1e-4F);
    const glm::vec3 eye = camera.get_camera_position();
    camera.orbit_control(std::numeric_limits<float>::infinity(), 0.0F);
    expect_near(camera.get_camera_position(), eye, 0.0F);

    // Flying carries the target along at the same radius, as Rust's fly camera does.
    std::array<bool, GLFW_KEY_LAST + 1> keys{};
    keys[GLFW_KEY_W] = true;
    camera.key_control(keys, 0.5F);
    const glm::vec3 flown = camera.get_camera_position() - eye;
    expect_near(camera.get_orbit_target(), target + flown, 1e-4F);
    EXPECT_FLOAT_EQ(camera.get_orbit().radius, 5.0F);
}

// OxidANT's orbit_reach: an authored camera's target, ahead at the depth of the scene's centre.
TEST(OrbitCameraUnit, AStartViewOrbitsAtTheScenesDepthAhead)
{
    const Kataglyphis::OrbitReach room = Kataglyphis::orbitReach(release_pose(), kRoom);
    EXPECT_NEAR(room.radius, 20.0F, 1e-4F);
    EXPECT_FLOAT_EQ(room.radiusMin, 0.2F);
    EXPECT_FLOAT_EQ(room.radiusMax, 2000.0F);
    EXPECT_FLOAT_EQ(Kataglyphis::orbitReach(release_pose(), Kataglyphis::SceneBounds{}).radius, 1.0F);

    // A bounds-framed start view looks at the centre, so its orbit turns about it.
    constexpr Kataglyphis::SceneBounds kArena{
        .valid = true, .min = glm::vec3(-4000.0F, -11.25F, -4000.0F), .max = glm::vec3(4000.0F, 58.6F, 4000.0F)
    };
    const Kataglyphis::SceneFraming framing = Kataglyphis::frameScene(
      Kataglyphis::SceneMetadata{ .cameras = {}, .activeCamera = -1, .credit = {}, .bounds = kArena }, release_pose());
    ASSERT_TRUE(framing.framed);
    Camera camera;
    camera.apply_pose(framing.pose);
    camera.set_orbit(Kataglyphis::orbitReach(framing.pose, kArena));
    const glm::vec3 centre = (kArena.min + kArena.max) * 0.5F;
    expect_near(camera.get_orbit_target(), centre, 1e-3F * glm::distance(framing.pose.eye, centre));
    EXPECT_LE(camera.get_orbit().radiusMin, camera.get_orbit().radius);
    EXPECT_GE(camera.get_orbit().radiusMax, camera.get_orbit().radius);
}

TEST(OrbitCameraUnit, TheCameraStartsOneUnitOutAndKeepsAPositiveRadius)
{
    Camera camera;
    const Kataglyphis::CameraPose &fixed = camera.fixed_pose();
    EXPECT_FLOAT_EQ(camera.get_orbit().radius, 1.0F);
    EXPECT_FLOAT_EQ(camera.get_orbit().radiusMin, std::min(fixed.nearPlane * 2.0F, 1.0F));
    EXPECT_FLOAT_EQ(camera.get_orbit().radiusMax, std::max(fixed.farPlane * 0.5F, 1.0F));
    for (const float broken : { 0.0F, -3.0F, std::numeric_limits<float>::quiet_NaN() }) {
        camera.set_orbit(Kataglyphis::OrbitReach{ .radius = broken, .radiusMin = 0.2F, .radiusMax = 9.0F });
        EXPECT_FLOAT_EQ(camera.get_orbit().radius, 1.0F) << broken;
    }
}

// Rust's idle spin: 30 degrees a second about the orbit's target, which stays put at the orbit's radius.
TEST(OrbitCameraUnit, TheIdleSpinTurnsAboutTheTargetAtRustsRate)
{
    Camera camera;
    camera.set_orbit(Kataglyphis::OrbitReach{ .radius = 10.0F, .radiusMin = 1.0F, .radiusMax = 20.0F });
    const glm::vec3 target = camera.get_orbit_target();
    const float yaw = camera.get_yaw();

    camera.advance_auto_orbit(1.0F);
    EXPECT_FLOAT_EQ(camera.get_yaw(), yaw) << "off until a load turns it on";

    camera.set_auto_orbit(true);
    camera.advance_auto_orbit(1.0F);
    EXPECT_NEAR(camera.get_yaw(), yaw + 30.0F, 1e-3F);
    expect_near(camera.get_orbit_target(), target, 1e-3F);
    EXPECT_NEAR(glm::distance(camera.get_camera_position(), target), 10.0F, 1e-3F);
    for (const float broken : { 0.0F, -1.0F, std::numeric_limits<float>::quiet_NaN() }) {
        camera.advance_auto_orbit(broken);
        EXPECT_NEAR(camera.get_yaw(), yaw + 30.0F, 1e-3F) << broken;
    }
}

// As Rust's: a drag, a look and a fly key end the spin; the wheel and a still cursor do not.
TEST(OrbitCameraUnit, ADragALookOrAFlyKeyEndsTheIdleSpin)
{
    Camera camera;
    camera.set_orbit(Kataglyphis::OrbitReach{ .radius = 10.0F, .radiusMin = 1.0F, .radiusMax = 20.0F });
    std::array<bool, GLFW_KEY_LAST + 1> keys{};

    camera.set_auto_orbit(true);
    camera.zoom_control(1.0F);
    camera.orbit_control(0.0F, 0.0F);
    camera.mouse_control(0.0F, 0.0F);
    camera.key_control(keys, 0.5F);
    EXPECT_TRUE(camera.auto_orbit());

    camera.orbit_control(4.0F, 0.0F);
    EXPECT_FALSE(camera.auto_orbit()) << "a drag";

    camera.set_auto_orbit(true);
    camera.mouse_control(1.0F, 0.0F);
    EXPECT_FALSE(camera.auto_orbit()) << "a look";

    camera.set_auto_orbit(true);
    keys[GLFW_KEY_W] = true;
    camera.key_control(keys, 0.5F);
    EXPECT_FALSE(camera.auto_orbit()) << "a fly key";
}
