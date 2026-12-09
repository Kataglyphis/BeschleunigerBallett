module;
#include <memory>

#include "spdlog/spdlog.h"
#include <cstdint>
#include <cstring>
#include <glm/ext/matrix_float4x4.hpp>
#include <glm/matrix.hpp>
#include <span>
#include <vulkan/vulkan.hpp>

#include "renderer/accelerationStructures/BlasGeometryLimits.hpp"

module kataglyphis.vulkan.mesh;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.obj_material;
import kataglyphis.vulkan.buffer_manager;
import kataglyphis.vulkan.mesh_range;
import kataglyphis.vulkan.vertex;
import kataglyphis.vulkan.texture;

using namespace Kataglyphis;

Mesh::Mesh() = default;

void Mesh::cleanUp()
{
    vulkanBufferManager.cleanUp();
    vertexBuffer.cleanUp();
    indexBuffer.cleanUp();
    materialIdsBuffer.cleanUp();
    materialsBuffer.cleanUp();
}

Mesh::Mesh(const std::shared_ptr<VulkanDevice> &in_device,
  vk::CommandPool transfer_command_pool,
  std::span<const Vertex> vertices,
  std::span<const uint32_t> indices,
  std::span<const unsigned int> materialIndex,
  std::span<const ObjMaterial> materials,
  uint32_t firstVertex,
  UploadBatch *batch,
  uint32_t meshIndex)
  : vertex_count(static_cast<uint32_t>(vertices.size())), index_count(static_cast<uint32_t>(indices.size())),
    device(in_device), uploadBatch(batch)
{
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

    has_masked_material = Kataglyphis::blasGeometryNeedsAnyHit(materials);

    nameIndex = meshIndex;
    object_description = ObjectDescription{};
    createVertexBuffer(transfer_command_pool, vertices);
    createIndexBuffer(transfer_command_pool, indices, firstVertex);
    createMaterialIDBuffer(transfer_command_pool, materialIndex);
    createMaterialBuffer(transfer_command_pool, materials);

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

        vk::BufferDeviceAddressInfo material_info{};
        material_info.buffer = materialsBuffer.getBuffer();

        object_description.index_address = device->getBufferDeviceAddress(index_info);
        object_description.vertex_address = device->getBufferDeviceAddress(vertex_info);
        object_description.material_index_address = device->getBufferDeviceAddress(material_index_info);
        object_description.material_address = device->getBufferDeviceAddress(material_info);
    }
}

Mesh::~Mesh() = default;

void Mesh::createVertexBuffer(vk::CommandPool transfer_command_pool, std::span<const Vertex> vertices)
{
    const std::string name = "mesh vertices " + std::to_string(nameIndex);
    if (!uploadDeviceLocalBuffer(transfer_command_pool,
          vertexBuffer,
          name.c_str(),
          vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eStorageBuffer,
          vertices)) {
        spdlog::error("Mesh::createVertexBuffer: upload failed; vertex buffer left unwritten.");
    }
}

void Mesh::createIndexBuffer(vk::CommandPool transfer_command_pool,
  std::span<const uint32_t> indices,
  uint32_t firstVertex)
{
    const auto rebase = [indices, firstVertex](void *staging) {
        rebaseIndices(indices, firstVertex, std::span(static_cast<uint32_t *>(staging), indices.size()));
    };
    const std::string name = "mesh indices " + std::to_string(nameIndex);
    if (!uploadDeviceLocalBuffer(transfer_command_pool,
          indexBuffer,
          name.c_str(),
          vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eStorageBuffer,
          indices.size_bytes(),
          rebase)) {
        spdlog::error("Mesh::createIndexBuffer: upload failed; index buffer left unwritten.");
    }
}

void Mesh::createMaterialIDBuffer(vk::CommandPool transfer_command_pool, std::span<const unsigned int> materialIndex)
{
    // Read as a storage buffer, never bound as an index buffer.
    const std::string name = "mesh material ids " + std::to_string(nameIndex);
    if (!uploadDeviceLocalBuffer(transfer_command_pool,
          materialIdsBuffer,
          name.c_str(),
          vk::BufferUsageFlagBits::eStorageBuffer,
          materialIndex)) {
        spdlog::error("Mesh::createMaterialIDBuffer: upload failed; material-ID buffer left unwritten.");
    }
}

void Mesh::createMaterialBuffer(vk::CommandPool transfer_command_pool, std::span<const ObjMaterial> materials)
{
    // Read as a storage buffer, never bound as an index buffer.
    const std::string name = "mesh materials " + std::to_string(nameIndex);
    if (!uploadDeviceLocalBuffer(
          transfer_command_pool, materialsBuffer, name.c_str(), vk::BufferUsageFlagBits::eStorageBuffer, materials)) {
        spdlog::error("Mesh::createMaterialBuffer: upload failed; materials buffer left unwritten.");
    }
}
