// The frame's maths from OxidANT, turned to Vulkan's clip Y; a plain translation unit, as the bridge header needs.
#include "common/Fog.hpp"
#include "common/GuiModelTransform.hpp"
#include "common/SceneUboMarshal.hpp"
#include "common/Shot.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <span>

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "oxidant_bridge/frame_math.h"

namespace Kataglyphis {

namespace {

    namespace frame_math = kataglyphis::oxidant::frame_math;

    auto toGlm(const frame_math::Matrix4 &matrix) -> glm::mat4 { return glm::make_mat4(matrix.columns.data()); }

    auto toGlm(const std::array<float, 4> &row) -> glm::vec4 { return { row[0], row[1], row[2], row[3] }; }

    auto toRust(const glm::mat4 &matrix) -> frame_math::Matrix4
    {
        frame_math::Matrix4 columns{};
        std::copy_n(glm::value_ptr(matrix), columns.columns.size(), columns.columns.begin());
        return columns;
    }

    auto toRust(ViewportFraction rect) -> frame_math::ViewportRect { return { rect.x0, rect.y0, rect.x1, rect.y1 }; }

    auto toArray(std::span<const float, 3> values) -> std::array<float, 3>
    { return { values[0], values[1], values[2] }; }

    auto toArray(const glm::vec3 &value) -> std::array<float, 3> { return { value.x, value.y, value.z }; }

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
    const std::array<float, 3> offset = frame_math::cloud_wind_offset(toArray(wind), timeSeconds);
    return { offset[0], offset[1], offset[2] };
}

auto sunTanRadius(float angularSizeDegrees) -> float { return frame_math::sun_tan_radius(angularSizeDegrees); }

auto shotOf(bool temporal, std::uint64_t screenSamples, std::uint32_t samplesPerFrame) -> Shot
{
    const frame_math::Shot shot = frame_math::shot(temporal, screenSamples, samplesPerFrame);
    return { .width = shot.width, .height = shot.height, .frames = shot.frames };
}

auto fogParams(const FogView &view) -> FogParams
{
    const frame_math::FogParams fog = frame_math::fog_params(frame_math::FogView{ .enabled = view.enabled,
      .density = view.density,
      .height = view.height,
      .glow = view.glow,
      .box_min = toArray(view.boxMin),
      .box_max = toArray(view.boxMax),
      .eye = toArray(view.eye),
      .view = toRust(view.view),
      .projection = toRust(view.projection),
      .reach = view.reach,
      .shade = view.shade,
      .sky_top = toArray(view.skyTop),
      .sky_bottom = toArray(view.skyBottom),
      .towards_sun = toArray(view.towardsSun),
      .sun = toArray(view.sun),
      .far_takes = toArray(view.farAir.takes),
      .far_molecules = toArray(view.farAir.molecules),
      .far_haze = toArray(view.farAir.haze),
      .far_glow = toArray(view.farAir.glow) });
    return { .air = toGlm(fog.air),
        .sky = toGlm(fog.sky),
        .eye = toGlm(fog.eye),
        .axis = toGlm(fog.axis),
        .corner = toGlm(fog.corner),
        .across = toGlm(fog.across),
        .down = toGlm(fog.down),
        .to_sun = toGlm(fog.to_sun),
        .sun = toGlm(fog.sun),
        .far_takes = toGlm(fog.far_takes),
        .far_molecules = toGlm(fog.far_molecules),
        .far_haze = toGlm(fog.far_haze),
        .far_glow = toGlm(fog.far_glow) };
}

auto sameAir(const FogParams &last, const FogParams &now) -> bool
{ return frame_math::same_air(std::bit_cast<frame_math::FogParams>(last), std::bit_cast<frame_math::FogParams>(now)); }

auto makeGuiModelTransform(std::span<const float, 3> position, std::span<const float, 3> rotationDegrees) -> glm::mat4
{ return toGlm(frame_math::model_transform(frame_math::ModelPose{ toArray(position), toArray(rotationDegrees) })); }

}// namespace Kataglyphis
