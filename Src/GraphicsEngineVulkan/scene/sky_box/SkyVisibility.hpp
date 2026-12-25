#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include <glm/glm.hpp>

/// \cond
namespace kataglyphis::oxidant::gltf {// Hidden from the API docs, whose labels cannot tell it from Kataglyphis.
struct GltfModel;
}// namespace kataglyphis::oxidant::gltf
/// \endcond

namespace Kataglyphis {

// What hides the sky from places in a parsed model: OxidANT's occluders, which every upload of the parse shares.
class SkyOccluders
{
  public:
    // Takes them out of the parse, so they outlive its arrays.
    explicit SkyOccluders(kataglyphis::oxidant::gltf::GltfModel &parsed);
    ~SkyOccluders();
    SkyOccluders(const SkyOccluders &) = delete;
    SkyOccluders &operator=(const SkyOccluders &) = delete;

  private:
    friend class SkyVisibilityBake;
    struct Held;
    std::unique_ptr<Held> held;
};

// The baked grid as a 3D texture's RGBA8 snorm texels; no texels for a model in which nothing still hides the sky.
struct BakedSkyVisibility
{
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t depth = 0;
    std::vector<int8_t> texels;
};

// OxidANT's bake of how much sky each place in a model sees, on a thread of its own; its end stops it.
class SkyVisibilityBake
{
  public:
    explicit SkyVisibilityBake(const SkyOccluders &occluders);
    ~SkyVisibilityBake();
    SkyVisibilityBake(const SkyVisibilityBake &) = delete;
    SkyVisibilityBake &operator=(const SkyVisibilityBake &) = delete;

    // Empty while it runs, then once the grid.
    std::optional<BakedSkyVisibility> poll();
    // The next poll hands the grid over once more, to a renderer on another device; nothing is baked again.
    void handOverAgain();
    // sky_visibility.slang's SkyVisibilityGrid for the model `root` places; all zero, no grid, before it is baked.
    std::array<glm::vec4, 4> gridRows(const glm::mat4 &root) const;

  private:
    struct State;
    std::unique_ptr<State> state;
};

}// namespace Kataglyphis
