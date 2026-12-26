// A plain translation unit: the bridge header stays out of the module interfaces, which include only the plain header.
#include "renderer/DebugLines.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

#include <glm/gtc/type_ptr.hpp>

#include "oxidant_bridge/debug_lines.h"

namespace Kataglyphis::VulkanRendererInternals {
namespace {

    namespace bridge = kataglyphis::oxidant::debug_lines;

    std::vector<DebugLineRow> bridgedRows()
    {
        const auto shared = bridge::line_sets();
        std::vector<DebugLineRow> rows;
        rows.reserve(shared.size());
        for (const bridge::LineSetRow &row : shared) {
            rows.push_back(DebugLineRow{ .set = static_cast<DebugLineSet>(row.bit),
              .label = std::string(row.label),
              .hint = std::string(row.hint) });
        }
        return rows;
    }

    std::array<float, 16> columns(const glm::mat4 &matrix)
    {
        std::array<float, 16> numbers{};
        std::copy_n(glm::value_ptr(matrix), numbers.size(), numbers.begin());
        return numbers;
    }

    std::array<float, 3> xyz(glm::vec3 v) { return { v.x, v.y, v.z }; }

    // glm's types hold floats and nothing else, so a run of them is one of floats.
    template<typename Numbers> rust::Slice<const float> floats(std::span<const Numbers> values)
    {
        static_assert(sizeof(Numbers) % sizeof(float) == 0);
        if (values.empty()) { return {}; }
        return { reinterpret_cast<const float *>(values.data()), values.size_bytes() / sizeof(float) };
    }

}// namespace

const std::vector<DebugLineRow> &debugLineRows()
{
    static const std::vector<DebugLineRow> rows = bridgedRows();
    return rows;
}

std::vector<DebugLineEnd> debugLineEnds(const DebugLineFrame &frame)
{
    const bridge::LineFrame numbers{ .sets = frame.sets,
        .view_proj = columns(frame.viewProjection),
        .culling = columns(frame.culling),
        .exposure_ev = frame.exposureEv,
        .scene_min = xyz(frame.sceneBox[0]),
        .scene_max = xyz(frame.sceneBox[1]) };
    const auto laid =
      bridge::line_ends(numbers, floats(frame.meshBoxes), floats(frame.lightRows), floats(frame.cascades));
    std::vector<DebugLineEnd> ends;
    ends.reserve(laid.size());
    for (const bridge::LineEnd &end : laid) {
        ends.push_back(
          DebugLineEnd{ .clip = glm::make_vec4(end.clip.data()), .light = glm::make_vec4(end.light.data()) });
    }
    return ends;
}

struct HeldCullingView::Impl
{ rust::Box<bridge::CullingView> view = bridge::new_culling_view(); };

HeldCullingView::HeldCullingView() : impl(std::make_unique<Impl>()) {}
HeldCullingView::HeldCullingView(HeldCullingView &&) noexcept = default;
HeldCullingView &HeldCullingView::operator=(HeldCullingView &&) noexcept = default;
HeldCullingView::~HeldCullingView() = default;

glm::mat4 HeldCullingView::ofFrame(std::uint8_t sets, const glm::mat4 &camera)
{ return glm::make_mat4(impl->view->culling_view(sets, columns(camera)).data()); }

void HeldCullingView::forgetScene() { impl->view->forget_scene(); }

}// namespace Kataglyphis::VulkanRendererInternals
