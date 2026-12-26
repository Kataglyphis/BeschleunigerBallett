module;
#include <memory>

#include "spdlog/spdlog.h"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <glm/ext/matrix_float4x4.hpp>
#include <glm/matrix.hpp>
#include <span>
#include <vulkan/vulkan.hpp>

#include "renderer/accelerationStructures/BlasGeometryLimits.hpp"
#include "scene/DrawTextureSlots.hpp"
#include "scene/MeshInstances.hpp"
#include "vulkan_base/PhysicalDeviceChoices.hpp"

module kataglyphis.vulkan.mesh;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.obj_material;
import kataglyphis.vulkan.buffer_manager;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.mesh_range;
import kataglyphis.vulkan.vertex;
import kataglyphis.vulkan.texture;

using namespace Kataglyphis;

namespace {
// Copies `part` to `out` and returns where the next one goes.
std::byte *append(std::byte *out, std::span<const std::byte> part)
{
    // memcpy takes no null, not even for no bytes.
    if (!part.empty()) { std::memcpy(out, part.data(), part.size()); }
    return out + part.size();
}
}// namespace

Mesh::Mesh() = default;

void Mesh::cleanUp()
{
    vulkanBufferManager.cleanUp();
    vertexBuffer.cleanUp();
    indexBuffer.cleanUp();
    materialIdsBuffer.cleanUp();
}

Mesh::Mesh(const std::shared_ptr<VulkanDevice> &in_device,
  vk::CommandPool transfer_command_pool,
  std::span<const Vertex> vertices,
  std::span<const uint32_t> indices,
  std::span<const unsigned int> materialIndex,
  std::span<const ObjMaterial> materials,
  vk::DeviceAddress materialsStart,
  uint32_t firstVertex,
  UploadBatch *batch,
  std::size_t index,
  std::span<const MeshLevel> levels)
  : vertex_count(static_cast<uint32_t>(vertices.size())), index_count(static_cast<uint32_t>(indices.size())),
    stored_vertex_count(vertex_count), stored_index_count(index_count), device(in_device), uploadBatch(batch)
{
    auto first_triangle = static_cast<uint32_t>(materialIndex.size());
    for (const MeshLevel &level : levels) {
        level_slices.push_back(MeshSlice{ .firstIndex = stored_index_count,
          .indexCount = static_cast<uint32_t>(level.indices.size),
          .firstTriangle = first_triangle });
        level_errors.push_back(level.error);
        stored_vertex_count += static_cast<uint32_t>(level.vertices.size());
        stored_index_count += static_cast<uint32_t>(level.indices.size);
        first_triangle += static_cast<uint32_t>(level.materialIndex.size);
    }

    // Computed here, the last point the positions are on the CPU; an empty mesh keeps invalid bounds (visible).
    if (!vertices.empty()) {
        glm::vec3 minimum = vertices.front().get_position();
        glm::vec3 maximum = minimum;
        for (const Vertex &vertex : vertices) {
            minimum = glm::min(minimum, vertex.get_position());
            maximum = glm::max(maximum, vertex.get_position());
        }
        bounds = AABB{ minimum, maximum };
    }

    has_masked_material = Kataglyphis::anyMaterialCutsOut(materials);
    has_layered_material = anyTriangleHasLayers(materialIndex, materials);
    has_glass_material = anyTriangleIsGlass(materialIndex, materials);
    if (device->materialTextureIndexing() == MaterialTextureIndexing::DrawSet) {
        draw_texture_slots = drawTextureSlots(materialIndex, materials);
        if (!drawsOneMaterial(materialIndex)) {
            spdlog::warn("A mesh holds triangles of several materials; all of them sample the first one's textures.");
        }
    }

    object_description = ObjectDescription{};
    createVertexBuffer(transfer_command_pool, vertices, levels, index);
    createIndexBuffer(transfer_command_pool, indices, firstVertex, levels, index);
    createMaterialIDBuffer(transfer_command_pool, materialIndex, levels, index);

    // Release the shared staging buffer now, not at mesh destruction; a moved mesh must not name the batch.
    vulkanBufferManager.cleanUp();
    uploadBatch = nullptr;

    if (device->supportsBufferDeviceAddress()) {
        vk::BufferDeviceAddressInfo vertex_info{};
        vertex_info.buffer = vertexBuffer.getBuffer();

        vk::BufferDeviceAddressInfo index_info{};
        index_info.buffer = indexBuffer.getBuffer();

        vk::BufferDeviceAddressInfo material_index_info{};
        material_index_info.buffer = materialIdsBuffer.getBuffer();

        object_description.index_address = device->getBufferDeviceAddress(index_info);
        object_description.vertex_address = device->getBufferDeviceAddress(vertex_info);
        object_description.material_index_address = device->getBufferDeviceAddress(material_index_info);
        object_description.material_address = materialsStart;
    }
}

