module;
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <span>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "ObjectDescription.hpp"
#include "common/host_device_shared_vars.hpp"
#include "renderer/LevelOfDetail.hpp"
#include "renderer/pushConstants/PushConstantRasterizer.hpp"
#include "scene/MeshInstances.hpp"

module kataglyphis.vulkan.mesh_draw_recorder;

import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.mesh;

namespace Kataglyphis::VulkanRendererInternals {
namespace {

    vk::FrontFace turnedOver(vk::FrontFace face)
    { return face == vk::FrontFace::eClockwise ? vk::FrontFace::eCounterClockwise : vk::FrontFace::eClockwise; }

    // `model_face` is modelFrontFace of the draw's model.
    void pushMeshConstantsAndCulling(vk::CommandBuffer commandBuffer,
      vk::PipelineLayout pipelineLayout,
      vk::ShaderStageFlags pushConstantStages,
      PushConstantRasterizer &pushConstant,
      const MeshDraw &draw,
      vk::FrontFace model_face)
    {
        setDrawConstants(pushConstant, draw);
        commandBuffer.pushConstants(
          pipelineLayout, pushConstantStages, 0, sizeof(PushConstantRasterizer), &pushConstant);
        setMeshCulling(commandBuffer, draw.mesh, draw.mirrored ? turnedOver(model_face) : model_face);
        bindDrawTextures(commandBuffer, pipelineLayout, draw.mesh);
    }

    // A miss draws nothing, but counts among the solid meshes as it always did.
    bool isChosen(MeshChoice choice, const Mesh *mesh)
    {
        const bool glass = mesh != nullptr && mesh->isGlass();
        switch (choice) {
        case MeshChoice::Solid:
            return !glass;
        case MeshChoice::Layered:
            return !glass && mesh != nullptr && mesh->hasLayeredMaterial();
        case MeshChoice::Glass:
            return glass;
        case MeshChoice::All:
            break;
        }
        return true;
    }

    template<typename Predicate> bool anyMeshOf(const Kataglyphis::Scene &scene, Predicate predicate)
    {
        for (uint32_t m = 0; m < scene.getModelCount(); m++) {
            for (uint32_t k = 0; k < scene.getMeshCount(m); k++) {
                const Mesh *mesh = scene.findMesh(m, k);
                if (mesh != nullptr && predicate(*mesh)) { return true; }
            }
        }
        return false;
    }

}// namespace
}// namespace Kataglyphis::VulkanRendererInternals

uint32_t Kataglyphis::VulkanRendererInternals::levelOf(const std::optional<LodView> &lod,
  const Mesh &mesh,
  const glm::mat4 &placed,
  const AABB &worldBounds)
{
    // A box that is none has no distance.
    if (!lod.has_value() || !worldBounds.isValid()) { return 0; }
    return pickLevel(*lod, worldBounds.min, worldBounds.max, placed, mesh.getLevelErrors());
}

void Kataglyphis::VulkanRendererInternals::setDrawConstants(PushConstantRasterizer &pushConstant, const MeshDraw &draw)
{
    pushConstant.model = draw.model;
    pushConstant.objectIndex = draw.objectIndex;
    pushConstant.instanced = draw.instances != 0 ? 1U : 0U;
    pushConstant.instances = draw.instances;
    pushConstant.firstTriangle = draw.slice.firstTriangle;
}

vk::FrontFace Kataglyphis::VulkanRendererInternals::modelFrontFace(const glm::mat4 &modelMatrix)
{
    // A mirroring model matrix reverses the screen-space winding of its front faces (glTF 3.7.4).
    return mirrorsWinding(modelMatrix) ? vk::FrontFace::eClockwise : vk::FrontFace::eCounterClockwise;
}

Kataglyphis::VulkanRendererInternals::MeshCulling Kataglyphis::VulkanRendererInternals::meshCulling(const Mesh *mesh,
  vk::FrontFace modelFace)
{
    // A pose that mirrors the mesh reverses its winding once more.
    return MeshCulling{
        .mode = mesh != nullptr && mesh->drawsBothSides() ? vk::CullModeFlagBits::eNone : vk::CullModeFlagBits::eBack,
        .frontFace = mesh != nullptr && mesh->getWinding() == MeshWinding::Reversed ? turnedOver(modelFace) : modelFace
    };
}

void Kataglyphis::VulkanRendererInternals::setMeshCulling(vk::CommandBuffer commandBuffer, const MeshCulling &culling)
{
    commandBuffer.setCullMode(culling.mode);
    commandBuffer.setFrontFace(culling.frontFace);
}

