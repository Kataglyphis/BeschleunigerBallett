#pragma once

#include <optional>

#include "scene/ModelPicker.hpp"

namespace Kataglyphis {

/// The editor's part of a frame, after the camera's input: it aims through `camera`, picks in `scene`, and a handle it
/// drags takes the pointer from `window`'s orbit. A template keeps this header import-free.
template<typename Gui, typename Scene, typename Camera, typename Window>
void renderEditor(Gui &gui, Scene &scene, const Camera &camera, Window &window)
{
    gui.lookThrough(camera.get_camera_position(), camera.get_camera_direction());
    gui.showPicked(scene.pickedPart());
    gui.render();
    if (const std::optional<PickRay> ray = gui.takePick(); ray.has_value()) { scene.pick(*ray); }
    if (gui.holdsPointer()) { window.end_orbit_drag(); }
}

}// namespace Kataglyphis
