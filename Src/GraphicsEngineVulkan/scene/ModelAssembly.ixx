module;

#include <cstddef>
#include <memory>
#include <span>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "spdlog/spdlog.h"

export module kataglyphis.vulkan.model_assembly;

import kataglyphis.vulkan.model;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.mesh_range;
import kataglyphis.vulkan.obj_material;
import kataglyphis.vulkan.vertex;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.sampler_builder;

export namespace Kataglyphis {

/// The upload helpers GltfLoader::uploadParsed builds a Model with, kept apart
/// so BuildIntegrity can hold every texture slot and mesh to them.

/// The two guards both uploadParsed overrides check before touching the
/// device: device-first, then empty-parse, so a device-free loader that also
/// never parsed reports the more actionable error (the device). Programming
/// errors, not runtime conditions - AsyncModelParse only ever hands parsed
/// state to a device-owning loader, so these only fire when that wiring
/// breaks - hence log-and-return-false rather than silence.
bool uploadPreconditionsMet(const std::shared_ptr<VulkanDevice> &device,
  std::size_t vertexCount,
  const char *loaderName)
{
    if (!device) {
        spdlog::error("{}::uploadParsed called on a device-free loader", loaderName);
        return false;
    }
    if (vertexCount == 0) {
        spdlog::error("{}::uploadParsed called before a successful parseCpu", loaderName);
        return false;
    }
    return true;
}

/// Appends `texture` when `created`, otherwise occupies the slot with the
/// default texture instead. Both loaders need this: textureID is a dense
/// index over "one texture per material slot", so skipping a failed load
/// would shift every later texture down one and push the last textureID past
/// the descriptor array. `samplerDesc` carries the glTF sampler this texture
/// was authored with (default-constructed for OBJ, which has no sampler
/// concept, and for a failed load's default stand-in texture).
void addTextureOrDefault(Model &model,
  const std::shared_ptr<VulkanDevice> &device,
  vk::CommandPool pool,
  bool created,
  Texture &&texture,
  GltfSamplerDesc samplerDesc = {})
{
    if (created) {
        model.addTexture(std::move(texture), samplerDesc);
        return;
    }
    Texture defaultTexture;
    if (!defaultTexture.createDefaultTexture(device, pool, "default texture")) {
        spdlog::error("Default texture upload failed; slot will hold an empty texture.");
    }
    model.addTexture(std::move(defaultTexture));
}

/// The `getTextureCount() == 0` fallback both loaders fall back to when their
/// document had no textures at all, so textureID 0 is still a valid index.
void ensureAtLeastOneTexture(Model &model, const std::shared_ptr<VulkanDevice> &device, vk::CommandPool pool)
{
    if (model.getTextureCount() != 0) { return; }
    Texture defaultTexture;
    if (!defaultTexture.createDefaultTexture(device, pool, "default texture")) {
        spdlog::error("Default texture upload failed; slot will hold an empty texture.");
    }
    model.addTexture(std::move(defaultTexture));
}

/// The levels of `range` as views of `levels`, fine to coarse; from the first that does not fit on, none.
std::vector<MeshLevel> meshLevelsOf(const MeshRange &range, const MeshLevelArrays &levels)
{
    std::vector<MeshLevel> own;
    for (std::size_t i = range.firstLevel; i < levels.ranges.size() && i - range.firstLevel < range.levelCount; ++i) {
        const MeshLevelRange &level = levels.ranges[i];
        if (!meshRangeFits(level, levels.vertices.size(), levels.indices.size, levels.materialIndex.size)) { break; }
        own.push_back(MeshLevel{ .vertices = levels.vertices.subspan(level.vertexBase, level.vertexCount),
          .indices = { levels.indices.data + level.indexStart, level.indexCount },
          .materialIndex = { levels.materialIndex.data + level.triStart, level.triCount },
          .error = level.error });
    }
    return own;
}

/// The upload of every format: each range staged from views of the flat arrays, without a copy, through `batch`.
void addMeshesForRangesInPlace(Model &model,
  const std::shared_ptr<VulkanDevice> &device,
  vk::CommandPool pool,
  std::span<const Vertex> vertices,
  std::span<const unsigned int> indices,
  std::span<const unsigned int> materialIndex,
  std::span<const ObjMaterial> materials,
  std::span<const MeshRange> ranges,
  const MeshLevelArrays &levels,
  UploadBatch &batch)
{
    model.setMaterials(materials, batch);
    if (ranges.empty()) {
        model.add_new_mesh(device, pool, vertices, indices, materialIndex, materials, false, false, 0, &batch);
        return;
    }
    for (const MeshRange &range : ranges) {
        if (!meshRangeFits(range, vertices.size(), indices.size(), materialIndex.size())) {
            model.add_new_mesh(device, pool, {}, {}, {}, materials, range.doubleSided, range.alphaBlended, 0, &batch);
            continue;
        }
        model.add_new_mesh(device,
          pool,
          vertices.subspan(range.vertexBase, range.vertexCount),
          indices.subspan(range.indexStart, range.indexCount),
          materialIndex.subspan(range.triStart, range.triCount),
          materials,
          range.doubleSided,
          range.alphaBlended,
          static_cast<unsigned int>(range.vertexBase),
          &batch,
          meshLevelsOf(range, levels));
        if (range.instanceCount > 0) { model.placeLastMesh(range.firstInstance, range.instanceCount); }
    }
}

}// namespace Kataglyphis
