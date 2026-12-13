// A plain translation unit: the bridge header stays out of the module interfaces, which include only the plain header.
#include "scene/light/directional_light/CascadeFitBridge.hpp"

#include <algorithm>
#include <span>

#include <glm/gtc/type_ptr.hpp>

#include "oxidant_bridge/cascades.h"

namespace Kataglyphis {

auto fitCascadesInRust(const CascadeFitRequest &request, std::span<float> out) -> bool
{
    kataglyphis::oxidant::cascades::FitInput input{};
    const float *view = glm::value_ptr(request.view);
    std::copy_n(view, input.view.size(), input.view.begin());
    input.fov_y_deg = request.fovYDeg;
    input.aspect = request.aspect;
    input.near_plane = request.nearPlane;
    input.far_plane = request.farPlane;
    input.toward_light = { request.towardLight.x, request.towardLight.y, request.towardLight.z };
    input.shadow_distance = request.shadowDistance;
    input.split_lambda = request.splitLambda;
    input.resolution = request.resolution;
    input.cascade_count = request.cascadeCount;
    input.has_bounds = request.hasBounds;
    input.bounds_min = { request.boundsMin.x, request.boundsMin.y, request.boundsMin.z };
    input.bounds_max = { request.boundsMax.x, request.boundsMax.y, request.boundsMax.z };
    return kataglyphis::oxidant::cascades::fit_cascades(input, rust::Slice<float>(out.data(), out.size()));
}

}// namespace Kataglyphis
