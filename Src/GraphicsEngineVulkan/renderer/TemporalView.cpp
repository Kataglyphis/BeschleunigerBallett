// A plain translation unit: the bridge header stays out of the module interfaces, which include only the plain header.
#include "renderer/TemporalView.hpp"

#include <algorithm>
#include <array>

#include <glm/gtc/type_ptr.hpp>

#include "oxidant_bridge/temporal.h"

namespace Kataglyphis::VulkanRendererInternals {

namespace {
    namespace ox = kataglyphis::oxidant::temporal;

    std::array<float, 16> columns(const glm::mat4 &matrix)
    {
        std::array<float, 16> values{};
        std::copy_n(glm::value_ptr(matrix), values.size(), values.begin());
        return values;
    }
}// namespace

struct TemporalView::Bridged
{ rust::Box<ox::TemporalView> view = ox::new_temporal_view(); };

TemporalView::TemporalView() : bridged(std::make_unique<Bridged>()) {}
TemporalView::~TemporalView() = default;
TemporalView::TemporalView(TemporalView &&) noexcept = default;
TemporalView &TemporalView::operator=(TemporalView &&) noexcept = default;

float temporalMipBias(const TemporalSizes &sizes) { return ox::mip_bias(sizes.scene.x, sizes.picture.x); }

glm::mat4 TemporalView::begin(const glm::mat4 &view, const glm::mat4 &projection, const TemporalSizes &sizes)
{
    const std::array<float, 16> moved = bridged->view->begin(ox::TemporalCamera{ .view = columns(view),
      .projection = columns(projection),
      .width = sizes.scene.x,
      .height = sizes.scene.y,
      .picture_width = sizes.picture.x,
      .picture_height = sizes.picture.y });
    return glm::make_mat4(moved.data());
}

TemporalResolve TemporalView::resolve(bool unchanged)
{
    const ox::TemporalResolve frame = bridged->view->resolve(unchanged);
    return TemporalResolve{
        .uniforms = { .reprojection = glm::make_mat4(frame.reprojection.data()),
          .view = glm::vec4(frame.jitter[0], frame.jitter[1], frame.sky_depth, 0.0F),
          .mean = glm::vec4(static_cast<float>(frame.frames), frame.held ? 1.0F : 0.0F, 0.0F, 0.0F) },
        .lastViewProjection = glm::make_mat4(frame.last_view_projection.data()),
    };
}

void TemporalView::restart() { bridged->view->restart(); }

void TemporalView::skip() { bridged->view->skip(); }

}// namespace Kataglyphis::VulkanRendererInternals