void Kataglyphis::VulkanRendererInternals::setMeshCulling(vk::CommandBuffer commandBuffer,
  const Mesh *mesh,
  vk::FrontFace modelFace)
{ setMeshCulling(commandBuffer, meshCulling(mesh, modelFace)); }

void Kataglyphis::VulkanRendererInternals::recordMeshDraws(vk::CommandBuffer commandBuffer,
  vk::PipelineLayout pipelineLayout,
  vk::ShaderStageFlags pushConstantStages,
  Mesh &mesh,
  const glm::mat4 &modelMatrix,
  uint32_t objectIndex,
  const std::optional<FrustumPlanes> &cameraFrustum,
  const std::optional<LodView> &lod,
  PushConstantRasterizer &pushConstant,
  MeshDrawStats &stats)
{
    const auto hidden = [&](const AABB &worldBounds, const Mesh * /*mesh*/) {
        return cameraFrustum.has_value() && !isVisible(*cameraFrustum, worldBounds);
    };
    if (hidden(transformAABB(modelMatrix, mesh.getBounds()), &mesh)) { return; }
    const vk::FrontFace front_face = modelFrontFace(modelMatrix);
    recordMeshPlaces(
      commandBuffer,
      &mesh,
      modelMatrix,
      objectIndex,
      hidden,
      [&](const MeshDraw &draw) {
          pushMeshConstantsAndCulling(
            commandBuffer, pipelineLayout, pushConstantStages, pushConstant, draw, front_face);
      },
      lod,
      stats);
}

void Kataglyphis::VulkanRendererInternals::bindDrawTextures(vk::CommandBuffer commandBuffer,
  vk::PipelineLayout pipelineLayout,
  const Mesh *mesh)
{
    if (mesh == nullptr) { return; }
    const vk::DescriptorSet textures = mesh->getDrawTextureSet();
    if (!textures) { return; }
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics,
      pipelineLayout,
      static_cast<uint32_t>(DRAW_TEXTURE_SET),
      1,
      &textures,
      0,
      nullptr);
}

void Kataglyphis::VulkanRendererInternals::setFaceDepthBias(vk::CommandBuffer commandBuffer, bool underWireframe)
{
    commandBuffer.setDepthBiasEnable(underWireframe ? VK_TRUE : VK_FALSE);
    // An edge lies up to half a pixel beside its face: one pixel's depth at any slant, and 16 steps for rounding.
    commandBuffer.setDepthBias(underWireframe ? -16.0F : 0.0F, 0.0F, underWireframe ? -1.0F : 0.0F);
}

Kataglyphis::VulkanRendererInternals::MeshDrawStats Kataglyphis::VulkanRendererInternals::recordSceneMeshDraws(
  vk::CommandBuffer commandBuffer,
  vk::PipelineLayout pipelineLayout,
  vk::ShaderStageFlags pushConstantStages,
  Kataglyphis::Scene *scene,
  const std::optional<FrustumPlanes> &cameraFrustum,
  const std::optional<LodView> &lod,
  PushConstantRasterizer &pushConstant,
  MeshChoice choice)
{
    vk::FrontFace front_face = vk::FrontFace::eCounterClockwise;
    return walkSceneMeshes(
      commandBuffer,
      scene,
      [&](const glm::mat4 &model_matrix) { front_face = modelFrontFace(model_matrix); },
      [&](const AABB &worldBounds, const Mesh *mesh) {
          // BLEND meshes wait for the sorted transparent pass.
          if (mesh != nullptr && mesh->isAlphaBlended()) { return true; }
          if (!isChosen(choice, mesh)) { return true; }
          // isVisible() treats unknown bounds as visible, so only provably hidden meshes are skipped.
          return cameraFrustum.has_value() && !isVisible(*cameraFrustum, worldBounds);
      },
      [&](const MeshDraw &draw) {
          pushMeshConstantsAndCulling(
            commandBuffer, pipelineLayout, pushConstantStages, pushConstant, draw, front_face);
      },
      lod);
}

bool Kataglyphis::VulkanRendererInternals::sceneHasLayeredMesh(Kataglyphis::Scene *scene)
{
    return anyMeshOf(
      *scene, [](const Mesh &mesh) { return !mesh.isAlphaBlended() && !mesh.isGlass() && mesh.hasLayeredMaterial(); });
}

bool Kataglyphis::VulkanRendererInternals::sceneHasGlass(Kataglyphis::Scene *scene)
{
    return anyMeshOf(*scene, [](const Mesh &mesh) { return mesh.isGlass(); });
}

