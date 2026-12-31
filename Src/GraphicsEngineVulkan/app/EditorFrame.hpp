#pragma once

#include <optional>
#include <string>
#include <utility>

#include "scene/ModelPicker.hpp"

namespace Kataglyphis {

/// The editor's part of a frame, after the camera's input: it aims through `camera`, picks in `scene`, and a handle it
/// drags takes the pointer from `window`'s orbit. A template keeps this header import-free.
template<typename Gui, typename Scene, typename Camera, typename Window>
void renderEditor(Gui &gui, Scene &scene, const Camera &camera, Window &window)
{
    gui.lookThrough(camera.get_camera_position(), camera.get_camera_direction(), camera.get_orbit_target());
    gui.showPicked(scene.pickedPart());
    gui.render();
    if (const std::optional<PickRay> ray = gui.takePick(); ray.has_value()) { scene.pick(*ray); }
    if (gui.holdsPointer()) { window.end_orbit_drag(); }
}

/// The start's part of the user's own defaults, after the scene was asked for and every other setting has its start.
template<typename Preferences, typename Settings, typename Gui, typename Renderer>
void startWithPreferences(Preferences &preferences, bool takeUp, Settings &settings, Gui &gui, Renderer &renderer)
{
    auto layout = gui.layout();
    if (std::string problem = preferences.open(takeUp, settings, layout); !problem.empty()) {
        renderer.setErrorNotice(std::move(problem));
    }
    gui.setLayout(layout);
}

/// The frame's part, after the editor's: what the View menu asked for. The status bar says what became of it.
template<typename Preferences, typename Settings, typename Gui, typename Renderer>
void keepPreferences(Preferences &preferences, const Settings &settings, Gui &gui, Renderer &renderer)
{
    const auto request = gui.takePreferencesRequest();
    using Request = decltype(gui.takePreferencesRequest());
    if (request == Request::None) { return; }
    auto answer = request == Request::Save ? preferences.save(settings, gui.layout()) : preferences.forget();
    if (answer.done) {
        renderer.setNotice(std::move(answer.text));
    } else {
        renderer.setErrorNotice(std::move(answer.text));
    }
}

}// namespace Kataglyphis
