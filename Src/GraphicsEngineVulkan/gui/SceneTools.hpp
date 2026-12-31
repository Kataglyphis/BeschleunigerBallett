#pragma once

#include <array>
#include <memory>
#include <optional>

#include <glm/glm.hpp>
#include <imgui.h>

#include "scene/ModelPicker.hpp"

namespace Kataglyphis::Frontend {

/// How thick the dock splitters on the scene's edges are at UI scale 1.
inline constexpr float kSplitterThickness = 6.0F;

/// The eye the picture is drawn from this frame.
struct ToolCamera
{
    glm::vec3 position{ 0.0F };
    glm::vec3 direction{ 0.0F, 0.0F, -1.0F };
    glm::vec3 target{ 0.0F };
    float fovDegrees = 45.0F;
};

/// What a frame of the tools asks of the editor.
struct ToolRequest
{
    /// Pick what this meets, or nothing.
    std::optional<PickRay> pick;
    /// A handle holds the pointer, so the camera lets go of it.
    bool holdsPointer = false;
    /// `position` and `rotation` changed.
    bool moved = false;
};

/// OxidANT's scene tools in ImGui: a click picks a part of the model, and the handles on it move the whole.
class SceneTools
{
  public:
    SceneTools();
    ~SceneTools();
    SceneTools(const SceneTools &) = delete;
    SceneTools &operator=(const SceneTools &) = delete;

    /// Draws the tools over the scene between `min` and `max` at the UI's `scale`, and acts on the pointer there.
    ToolRequest frame(ImVec2 min,
      ImVec2 max,
      float scale,
      const ToolCamera &camera,
      const std::optional<PickedPart> &picked,
      std::array<float *, 2> positionAndRotation);
    /// Ends a drag, as when the editor is hidden under it.
    void letGo();

  private:
    struct State;
    std::unique_ptr<State> state;
};

}// namespace Kataglyphis::Frontend
