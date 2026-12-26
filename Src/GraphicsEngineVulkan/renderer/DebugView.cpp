// A plain translation unit: the bridge header stays out of the module interfaces, which include only the plain header.
#include "renderer/DebugView.hpp"

#include <algorithm>
#include <array>

#include "oxidant_bridge/debug_view.h"

namespace Kataglyphis::VulkanRendererInternals {
namespace {

    namespace bridge = kataglyphis::oxidant::debug_view;

    constexpr bool same(DebugView here, bridge::DebugView there)
    { return static_cast<std::uint8_t>(here) == static_cast<std::uint8_t>(there); }
    static_assert(same(DebugView::Off, bridge::DebugView::Off));
    static_assert(same(DebugView::BaseColor, bridge::DebugView::BaseColor));
    static_assert(same(DebugView::Normal, bridge::DebugView::Normal));
    static_assert(same(DebugView::Roughness, bridge::DebugView::Roughness));
    static_assert(same(DebugView::Metallic, bridge::DebugView::Metallic));
    static_assert(same(DebugView::Emissive, bridge::DebugView::Emissive));
    static_assert(same(DebugView::Occlusion, bridge::DebugView::Occlusion));
    static_assert(same(DebugView::DielectricReflectance, bridge::DebugView::DielectricReflectance));
    static_assert(same(DebugView::Depth, bridge::DebugView::Depth));
    static_assert(same(DebugView::ShadowCascades, bridge::DebugView::ShadowCascades));
    static_assert(same(DebugView::Wireframe, bridge::DebugView::Wireframe));

    std::vector<DebugViewRow> bridgedRows()
    {
        const auto shared = bridge::debug_views();
        std::vector<DebugViewRow> rows;
        rows.reserve(shared.size());
        for (const bridge::DebugViewRow &row : shared) {
            rows.push_back(DebugViewRow{ .view = static_cast<DebugView>(row.view),
              .label = std::string(row.label),
              .hint = std::string(row.hint) });
        }
        // The bridge logged why it gave none; the editor still names what it draws.
        if (rows.empty()) { rows.push_back(DebugViewRow{ .view = DebugView::Off, .label = "Off", .hint = {} }); }
        return rows;
    }

    std::array<float, 3> xyz(glm::vec3 v) { return { v.x, v.y, v.z }; }

}// namespace

const std::vector<DebugViewRow> &debugViewRows()
{
    static const std::vector<DebugViewRow> rows = bridgedRows();
    return rows;
}

const DebugViewRow &debugViewRow(DebugView view)
{
    const std::vector<DebugViewRow> &rows = debugViewRows();
    const auto row = std::ranges::find_if(rows, [view](const DebugViewRow &each) { return each.view == view; });
    return row != rows.end() ? *row : rows.front();
}

float debugDepthReach(glm::vec3 eye, glm::vec3 forward, glm::vec3 boxMin, glm::vec3 boxMax)
{ return bridge::depth_reach(xyz(eye), xyz(forward), xyz(boxMin), xyz(boxMax)); }

std::vector<std::uint32_t> wireframeEdges(std::span<const std::uint32_t> triangles)
{
    const auto edges = bridge::edge_indices(rust::Slice<const std::uint32_t>(triangles.data(), triangles.size()));
    return { edges.begin(), edges.end() };
}

}// namespace Kataglyphis::VulkanRendererInternals
