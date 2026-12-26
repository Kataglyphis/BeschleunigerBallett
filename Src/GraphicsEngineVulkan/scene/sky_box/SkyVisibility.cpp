// A plain translation unit: bridge headers stay in .cpp files, and SkyVisibility.hpp declares these.
#include "scene/sky_box/SkyVisibility.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <utility>

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "oxidant_bridge/gltf.h"

namespace Kataglyphis {

namespace ox = kataglyphis::oxidant::gltf;

struct SkyOccluders::Held
{ rust::Box<ox::SkyOccluders> occluders; };

SkyOccluders::SkyOccluders(ox::GltfModel &parsed) : held(std::make_unique<Held>(std::move(parsed.occluders))) {}

SkyOccluders::~SkyOccluders() = default;

struct SkyVisibilityBake::State
{
    rust::Box<ox::SkyVisibilityBake> bake;
    // OxidANT gives the grid away; this copy is what a later renderer takes.
    std::optional<BakedSkyVisibility> baked{};
    bool taken = false;
};

SkyVisibilityBake::SkyVisibilityBake(const SkyOccluders &occluders)
  : state(std::make_unique<State>(occluders.held->occluders->bake_sky_visibility()))
{}

SkyVisibilityBake::~SkyVisibilityBake() = default;

std::optional<BakedSkyVisibility> SkyVisibilityBake::poll()
{
    if (state->taken) { return std::nullopt; }
    if (!state->baked.has_value()) {
        const ox::SkyVisibilityBaked baked = state->bake->poll();
        if (!baked.done) { return std::nullopt; }
        state->baked = BakedSkyVisibility{ .width = baked.width,
            .height = baked.height,
            .depth = baked.depth,
            .texels = { baked.texels.begin(), baked.texels.end() } };
    }
    state->taken = true;
    return state->baked;
}

void SkyVisibilityBake::handOverAgain() { state->taken = false; }

std::array<glm::vec4, 4> SkyVisibilityBake::gridRows(const glm::mat4 &root) const
{
    std::array<float, 16> columns{};
    std::copy_n(glm::value_ptr(root), columns.size(), columns.begin());
    const std::array<float, 16> flat = state->bake->grid_rows(columns);
    std::array<glm::vec4, 4> rows{};
    for (std::size_t row = 0; row < rows.size(); ++row) { rows[row] = glm::make_vec4(flat.data() + 4 * row); }
    return rows;
}

}// namespace Kataglyphis
