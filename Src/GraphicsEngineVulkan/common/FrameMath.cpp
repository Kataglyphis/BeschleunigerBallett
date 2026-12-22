// The frame's maths from OxidANT, turned to Vulkan's clip Y; a plain translation unit, as the bridge header needs.
#include "common/GuiModelTransform.hpp"
#include "common/SceneUboMarshal.hpp"
#include "common/Shot.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "oxidant_bridge/frame_math.h"

namespace Kataglyphis {

namespace {

    namespace frame_math = kataglyphis::oxidant::frame_math;

    auto toGlm(const frame_math::Matrix4 &matrix) -> glm::mat4 { return glm::make_mat4(matrix.columns.data()); }

    auto toRust(ViewportFraction rect) -> frame_math::ViewportRect { return { rect.x0, rect.y0, rect.x1, rect.y1 }; }

    auto toArray(std::span<const float, 3> values) -> std::array<float, 3>
    { return { values[0], values[1], values[2] }; }

}// namespace

auto makeVulkanProjection(float fovDegrees, float aspect, float nearPlane, float farPlane) -> glm::mat4
{
    glm::mat4 projection = toGlm(frame_math::lens_projection(frame_math::Lens{ .fov_y_deg = fovDegrees,
      .frame_aspect = aspect,
      .near_plane = nearPlane,
      .far_plane = farPlane,
      .viewport = toRust(ViewportFraction{}) }));
    projection[1][1] *= -1.0F;
    return projection;
}

auto sanitizeViewportFraction(float x0, float y0, float x1, float y1) -> ViewportFraction
{
    const frame_math::ViewportRect rect = frame_math::viewport_remap({ x0, y0, x1, y1 }).sanitized;
    return { rect.x0, rect.y0, rect.x1, rect.y1 };
}

auto makeViewportRemap(ViewportFraction rect) -> glm::mat4
{
    glm::mat4 remap = toGlm(frame_math::viewport_remap(toRust(rect)).remap);
    // The rect's centre counts down from the top in Vulkan's clip space, up in WebGPU's.
    remap[3][1] *= -1.0F;
    return remap;
}

auto cloudWindOffset(glm::vec3 wind, double timeSeconds) -> glm::vec3
{
    const std::array<float, 3> offset = frame_math::cloud_wind_offset({ wind.x, wind.y, wind.z }, timeSeconds);
    return { offset[0], offset[1], offset[2] };
}

auto sunTanRadius(float angularSizeDegrees) -> float { return frame_math::sun_tan_radius(angularSizeDegrees); }

auto shotOf(bool temporal, std::uint64_t screenSamples, std::uint32_t samplesPerFrame) -> Shot
{
    const frame_math::Shot shot = frame_math::shot(temporal, screenSamples, samplesPerFrame);
    return { .width = shot.width, .height = shot.height, .frames = shot.frames };
}

auto makeGuiModelTransform(std::span<const float, 3> position, std::span<const float, 3> rotationDegrees) -> glm::mat4
{ return toGlm(frame_math::model_transform(frame_math::ModelPose{ toArray(position), toArray(rotationDegrees) })); }

}// namespace Kataglyphis
