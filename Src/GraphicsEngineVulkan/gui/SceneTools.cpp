// A plain translation unit: bridge headers stay in .cpp files, and SceneTools.hpp declares these.
#include "gui/SceneTools.hpp"

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <tuple>

#include <glm/glm.hpp>
#include <imgui.h>
#include <imgui_internal.h>

#include "oxidant_bridge/scene_tools.h"

import kataglyphis.shared.frontend.key_bindings;
import kataglyphis.shared.imgui.style;

namespace Kataglyphis::Frontend {

namespace ox = kataglyphis::oxidant::scene_tools;

namespace {

    std::array<float, 3> toArray(const glm::vec3 &from) { return { from.x, from.y, from.z }; }

    glm::vec3 toVec3(const std::array<float, 3> &from) { return { from[0], from[1], from[2] }; }

    ox::ToolPointer pointerOver(ImVec2 min, ImVec2 max, float scale)
    {
        constexpr ImGuiMouseButton kPick = imguiButtonOf(Control::Pick);
        constexpr ImGuiMouseButton kLook = imguiButtonOf(Control::Look);
        static_assert(kPick >= 0 && kLook >= 0, "the table binds the pick and the look to mouse buttons");
        const ImGuiIO &io = ImGui::GetIO();
        const bool known = ImGui::IsMousePosValid();
        // Free of windows, popups and a look, whose cursor is hidden.
        const bool free =
          !io.WantCaptureMouse && ImGui::GetCurrentContext()->HoveredWindow == nullptr && !ImGui::IsMouseDown(kLook);
        const float threshold = io.MouseDragThreshold;
        // The dock splitters lie on the scene's edges.
        const float edge = kSplitterThickness * scale;
        const ImRect inside(min.x + edge, min.y + edge, max.x - edge, max.y - edge);
        return ox::ToolPointer{ .known = known,
            .at = { (io.MousePos.x - min.x) / scale, (io.MousePos.y - min.y) / scale },
            .over_scene = known && free && inside.Contains(io.MousePos),
            .pressed = ImGui::IsMouseClicked(kPick),
            .down = ImGui::IsMouseDown(kPick),
            .clicked = ImGui::IsMouseReleased(kPick) && io.MouseDragMaxDistanceSqr[kPick] < threshold * threshold };
    }

    /// A line's colour and width at UI scale 1.
    std::tuple<ImVec4, float> styleOf(ox::ToolLineKind kind)
    {
        switch (kind) {
        case ox::ToolLineKind::AxisX:
            return { studio_palette::kAxisX, 2.0F };
        case ox::ToolLineKind::AxisY:
            return { studio_palette::kAxisY, 2.0F };
        case ox::ToolLineKind::AxisZ:
            return { studio_palette::kAxisZ, 2.0F };
        case ox::ToolLineKind::Hot:
            return { studio_palette::kText, 3.5F };
        case ox::ToolLineKind::Edge:
            break;
        }
        return { studio_palette::kText, 1.0F };
    }

    void draw(const rust::Vec<ox::ToolLine> &lines, ImVec2 min, ImVec2 max, float scale)
    {
        // As the viewport chip: above the scene, below every window.
        ImDrawList *list = ImGui::GetBackgroundDrawList();
        list->PushClipRect(min, max, true);
        for (const ox::ToolLine &line : lines) {
            // The box's: the renderer's outline shows the part instead.
            if (line.kind == ox::ToolLineKind::Edge) { continue; }
            const auto [color, width] = styleOf(line.kind);
            list->AddLine(ImVec2(min.x + scale * line.from[0], min.y + scale * line.from[1]),
              ImVec2(min.x + scale * line.to[0], min.y + scale * line.to[1]),
              ImGui::GetColorU32(color),
              width * scale);
        }
        list->PopClipRect();
    }

}// namespace

struct SceneTools::State
{ rust::Box<ox::SceneTools> tools; };

SceneTools::SceneTools() : state(std::make_unique<State>(ox::new_scene_tools())) {}

SceneTools::~SceneTools() = default;

ToolRequest SceneTools::frame(ImVec2 min,
  ImVec2 max,
  float scale,
  const ToolCamera &camera,
  const std::optional<PickedPart> &picked,
  std::array<float *, 2> positionAndRotation)
{
    const auto [position, rotation] = positionAndRotation;
    const ox::ToolView view{ .eye = toArray(camera.position),
        .forward = toArray(camera.direction),
        .fov_y_deg = camera.fovDegrees,
        .size = { (max.x - min.x) / scale, (max.y - min.y) / scale } };
    ox::ToolPart part{};
    if (picked.has_value()) {
        part = ox::ToolPart{ .picked = true, .part = picked->part, .corners = picked->corners, .pivot = picked->pivot };
    }
    ox::ToolTransform transform{};
    std::copy_n(position, transform.position.size(), transform.position.begin());
    std::copy_n(rotation, transform.rotation_deg.size(), transform.rotation_deg.begin());

    const ox::ToolOutcome outcome = state->tools->frame(view, pointerOver(min, max, scale), part, transform);
    if (outcome.moved) {
        std::ranges::copy(outcome.transform.position, position);
        std::ranges::copy(outcome.transform.rotation_deg, rotation);
    }
    draw(outcome.lines, min, max, scale);
    ToolRequest request{ .pick = std::nullopt, .holdsPointer = outcome.holds_pointer, .moved = outcome.moved };
    if (outcome.picks) {
        request.pick = PickRay{ .origin = toVec3(outcome.ray_origin), .toward = toVec3(outcome.ray_toward) };
    }
    return request;
}

void SceneTools::letGo() { state->tools->let_go(); }

}// namespace Kataglyphis::Frontend
