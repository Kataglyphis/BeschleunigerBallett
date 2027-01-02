module;
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <span>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "scene/DrawTextureSlots.hpp"
#include "scene/MeshInstances.hpp"

export module kataglyphis.vulkan.mesh;

import kataglyphis.vulkan.mesh_range;
import kataglyphis.vulkan.obj_material;
import kataglyphis.vulkan.object_description;
import kataglyphis.vulkan.vertex;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.buffer_manager;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis {
/// One level of detail as the loader hands it over; `indices` count from the level's own first vertex.
struct MeshLevel
{
    std::span<const Vertex> vertices;
    IndexView indices;
    IndexView materialIndex;
    // How far it strays from the whole mesh, in the units of the mesh's vertices.
    float error = 0.0F;
};

/// What a draw takes of a mesh's buffers: the whole mesh, or one of the levels of detail behind it.
struct MeshSlice
{
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    // Where its triangles start in the mesh's material ids: SV_PrimitiveID counts from 0 in every draw.
    uint32_t firstTriangle = 0;
};

// this a simple Mesh without mesh generation
class Mesh
{
  public:
    /// `indices` count from vertex `firstVertex` of the array `vertices` was cut from; the upload re-bases them. A
    /// `batch` only records the copies until it is finished. `materialsStart` is where the model holds `materials`.
    /// The buffers' names carry `index`, the mesh's place in its model. `levels` go behind the whole mesh, fine to
    /// coarse, in the same buffers.
    Mesh(const std::shared_ptr<VulkanDevice> &device,
      vk::CommandPool transfer_command_pool,
      std::span<const Vertex> vertices,
      std::span<const uint32_t> indices,
      std::span<const unsigned int> materialIndex,
      std::span<const ObjMaterial> materials,
      vk::DeviceAddress materialsStart,
      uint32_t firstVertex = 0,
      UploadBatch *batch = nullptr,
      std::size_t index = 0,
      std::span<const MeshLevel> levels = {});

    Mesh();
    Mesh(const Mesh &) = delete;
    Mesh &operator=(const Mesh &) = delete;
    Mesh(Mesh &&other) noexcept = default;
    Mesh &operator=(Mesh &&other) noexcept = default;

    void cleanUp();

    ObjectDescription &getObjectDescription() { return object_description; };
    /// The whole mesh's, which start each buffer: what the shadows, the tracers and the pose pass read.
    uint32_t getVertexCount() const { return vertex_count; };
    uint32_t getIndexCount() const { return index_count; };
    /// With the levels of detail behind them.
    uint32_t getStoredVertexCount() const { return stored_vertex_count; }
    uint32_t getStoredIndexCount() const { return stored_index_count; }
    /// How far each level strays from the whole mesh, fine to coarse; empty without levels.
    std::span<const float> getLevelErrors() const { return level_errors; }
    /// Level 0 is the whole mesh; each other one more than its place in getLevelErrors().
    MeshSlice getSlice(uint32_t level) const
    {
        if (level == 0 || level > level_slices.size()) { return MeshSlice{ .indexCount = index_count }; }
        return level_slices[level - 1];
    }
    vk::Buffer &getVertexBuffer() { return vertexBuffer.getBuffer(); };
    vk::Buffer &getIndexBuffer() { return indexBuffer.getBuffer(); };

    /// Bounds in the model's space, computed from the vertex positions at
    /// construction and, for a shared mesh, around all its places. Left invalid (min > max) for an empty mesh, which
    /// Kataglyphis::isVisible deliberately treats as "always visible" rather
    /// than culling something whose size is unknown.
    const AABB &getBounds() const { return bounds; };

    /// The places the mesh is drawn at, which its model holds; its vertices then lie in the mesh's own space.
    void setInstances(const MeshInstances &places);
    const MeshInstances &getInstances() const { return instances; }
    /// The box of the vertices as they are stored, which each place moves; getBounds() for a mesh drawn once.
    const AABB &getOwnBounds() const { return instances.places.empty() ? bounds : own_bounds; }

    /// The box a clip's pose gives the mesh, and how the pose winds its front faces.
    void setPose(const AABB &posedBounds, MeshWinding winding)
    {
        bounds = posedBounds;
        object_description.winding = static_cast<uint32_t>(winding);
    }
    MeshWinding getWinding() const { return static_cast<MeshWinding>(object_description.winding); }

    /// Whether the raster passes draw its back faces too: glTF asks for it, or the winding does not tell them.
    bool drawsBothSides() const { return isDoubleSided() || getWinding() == MeshWinding::Unsure; }

    /// glTF `material.doubleSided`: when true this mesh must render both faces
    /// (the raster pass sets a dynamic cull mode of NONE per draw). Default
    /// false = back-face culled, matching every OBJ mesh and single-sided glTF.
    /// Set after construction by the loader, so the Mesh constructor is unchanged.
    void setDoubleSided(bool value) { object_description.double_sided = value ? 1U : 0U; };
    bool isDoubleSided() const { return object_description.double_sided != 0U; };

    /// glTF `alphaMode` BLEND: the raster passes skip this mesh and composite it
    /// afterwards, sorted back to front; a traced ray may pass it. Set by the
    /// loader like setDoubleSided, from the primitive's one material.
    void setAlphaBlended(bool value) { alpha_blended = value; };
    bool isAlphaBlended() const { return alpha_blended; };

    /// Whether any material this mesh references is a glTF MASK material
    /// (ObjMaterial::alphaMode ALPHA_MASK). Derived once in the constructor from
    /// the material vector the constructor already receives - unlike
    /// setDoubleSided this needs no setter, since every loader already hands
    /// the constructor its full materials, so deriving it here can never go
    /// stale the way a loader-set flag could.
    bool hasMaskedMaterial() const { return has_masked_material; };

    /// Whether one of its triangles has a coat or another layer that the G-buffer has no room for; deferred lights it forward.
    bool hasLayeredMaterial() const { return has_layered_material; }

    /// Whether light goes through one of its triangles, so that raster draws it over a picture of what lies behind.
    bool isGlass() const { return has_glass_material && !alpha_blended; }

    /// The textures its material names, as slots of the model's own; filled in only where a draw brings its own set.
    const DrawTextureSlots &getDrawTextureSlots() const { return draw_texture_slots; };
    /// Their set, which the model owns (Model::createDrawTextureSets); null where shaders index an array.
    vk::DescriptorSet getDrawTextureSet() const { return draw_texture_set; };
    void setDrawTextureSet(vk::DescriptorSet set) { draw_texture_set = set; };

    ~Mesh();

  private:
    AABB bounds{ glm::vec3(1.0F), glm::vec3(-1.0F) };
    // Set with the places; see getOwnBounds.
    AABB own_bounds{ glm::vec3(1.0F), glm::vec3(-1.0F) };
    MeshInstances instances;
    VulkanBufferManager vulkanBufferManager;

    static constexpr uint64_t INVALID_ADDR = ~uint64_t(0);
    ObjectDescription object_description{ .vertex_address = INVALID_ADDR,
        .index_address = INVALID_ADDR,
        .material_index_address = INVALID_ADDR,
        .material_address = INVALID_ADDR,
        .texture_offset = 0,
        .winding = static_cast<uint32_t>(MeshWinding::Kept),
        .double_sided = 0,
        .many_places = 0,
        .last_texture = 0,
        .pad0 = 0 };

    VulkanBuffer vertexBuffer;
    VulkanBuffer indexBuffer;
    VulkanBuffer materialIdsBuffer;

    static constexpr uint32_t INVALID_COUNT = ~uint32_t(0);
    uint32_t vertex_count{ INVALID_COUNT };
    uint32_t index_count{ INVALID_COUNT };
    uint32_t stored_vertex_count{ INVALID_COUNT };
    uint32_t stored_index_count{ INVALID_COUNT };
    std::vector<MeshSlice> level_slices;
    std::vector<float> level_errors;

    // glTF alphaMode BLEND; see setAlphaBlended.
    bool alpha_blended{ false };

    // See hasMaskedMaterial().
    bool has_masked_material{ false };

    // See hasLayeredMaterial().
    bool has_layered_material{ false };

    // See isGlass().
    bool has_glass_material{ false };

    DrawTextureSlots draw_texture_slots{};
    vk::DescriptorSet draw_texture_set{};

    std::shared_ptr<VulkanDevice> device{ nullptr };
    // Only during the constructor: the batch the buffers stage through, or none for a submit each.
    UploadBatch *uploadBatch{ nullptr };

    void createVertexBuffer(vk::CommandPool transfer_command_pool,
      std::span<const Vertex> vertices,
      std::span<const MeshLevel> levels,
      std::size_t index);

    void createIndexBuffer(vk::CommandPool transfer_command_pool,
      std::span<const uint32_t> indices,
      uint32_t firstVertex,
      std::span<const MeshLevel> levels,
      std::size_t index);

    void createMaterialIDBuffer(vk::CommandPool transfer_command_pool,
      std::span<const unsigned int> materialIndex,
      std::span<const MeshLevel> levels,
      std::size_t index);

    // Shared body of the three create*Buffer uploads: a device-local buffer,
    // eTransferDst plus the caller's `baseUsage` bit(s), and - when the device
    // supports it - the buffer-device-address / ray-tracing-input usage and the
    // matching allocate flag, so the buffer's address can be fetched afterwards.
    // `fill` writes the `byteCount` bytes into the staging memory.
    template<typename Fill>
    bool uploadDeviceLocalBuffer(vk::CommandPool transfer_command_pool,
      VulkanBuffer &targetBuffer,
      const debug::ObjectName &name,
      vk::BufferUsageFlags baseUsage,
      vk::DeviceSize byteCount,
      Fill &&fill);
};

template<typename Fill>
inline bool Mesh::uploadDeviceLocalBuffer(vk::CommandPool transfer_command_pool,
  VulkanBuffer &targetBuffer,
  const debug::ObjectName &name,
  vk::BufferUsageFlags baseUsage,
  vk::DeviceSize byteCount,
  Fill &&fill)
{
    vk::BufferUsageFlags usage_flags = {};
    usage_flags |= vk::BufferUsageFlagBits::eTransferDst;
    usage_flags |= baseUsage;
    vk::MemoryPropertyFlags const memory_property_flags = vk::MemoryPropertyFlagBits::eDeviceLocal;
    vk::MemoryAllocateFlags memory_allocate_flags = {};

    if (device->supportsBufferDeviceAddress()) {
        usage_flags |= vk::BufferUsageFlagBits::eShaderDeviceAddress;
        if (device->supportsHardwareAcceleratedRRT()) {
            usage_flags |= vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR;
        }
        memory_allocate_flags |= vk::MemoryAllocateFlagBits::eDeviceAddress;
    }

    if (uploadBatch != nullptr) {
        // An empty range still gets a buffer, so its address and binding stay valid.
        targetBuffer.create(device,
          name,
          byteCount == 0 ? vk::DeviceSize{ sizeof(uint32_t) } : byteCount,
          usage_flags,
          memory_property_flags,
          memory_allocate_flags);
        if (byteCount == 0) { return true; }
        const std::span<std::byte> staged = uploadBatch->stageBuffer(targetBuffer.getBuffer(), byteCount);
        if (staged.empty()) { return false; }
        fill(staged.data());
        return true;
    }
    return vulkanBufferManager.createBufferAndUploadOnDevice(device,
      transfer_command_pool,
      targetBuffer,
      name,
      usage_flags,
      memory_property_flags,
      byteCount,
      std::forward<Fill>(fill),
      memory_allocate_flags);
}
}// namespace Kataglyphis
