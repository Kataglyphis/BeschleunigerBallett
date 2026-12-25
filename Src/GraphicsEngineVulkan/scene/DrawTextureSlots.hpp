#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <span>

#include "common/host_device_shared_vars.hpp"
#include "shared/scene/ObjMaterial.hpp"

namespace Kataglyphis {

// A draw's textures by DRAW_*_BINDING, as slots of its model's own; -1 where its material names none.
using DrawTextureSlots = std::array<int, static_cast<std::size_t>(DRAW_TEXTURE_COUNT)>;

inline auto drawTextureSlots(const ObjMaterial &material) -> DrawTextureSlots
{
    DrawTextureSlots slots{};
    slots[DRAW_BASE_COLOR_BINDING] = material.textureID;
    slots[DRAW_ALPHA_BINDING] = material.alphaTextureID;
    slots[DRAW_NORMAL_BINDING] = material.normalTextureID;
    slots[DRAW_METALLIC_ROUGHNESS_BINDING] = material.metallicRoughnessTextureID;
    slots[DRAW_EMISSIVE_BINDING] = material.emissiveTextureID;
    slots[DRAW_OCCLUSION_BINDING] = material.occlusionTextureID;
    return slots;
}

// A mesh is one draw and brings one set, so it takes its first triangle's material; the loaders cut meshes by material.
inline auto drawTextureSlots(std::span<const unsigned int> materialIndex, std::span<const ObjMaterial> materials)
  -> DrawTextureSlots
{
    if (materialIndex.empty() || materialIndex.front() >= materials.size()) { return drawTextureSlots(ObjMaterial{}); }
    return drawTextureSlots(materials[materialIndex.front()]);
}

inline auto drawsOneMaterial(std::span<const unsigned int> materialIndex) -> bool
{ return std::ranges::adjacent_find(materialIndex, std::ranges::not_equal_to{}) == materialIndex.end(); }

// The model's texture a binding holds: its slot's, or the first one, which no shader samples, where it names none.
constexpr auto boundDrawTexture(int slot, std::size_t textureCount) -> std::size_t
{ return slot >= 0 && static_cast<std::size_t>(slot) < textureCount ? static_cast<std::size_t>(slot) : 0U; }

}// namespace Kataglyphis