bool Kataglyphis::VulkanRendererInternals::sceneHasBlendedMesh(Kataglyphis::Scene *scene)
{
    return anyMeshOf(*scene, [](const Mesh &mesh) { return mesh.isAlphaBlended(); });
}

void Kataglyphis::VulkanRendererInternals::sortBackToFront(std::vector<BlendDraw> &draws)
{
    std::stable_sort(draws.begin(), draws.end(), [](const BlendDraw &a, const BlendDraw &b) {
        return a.distanceSquared > b.distanceSquared;
    });
}

std::vector<Kataglyphis::VulkanRendererInternals::BlendDraw> Kataglyphis::VulkanRendererInternals::collectBlendDraws(
  Kataglyphis::Scene *scene,
  const std::optional<FrustumPlanes> &cameraFrustum,
  const std::optional<LodView> &lod,
  const glm::vec3 &eye)
{
    std::vector<BlendDraw> draws;
    // The same flat index walkSceneMeshes assigns, culled meshes included.
    uint32_t flat_mesh_index = 0;
    for (uint32_t m = 0; m < scene->getModelCount(); m++) {
        const glm::mat4 model_matrix = scene->getModelMatrix(m);
        for (unsigned int k = 0; k < scene->getMeshCount(m); k++) {
            const uint32_t object_index = flat_mesh_index++;
            const Mesh *mesh = scene->findMesh(m, k);
            if (mesh == nullptr || !mesh->isAlphaBlended()) { continue; }

            const std::span<const glm::mat4> places = mesh->getInstances().places;
            for (std::size_t place = 0; place < std::max<std::size_t>(places.size(), 1); ++place) {
                const glm::mat4 placed = places.empty() ? model_matrix : model_matrix * places[place];
                const AABB worldBounds = transformAABB(placed, mesh->getOwnBounds());
                if (cameraFrustum.has_value() && !isVisible(*cameraFrustum, worldBounds)) { continue; }

                // An empty mesh's inverted box has no centre; its origin stands in.
                const glm::vec3 centre =
                  worldBounds.isValid() ? (worldBounds.min + worldBounds.max) * 0.5F : glm::vec3(placed[3]);
                const glm::vec3 toCentre = centre - eye;
                draws.push_back(BlendDraw{ .modelIndex = m,
                  .meshIndex = k,
                  .objectIndex = object_index,
                  .distanceSquared = glm::dot(toCentre, toCentre),
                  .place = static_cast<uint32_t>(place),
                  .slice = mesh->getSlice(levelOf(lod, *mesh, placed, worldBounds)) });
            }
        }
    }
    sortBackToFront(draws);
    return draws;
}

auto Kataglyphis::VulkanRendererInternals::recordBlendDraws(vk::CommandBuffer commandBuffer,
  vk::PipelineLayout pipelineLayout,
  vk::ShaderStageFlags pushConstantStages,
  Kataglyphis::Scene *scene,
  const std::vector<BlendDraw> &draws,
  PushConstantRasterizer &pushConstant) -> MeshDrawStats
{
    MeshDrawStats stats{ 0, 0, 0, 0 };
    for (const BlendDraw &draw : draws) {
        Mesh *mesh = scene->findMesh(draw.modelIndex, draw.meshIndex);
        if (mesh == nullptr) { continue; }

        const glm::mat4 model_matrix = scene->getModelMatrix(draw.modelIndex);
        const MeshInstances &instances = mesh->getInstances();
        const bool shared = !instances.places.empty();
        pushMeshConstantsAndCulling(commandBuffer,
          pipelineLayout,
          pushConstantStages,
          pushConstant,
          MeshDraw{ .model = model_matrix,
            .objectIndex = draw.objectIndex,
            .mesh = mesh,
            .instances = shared ? instances.rowsFrom(draw.place) : 0,
            .mirrored = shared && draw.place >= instances.kept,
            .slice = draw.slice },
          modelFrontFace(model_matrix));

        const vk::Buffer vertex_buffer = mesh->getVertexBuffer();
        const vk::DeviceSize offset = 0;
        commandBuffer.bindVertexBuffers(0, 1, &vertex_buffer, &offset);
        commandBuffer.bindIndexBuffer(mesh->getIndexBuffer(), 0, vk::IndexType::eUint32);
        commandBuffer.drawIndexed(draw.slice.indexCount, 1, draw.slice.firstIndex, 0, 0);
        ++stats.drawn;
        ++stats.calls;
        stats.triangles += draw.slice.indexCount / 3U;
    }
    return stats;
}
