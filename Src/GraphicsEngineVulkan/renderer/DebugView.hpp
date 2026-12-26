#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <span>
#include <string>
#include <vector>

namespace Kataglyphis::VulkanRendererInternals {

// OxidANT's DebugView, whose values debug_view.slang reads; DebugView.cpp holds the two enums together.
enum class DebugView : std::uint8_t {
    Off,
    BaseColor,
    Normal,
    Roughness,
    Metallic,
    Emissive,
    Occlusion,
    DielectricReflectance,
    Depth,
    ShadowCascades,
    Wireframe
};

// A view as the Renderer tab lists it: its label and its hover text.
struct DebugViewRow
{
    DebugView view = DebugView::Off;
    std::string label;
    std::string hint;
};

// Every view in the Rust editor's order, Off first.
[[nodiscard]] const std::vector<DebugViewRow> &debugViewRows();
// The row of `view`, and Off's for a value that names none.
[[nodiscard]] const DebugViewRow &debugViewRow(DebugView view);

// How far along `forward`, a unit vector, the depth view reaches: to the far corner of the scene's box.
[[nodiscard]] float debugDepthReach(glm::vec3 eye, glm::vec3 forward, glm::vec3 boxMin, glm::vec3 boxMax);

// Each edge of a triangle list once, as a line list over the same vertices.
[[nodiscard]] std::vector<std::uint32_t> wireframeEdges(std::span<const std::uint32_t> triangles);

}// namespace Kataglyphis::VulkanRendererInternals
