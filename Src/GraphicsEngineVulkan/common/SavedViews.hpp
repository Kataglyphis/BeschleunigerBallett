#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Kataglyphis {

// A scene's saved views and the flight through them, whose files the Rust renderer opens too: OxidANT's views.rs.

// The four ways either renderer draws a scene.
enum class ViewMode : std::uint8_t { Forward, Deferred, RayTraced, PathTraced };

// Camera's own numbers: degrees, and the yaw counted as CameraPose counts it.
struct ViewCamera
{
    std::array<float, 3> eye{};
    float yaw = 0.0F;
    float pitch = 0.0F;
    float fov = 45.0F;
    float nearPlane = 0.1F;
    float farPlane = 100.0F;

    bool operator==(const ViewCamera &) const = default;
};

// A view as its file holds it; a sun or a mode it does not name stays as it is.
struct SavedView
{
    // UTF-8, as its file and ImGui take it.
    std::string name;
    ViewCamera camera;
    // The way towards the sun, as the editor keeps it.
    std::optional<std::array<float, 3>> towardSun;
    std::optional<ViewMode> mode;

    bool operator==(const SavedView &) const = default;
};

struct LoadedView
{
    std::optional<SavedView> view;
    // Why there is none.
    std::string problem;
};

// The view at `file#name`, the file's first without a name; a path, so a name in Windows' code page arrives whole.
auto loadView(const std::filesystem::path &address) -> LoadedView;

// The name a scene goes by in both renderers, UTF-8: the folder and the stem of its model file, empty without one.
auto sceneName(const std::filesystem::path &modelFile) -> std::string;

// The views of the scene on screen, one file a scene. A text it returns is empty when all went well, else why not.
class ViewBook
{
  public:
    // Keeps the views until the program ends.
    ViewBook();
    // Keeps each scene's as `<folder>/<scene>.json`; the first saved view makes the folder.
    explicit ViewBook(const std::filesystem::path &folder);
    ViewBook(const ViewBook &) = delete;
    ViewBook &operator=(const ViewBook &) = delete;
    ViewBook(ViewBook &&) noexcept;
    ViewBook &operator=(ViewBook &&) noexcept;
    ~ViewBook();

    // Takes up the views of the scene that sceneName() calls so; an empty name has no file. Ends the flight.
    auto openScene(std::string_view name) -> std::string;
    [[nodiscard]] auto views() const -> std::vector<SavedView>;
    // Saves what is on screen as another view, under the next free name.
    auto add(const ViewCamera &camera, const std::array<float, 3> &towardSun, ViewMode mode) -> std::string;
    auto remove(std::size_t row) -> std::string;

    // Starts the flight through the views, two at the least, or ends the one there is.
    void toggleFlight(const ViewCamera &camera);
    void endFlight();
    [[nodiscard]] auto isFlying() const -> bool;
    // The camera at `seconds`, to be taken over exactly: the flight ends where `camera` is not what it last returned.
    auto fly(double seconds, const ViewCamera &camera) -> std::optional<ViewCamera>;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

}// namespace Kataglyphis
