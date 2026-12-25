module;

#include <GLFW/glfw3.h>
#include <imgui.h>

#include <array>
#include <cstddef>
#include <cstdint>

export module kataglyphis.shared.frontend.key_bindings;

export namespace Kataglyphis::Frontend {

/// What a bound input does.
enum class Control : std::uint8_t {
    MoveForward,
    MoveBack,
    MoveLeft,
    MoveRight,
    TurnLeft,
    TurnRight,
    Look,
    Orbit,
    Pick,
    Zoom,
    Undo,
    Redo,
    Quit,
    ToggleEditor,
    ReloadShaders,
    Screenshot,
};

inline constexpr std::size_t kControlCount = static_cast<std::size_t>(Control::Screenshot) + 1;

/// A modifier does nothing alone: it is held for the key after it, whose control it names.
enum class InputKind : std::uint8_t { Key, MouseButton, Wheel, Modifier };

/// One key, button or the wheel: the keycap the CONTROLS list shows, its GLFW code and what it does.
struct BoundInput
{
    const char *label = nullptr;
    InputKind kind = InputKind::Key;
    /// GLFW_KEY_* or GLFW_MOUSE_BUTTON_*; -1 for the wheel.
    int code = -1;
    Control control = Control::Quit;
};

/// One row of the CONTROLS list: its inputs, unused slots without a label, and what the row says.
struct KeyBinding
{
    std::array<BoundInput, 4> inputs;
    const char *action = nullptr;
};

constexpr BoundInput boundKey(const char *label, int code, Control control)
{ return BoundInput{ .label = label, .kind = InputKind::Key, .code = code, .control = control }; }

constexpr BoundInput boundButton(const char *label, int code, Control control)
{ return BoundInput{ .label = label, .kind = InputKind::MouseButton, .code = code, .control = control }; }

constexpr BoundInput heldCtrl(Control control)
{
    return BoundInput{
        .label = "Ctrl", .kind = InputKind::Modifier, .code = GLFW_KEY_LEFT_CONTROL, .control = control
    };
}

/// The Rust editor's KEY_BINDINGS in its order (BuildIntegrity holds the two together); ESC's words follow ImGui's focus.
inline constexpr std::array kKeyBindings = {
    KeyBinding{ .inputs = { boundKey("W", GLFW_KEY_W, Control::MoveForward),
                  boundKey("A", GLFW_KEY_A, Control::MoveLeft),
                  boundKey("S", GLFW_KEY_S, Control::MoveBack),
                  boundKey("D", GLFW_KEY_D, Control::MoveRight) },
      .action = "Move forward, back and sideways" },
    KeyBinding{
      .inputs = { boundKey("Q", GLFW_KEY_Q, Control::TurnLeft), boundKey("E", GLFW_KEY_E, Control::TurnRight) },
      .action = "Turn left and right" },
    KeyBinding{ .inputs = { boundButton("Right mouse", GLFW_MOUSE_BUTTON_RIGHT, Control::Look) },
      .action = "Hold to look around" },
    KeyBinding{ .inputs = { boundButton("Left drag", GLFW_MOUSE_BUTTON_LEFT, Control::Orbit) },
      .action = "Orbit around the target" },
    KeyBinding{ .inputs = { boundButton("Left click", GLFW_MOUSE_BUTTON_LEFT, Control::Pick) },
      .action = "Pick a part of the model; its handles move and turn the model" },
    KeyBinding{
      .inputs = { BoundInput{ .label = "Wheel", .kind = InputKind::Wheel, .code = -1, .control = Control::Zoom } },
      .action = "Zoom in and out" },
    KeyBinding{ .inputs = { heldCtrl(Control::Undo), boundKey("Z", GLFW_KEY_Z, Control::Undo) },
      .action = "Take the last change back" },
    KeyBinding{ .inputs = { heldCtrl(Control::Redo), boundKey("Y", GLFW_KEY_Y, Control::Redo) },
      .action = "Make that change again" },
    KeyBinding{ .inputs = { boundKey("ESC", GLFW_KEY_ESCAPE, Control::Quit) },
      .action = "Leave the focused panel; pressed again, quit" },
    KeyBinding{ .inputs = { boundKey("F1", GLFW_KEY_F1, Control::ToggleEditor) }, .action = "Show or hide the editor" },
    KeyBinding{ .inputs = { boundKey("F5", GLFW_KEY_F5, Control::ReloadShaders) }, .action = "Reload all shaders" },
    KeyBinding{ .inputs = { boundKey("F12", GLFW_KEY_F12, Control::Screenshot) }, .action = "Save a screenshot" },
};

/// The one input bound to `control`; a control without one reads as an unlabelled input.
constexpr BoundInput inputOf(Control control)
{
    for (const KeyBinding &binding : kKeyBindings) {
        for (const BoundInput &input : binding.inputs) {
            if (input.label != nullptr && input.kind != InputKind::Modifier && input.control == control) {
                return input;
            }
        }
    }
    return {};
}

/// The GLFW key that does `control`, else -1.
constexpr int glfwKeyOf(Control control)
{
    const BoundInput input = inputOf(control);
    return input.kind == InputKind::Key ? input.code : -1;
}

/// The GLFW mouse button that does `control`, else -1.
constexpr int glfwButtonOf(Control control)
{
    const BoundInput input = inputOf(control);
    return input.kind == InputKind::MouseButton ? input.code : -1;
}

/// Whether `control`'s key needs Ctrl held.
constexpr bool needsCtrl(Control control)
{
    for (const KeyBinding &binding : kKeyBindings) {
        if (binding.inputs[0].kind == InputKind::Modifier && binding.inputs[0].control == control) { return true; }
    }
    return false;
}

/// The key ImGui's GLFW backend reports for `control`'s key; a letter without Ctrl is the camera's, not the editor's.
constexpr ImGuiKey imguiKeyOf(Control control)
{
    const int key = glfwKeyOf(control);
    if (key == GLFW_KEY_ESCAPE) { return ImGuiKey_Escape; }
    if (key >= GLFW_KEY_F1 && key <= GLFW_KEY_F24) { return static_cast<ImGuiKey>(ImGuiKey_F1 + (key - GLFW_KEY_F1)); }
    if (key >= GLFW_KEY_A && key <= GLFW_KEY_Z && needsCtrl(control)) {
        return static_cast<ImGuiKey>(ImGuiKey_A + (key - GLFW_KEY_A));
    }
    return ImGuiKey_None;
}

/// The ImGui button for `control`'s mouse button, else -1: ImGui's GLFW backend passes GLFW's index through.
constexpr ImGuiMouseButton imguiButtonOf(Control control)
{
    const int button = glfwButtonOf(control);
    return (button >= 0 && button < ImGuiMouseButton_COUNT) ? button : -1;
}

}// namespace Kataglyphis::Frontend