Mesh::~Mesh() = default;

void Mesh::setInstances(const MeshInstances &places)
{
    instances = places;
    object_description.many_places = places.places.size() > 1U ? 1U : 0U;
    own_bounds = bounds;
    if (places.places.empty() || !own_bounds.isValid()) { return; }
    bounds = transformAABB(places.places.front(), own_bounds);
    for (const glm::mat4 &place : places.places.subspan(1)) {
        const AABB box = transformAABB(place, own_bounds);
        bounds = AABB{ glm::min(bounds.min, box.min), glm::max(bounds.max, box.max) };
    }
}

void Mesh::createVertexBuffer(vk::CommandPool transfer_command_pool,
  std::span<const Vertex> vertices,
  std::span<const MeshLevel> levels,
  std::size_t index)
{
    const auto fill = [&](void *staging) {
        std::byte *out = append(static_cast<std::byte *>(staging), std::as_bytes(vertices));
        for (const MeshLevel &level : levels) { out = append(out, std::as_bytes(level.vertices)); }
    };
    if (!uploadDeviceLocalBuffer(transfer_command_pool,
          vertexBuffer,
          debug::ObjectName("mesh vertices", index),
          // The occlusion culling copies it into the one buffer an indirect call draws from.
          vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eStorageBuffer
            | vk::BufferUsageFlagBits::eTransferSrc,
          vk::DeviceSize{ stored_vertex_count } * sizeof(Vertex),
          fill)) {
        spdlog::error("Mesh::createVertexBuffer: upload failed; vertex buffer left unwritten.");
    }
}

void Mesh::createIndexBuffer(vk::CommandPool transfer_command_pool,
  std::span<const uint32_t> indices,
  uint32_t firstVertex,
  std::span<const MeshLevel> levels,
  std::size_t index)
{
    const auto rebase = [&](void *staging) {
        std::span<uint32_t> out(static_cast<uint32_t *>(staging), stored_index_count);
        rebaseIndices(indices, firstVertex, out);
        // Each level's count from its own first vertex, which lies behind the ones before.
        uint32_t behind_vertices = vertex_count;
        out = out.subspan(indices.size());
        for (const MeshLevel &level : levels) {
            const std::span<const uint32_t> own = level.indices.span();
            for (std::size_t i = 0; i < own.size(); ++i) { out[i] = own[i] + behind_vertices; }
            out = out.subspan(own.size());
            behind_vertices += static_cast<uint32_t>(level.vertices.size());
        }
    };
    if (!uploadDeviceLocalBuffer(transfer_command_pool,
          indexBuffer,
          debug::ObjectName("mesh indices", index),
          // The wireframe reads it back to make its edges.
          vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eStorageBuffer
            | vk::BufferUsageFlagBits::eTransferSrc,
          vk::DeviceSize{ stored_index_count } * sizeof(uint32_t),
          rebase)) {
        spdlog::error("Mesh::createIndexBuffer: upload failed; index buffer left unwritten.");
    }
}

void Mesh::createMaterialIDBuffer(vk::CommandPool transfer_command_pool,
  std::span<const unsigned int> materialIndex,
  std::span<const MeshLevel> levels,
  std::size_t index)
{
    vk::DeviceSize bytes = materialIndex.size_bytes();
    for (const MeshLevel &level : levels) { bytes += level.materialIndex.span().size_bytes(); }
    const auto fill = [&](void *staging) {
        std::byte *out = append(static_cast<std::byte *>(staging), std::as_bytes(materialIndex));
        for (const MeshLevel &level : levels) { out = append(out, std::as_bytes(level.materialIndex.span())); }
    };
    // Read as a storage buffer, never bound as an index buffer.
    if (!uploadDeviceLocalBuffer(transfer_command_pool,
          materialIdsBuffer,
          debug::ObjectName("mesh material ids", index),
          vk::BufferUsageFlagBits::eStorageBuffer,
          bytes,
          fill)) {
        spdlog::error("Mesh::createMaterialIDBuffer: upload failed; material-ID buffer left unwritten.");
    }
}
