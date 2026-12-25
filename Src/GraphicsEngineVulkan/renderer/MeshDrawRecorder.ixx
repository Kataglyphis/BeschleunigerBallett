module;
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "renderer/pushConstants/PushConstantRasterizer.hpp"
#include "scene/MeshInstances.hpp"

export module kataglyphis.vulkan.mesh_draw_recorder;

import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.mesh;

export namespace Kataglyphis::VulkanRendererInternals {

/// Meshes drawn vs considered by one walkSceneMeshes/recordSceneMeshDraws
/// call, for the caller's frame-timing/HUD counters. A shared mesh counts once
/// for each of its places, as its copies would.
struct MeshDrawStats
{
    unsigned int drawn;
    unsigned int considered;
    /// The draws recorded for them.
    unsigned int calls;
};

/// One draw of a walk: a mesh at its model's matrix, or at `count` of its places in a row that wind alike.
struct MeshDraw
{
    glm::mat4 model;
    // The flat object-description index.
    uint32_t objectIndex;
    Mesh *mesh;
    // The first place's rows on the device; 0 for a mesh drawn once.
    vk::DeviceAddress instances = 0;
    uint32_t count = 1;
    // The places turn the mesh's winding over.
    bool mirrored = false;
};

/// The draws of one mesh whose whole box is in sight: `onDraw` runs once, or once per run of visible places.
template<typename CullPredicate, typename OnDraw>
void forEachMeshDraw(Mesh *mesh,
  const glm::mat4 &modelMatrix,
  uint32_t objectIndex,
  CullPredicate &&shouldCull,
  OnDraw &&onDraw)
{
    const std::size_t places = mesh != nullptr ? mesh->getInstances().places.size() : 0;
    if (places == 0) {
        onDraw(MeshDraw{ .model = modelMatrix, .objectIndex = objectIndex, .mesh = mesh });
        return;
    }
    const MeshInstances &instances = mesh->getInstances();
    forEachVisibleRun(
      places,
      instances.kept,
      [&](std::size_t place) {
          return !shouldCull(transformAABB(modelMatrix * instances.places[place], mesh->getOwnBounds()),
            static_cast<const Mesh *>(mesh));
      },
      [&](std::size_t first, std::size_t count) {
          onDraw(MeshDraw{ .model = modelMatrix,
            .objectIndex = objectIndex,
            .mesh = mesh,
            .instances = instances.rowsFrom(first),
            .count = static_cast<uint32_t>(count),
            .mirrored = first >= instances.kept });
      });
}

/// Records those draws from the mesh's own buffers.
template<typename CullPredicate, typename PerMeshSetup>
void recordMeshPlaces(vk::CommandBuffer commandBuffer,
  Mesh *mesh,
  const glm::mat4 &modelMatrix,
  uint32_t objectIndex,
  CullPredicate &&shouldCull,
  PerMeshSetup &&onMesh,
  MeshDrawStats &stats)
{
    bool bound = false;
    forEachMeshDraw(mesh, modelMatrix, objectIndex, shouldCull, [&](const MeshDraw &draw) {
        onMesh(draw);
        if (!bound) {
            const vk::Buffer vertex_buffer = mesh != nullptr ? mesh->getVertexBuffer() : vk::Buffer{};
            const vk::DeviceSize offset = 0;
            commandBuffer.bindVertexBuffers(0, 1, &vertex_buffer, &offset);
            commandBuffer.bindIndexBuffer(
              mesh != nullptr ? mesh->getIndexBuffer() : vk::Buffer{}, 0, vk::IndexType::eUint32);
            bound = true;
        }
        commandBuffer.drawIndexed(mesh != nullptr ? mesh->getIndexCount() : 0, draw.count, 0, 0, 0);
        stats.drawn += draw.count;
        ++stats.calls;
    });
}

/// The per-frame model x mesh draw walk, shared by every pass that iterates
/// `scene`'s flattened meshes: forward/deferred rasterization
/// (`recordSceneMeshDraws` below) and `CascadedShadowMap::recordCommands`.
/// Owns the parts that must not drift between callers - the flat mesh index
/// bookkeeping, the findMesh()+unknownBounds fallback, transformAABB, the
/// considered/drawn counters, and the bind-VB/bind-IB/drawIndexed sequence -
/// while leaving genuine per-caller differences to the two callbacks:
///
/// - `onModel(modelMatrix)` runs once per model, before its meshes. Forward
///   rasterization uses it to tell the model's front face;
///   the shadow pass has nothing model-level to precompute and passes a
///   no-op.
/// - `shouldCull(worldBounds, mesh)` runs once per mesh (after `onModel`, before
///   any draw-related side effect) and returning true skips the mesh.
///   Forward rasterization tests one camera frustum; the shadow pass unions
///   `isVisibleAsShadowCaster` over every cascade.
/// - `onMesh(draw)` runs once per draw: once for a surviving mesh, once per
///   run of visible places for a shared one, whose places are culled one by
///   one after its whole box. It is where each caller pushes its own
///   push-constant type/content (`PushConstantRasterizer` and the dynamic
///   `setCullMode`/`setFrontFace`, vs
///   `ShadowPushConstants` with no cull-mode toggle since the shadow
///   pipeline is built `eCullMode = eNone`).
///
/// `mesh` passed to `shouldCull`'s bounds and to `onMesh` may be null (a
/// findMesh() miss); the shared walk treats a null mesh as an empty draw
/// (unknown bounds, zero-size vertex/index buffers) rather than skipping it,
/// matching the callers' former inline behaviour.
template<typename PerModelSetup, typename CullPredicate, typename PerMeshSetup>
MeshDrawStats walkSceneMeshes(vk::CommandBuffer commandBuffer,
  Kataglyphis::Scene *scene,
  PerModelSetup &&onModel,
  CullPredicate &&shouldCull,
  PerMeshSetup &&onMesh)
{
    MeshDrawStats stats{ 0, 0, 0 };

    // object descriptions are flattened one-per-mesh across all models
    // (Scene::add_model), so objectIndex is the running FLAT mesh index, not
    // the model index. It advances for every mesh - culled ones included -
    // to stay aligned with that buffer.
    uint32_t flat_mesh_index = 0;
    for (uint32_t m = 0; m < scene->getModelCount(); m++) {
        const glm::mat4 model_matrix = scene->getModelMatrix(m);
        onModel(model_matrix);

        for (unsigned int k = 0; k < scene->getMeshCount(m); k++) {
            const uint32_t object_index = flat_mesh_index++;

            // Unreachable with a null mesh: m/k come from getModelCount()/
            // getMeshCount(m), so findMesh() always resolves here. Kept as a
            // fallback rather than an assert so behaviour matches the former
            // per-accessor calls byte-for-byte.
            Mesh *mesh = scene->findMesh(m, k);
            static const AABB unknownBounds{ glm::vec3(1.0F), glm::vec3(-1.0F) };
            const AABB &meshBounds = mesh != nullptr ? mesh->getBounds() : unknownBounds;
            const std::size_t places = mesh != nullptr ? mesh->getInstances().places.size() : 0;
            stats.considered += places == 0 ? 1U : static_cast<unsigned int>(places);

            if (shouldCull(transformAABB(model_matrix, meshBounds), static_cast<const Mesh *>(mesh))) { continue; }
            recordMeshPlaces(commandBuffer, mesh, model_matrix, object_index, shouldCull, onMesh, stats);
        }
    }

    return stats;
}

/// Which of the meshes that are not BLEND recordSceneMeshDraws draws: all, or those deferred lights forward.
enum class MeshChoice : std::uint8_t { All, Layered };

/// The winding a model's front faces have on the screen, before a mesh's places or its pose reverse it.
vk::FrontFace modelFrontFace(const glm::mat4 &modelMatrix);

/// The dynamic state one mesh's draw needs, which an indirect call's draws have to share.
struct MeshCulling
{
    vk::CullModeFlagBits mode = vk::CullModeFlagBits::eBack;
    vk::FrontFace frontFace = vk::FrontFace::eCounterClockwise;
};

MeshCulling meshCulling(const Mesh *mesh, vk::FrontFace modelFace);
void setMeshCulling(vk::CommandBuffer commandBuffer, const MeshCulling &culling);
/// The dynamic cull mode and front face of one mesh's draw.
void setMeshCulling(vk::CommandBuffer commandBuffer, const Mesh *mesh, vk::FrontFace modelFace);

/// What a draw says of itself in `pushConstant`, whose other fields stay.
void setDrawConstants(PushConstantRasterizer &pushConstant, const MeshDraw &draw);

/// Binds the mesh's own textures at DRAW_TEXTURE_SET; nothing where the shaders index an array.
void bindDrawTextures(vk::CommandBuffer commandBuffer, vk::PipelineLayout pipelineLayout, const Mesh *mesh);

/// One mesh's own draws as recordSceneMeshDraws records them, none for a mesh out of sight, added to `stats`' drawn and
/// calls. `objectIndex` is the scene's flat mesh index.
void recordMeshDraws(vk::CommandBuffer commandBuffer,
  vk::PipelineLayout pipelineLayout,
  vk::ShaderStageFlags pushConstantStages,
  Mesh &mesh,
  const glm::mat4 &modelMatrix,
  uint32_t objectIndex,
  const std::optional<FrustumPlanes> &cameraFrustum,
  PushConstantRasterizer &pushConstant,
  MeshDrawStats &stats);

/// The dynamic depth bias of a raster path's opaque faces, after their pipeline is bound: none, or under a wireframe
/// OxidANT's FACES_BACK, which keeps the edges drawn over them in front.
void setFaceDepthBias(vk::CommandBuffer commandBuffer, bool underWireframe);

/// Forward/deferred rasterization's use of walkSceneMeshes: culls against one
/// camera frustum, then pushes `PushConstantRasterizer` and sets the dynamic
/// cull mode and front face per draw. `pipelineLayout` and `pushConstantStages` are the two
/// genuine differences between the callers - forward pushes
/// eVertex|eFragment through pipeline_layout, deferred pushes eAll through
/// geometryPipelineLayout - and must NOT be collapsed to one value.
/// `pushConstant` is taken by reference so the caller's already-seeded fields
/// (set via setPushConstant) survive; the draw's are written per draw. glTF BLEND meshes
/// are skipped: recordBlendDraws composites them afterwards.
MeshDrawStats recordSceneMeshDraws(vk::CommandBuffer commandBuffer,
  vk::PipelineLayout pipelineLayout,
  vk::ShaderStageFlags pushConstantStages,
  Kataglyphis::Scene *scene,
  const std::optional<FrustumPlanes> &cameraFrustum,
  PushConstantRasterizer &pushConstant,
  MeshChoice choice = MeshChoice::All);

/// Whether MeshChoice::Layered would draw anything, wherever the camera looks.
bool sceneHasLayeredMesh(Kataglyphis::Scene *scene);

/// Whether a glTF BLEND mesh is in the scene, wherever the camera looks.
bool sceneHasBlendedMesh(Kataglyphis::Scene *scene);

/// One glTF BLEND mesh the camera sees, or one place of a shared one, keyed for the back-to-front sort.
struct BlendDraw
{
    uint32_t modelIndex;
    uint32_t meshIndex;
    // The flat object-description index, as walkSceneMeshes counts it.
    uint32_t objectIndex;
    // Squared distance from the eye to the centre of the mesh's world bounds, as the Rust renderer sorts.
    float distanceSquared;
    // Which of a shared mesh's places; each is a draw of its own, since others may lie between two of them.
    uint32_t place = 0;
};

/// Farthest first; equal distances keep the scene order, so a frame never flickers between two orders.
void sortBackToFront(std::vector<BlendDraw> &draws);

/// The scene's BLEND meshes the camera frustum keeps, sorted back to front from `eye`.
std::vector<BlendDraw>
  collectBlendDraws(Kataglyphis::Scene *scene, const std::optional<FrustumPlanes> &cameraFrustum, const glm::vec3 &eye);

/// Draws `draws` in order with recordSceneMeshDraws' push constants and dynamic culling; returns the draw count.
/// The caller binds the transparent pipeline: blending on, depth test on, depth writes off.
unsigned int recordBlendDraws(vk::CommandBuffer commandBuffer,
  vk::PipelineLayout pipelineLayout,
  vk::ShaderStageFlags pushConstantStages,
  Kataglyphis::Scene *scene,
  const std::vector<BlendDraw> &draws,
  PushConstantRasterizer &pushConstant);

}// namespace Kataglyphis::VulkanRendererInternals
