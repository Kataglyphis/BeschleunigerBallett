module;

#include <glm/glm.hpp>

#include <optional>
#include <string>
#include <vector>

export module kataglyphis.vulkan.scene_framing;

export namespace Kataglyphis {

/// A camera the loaded file authors, at its node's world pose.
struct SceneCamera
{
    std::string name;
    glm::vec3 eye{ 0.0F };
    /// The way it looks, a unit vector.
    glm::vec3 forward{ 0.0F, 0.0F, -1.0F };
    /// 0 for an orthographic camera.
    float yfovRadians = 0.0F;
};

/// The loaded model's world-space box; `valid` false while it has no vertices.
struct SceneBounds
{
    bool valid = false;
    glm::vec3 min{ 0.0F };
    glm::vec3 max{ 0.0F };
};

/// What a loaded file says about itself beyond its geometry.
struct SceneMetadata
{
    std::vector<SceneCamera> cameras;
    /// The camera `scenes[scene].extras.active_camera` names, an index into `cameras`, or -1.
    int activeCamera = -1;
    /// `asset.copyright`, else the `ATTRIBUTION.txt` beside the model; empty for none.
    std::string credit;
    SceneBounds bounds;
};

/// Camera's pose in its own convention: degrees, front = (cos pitch cos yaw, sin pitch, cos pitch sin yaw).
struct CameraPose
{
    glm::vec3 eye{ 0.0F };
    float yaw = -90.0F;
    float pitch = 0.0F;
    float fov = 45.0F;
    float nearPlane = 0.1F;
    float farPlane = 100.0F;
    float movementSpeed = 10.0F;
    float shadowDistance = 60.0F;
};

/// Which framing a load got.
enum class FramingSource : int {
    FixedPose = 0,
    ActiveCamera = 1,
    FirstCamera = 2,
    Bounds = 3,
};

struct SceneFraming
{
    bool framed = false;
    FramingSource source = FramingSource::FixedPose;
    /// `fixed` itself when `framed` is false.
    CameraPose pose;
};

/// Where the camera orbits, `radius` ahead of its eye, and the radius the wheel keeps to.
struct OrbitReach
{
    float radius = 0.0F;
    float radiusMin = 0.0F;
    float radiusMax = 0.0F;
};

/// How a drag turns the orbit and the wheel zooms it: the Rust editor's OrbitController.
struct OrbitControls
{
    float degreesPerPoint = 0.0F;
    float zoomStep = 0.0F;
    /// The wheel's range while a camera has none of its own.
    float defaultRadiusMin = 0.0F;
    float defaultRadiusMax = 0.0F;
};

/// OxidANT's orbit_controls, through the bridge.
OrbitControls orbitControls();

/// OxidANT's orbit_reach: a camera at `pose` orbits ahead at the depth of the centre of `bounds`, as an authored one.
OrbitReach orbitReach(const CameraPose &pose, const SceneBounds &bounds);

/// The radius after `notches` of the wheel, positive zooming in, with Rust's step within `reach`'s range.
float zoomedRadius(float radius, float notches, const OrbitReach &reach);

/// OxidANT's framing: at the scene's own camera, at its bounds past `fixed`'s depth range, else `fixed` (owner rule).
SceneFraming frameScene(const SceneMetadata &metadata, const CameraPose &fixed);

/// The scene's start view, which Frame the scene returns to: its framing, else `fixed`, fly speed included.
CameraPose startView(const SceneFraming &framing, const CameraPose &fixed)
{ return framing.framed ? framing.pose : fixed; }

/// The pose a newly loaded scene starts at: its framing, else `fixed` after a framed scene, else none (the camera stays).
std::optional<CameraPose> startPose(const SceneFraming &framing, const CameraPose &fixed, bool previousFramed)
{
    if (framing.framed || previousFramed) { return startView(framing, fixed); }
    return std::nullopt;
}

}// namespace Kataglyphis
