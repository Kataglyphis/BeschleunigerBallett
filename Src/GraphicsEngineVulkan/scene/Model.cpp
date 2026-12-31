module;
#include <memory>

#include "common/Utilities.hpp"
#include "renderer/MaterialPassBindings.hpp"
#include "renderer/accelerationStructures/TlasInstance.hpp"
#include "scene/DrawTextureSlots.hpp"
#include "scene/MeshInstances.hpp"
#include "scene/SceneEdits.hpp"
#include "vulkan_base/PhysicalDeviceChoices.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <glm/ext/matrix_float4x4.hpp>
#include <optional>
#include <span>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

module kataglyphis.vulkan.model;

import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.obj_material;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.model_rig;
import kataglyphis.vulkan.vertex;
import kataglyphis.vulkan.sampler_builder;
import kataglyphis.vulkan.trace_meshes;
import kataglyphis.vulkan.upload_queue;

using namespace Kataglyphis;

Model::Model() = default;

Model::Model(const std::shared_ptr<VulkanDevice> &in_device) : device(in_device) {}

void Model::cleanUp()
{
    if (device == nullptr) return;
    // A model released before its upload landed would free buffers and images a copy still writes.
    std::exchange(uploadTicket, {}).wait();
    drawTextureSets.cleanUp();
    for (Texture &texture : modelTextures) { texture.cleanUp(); }
    modelTextures.clear();

    for (vk::Sampler owned_sampler : ownedSamplers) { device->getLogicalDevice().destroySampler(owned_sampler); }
    ownedSamplers.clear();
    ownedSamplerKeys.clear();
    modelTextureSamplers.clear();

    for (Mesh &m : meshes) { m.cleanUp(); }
    meshes.clear();
    instanceRows.cleanUp();
    materialsBuffer.cleanUp();
    instances.clear();
    rig.reset();
    traceMeshes.reset();
}

void Model::add_new_mesh(const std::shared_ptr<VulkanDevice> &vulkan_device,
  vk::CommandPool command_pool,
  std::span<const Vertex> vertices,
  std::span<const unsigned int> indices,
  std::span<const unsigned int> materialIndex,
  std::span<const ObjMaterial> materials,
  bool double_sided,
  bool alpha_blended,
  unsigned int firstVertex,
  UploadBatch *batch,
  std::span<const MeshLevel> levels)
{
    // One mesh per glTF primitive or OBJ group.
    meshes.emplace_back(vulkan_device,
      command_pool,
      vertices,
      indices,
      materialIndex,
      materials,
      materialsStart,
      firstVertex,
      batch,
      meshes.size(),
      levels);
    meshes.back().setDoubleSided(double_sided);
    meshes.back().setAlphaBlended(alpha_blended);
}

void Model::setMaterials(std::span<const ObjMaterial> newMaterials, UploadBatch &batch)
{
    drawnMaterials.assign(newMaterials.begin(), newMaterials.end());
    materialsStart = batch.stageStorage(materialsBuffer, "model materials", std::as_bytes(newMaterials)).address;
}

EditChange Model::edit(const SceneEdits &wanted)
{
    EditChange change;
    if (editable == nullptr || wanted == edits) { return change; }
    for (const std::size_t material : wanted.changedMaterials(edits)) {
        if (material >= drawnMaterials.size()) { continue; }
        wanted.applyTo(drawnMaterials[material], *editable, material);
        if (!std::ranges::contains(editedMaterials, material)) { editedMaterials.push_back(material); }
        change.materials = true;
    }
    change.lights = !wanted.sameLights(edits);
    edits = wanted;
    if (change.lights) { showLights(); }
    return change;
}

void Model::recordMaterialEdits(vk::CommandBuffer commandBuffer) const
{
    for (const std::size_t material : editedMaterials) {
        commandBuffer.updateBuffer(
          materialsBuffer.getBuffer(), material * sizeof(ObjMaterial), sizeof(ObjMaterial), &drawnMaterials[material]);
    }
}

void Model::showLights()
{
    punctualLights = fileLights;
    if (editable == nullptr) { return; }
    for (std::size_t light = 0; light < punctualLights.size(); ++light) {
        const LightNumbers now = edits.lightNumbers(*editable, light);
        if (!now.edited) { continue; }
        PunctualLight &shown = punctualLights[light];
        shown.color = now.color;
        shown.intensity = now.intensity;
        shown.range = now.range;
        shown.cosInner = now.cosInner;
        shown.cosOuter = now.cosOuter;
    }
}

void Model::setInstances(std::vector<glm::mat4> places, UploadBatch &batch)
{
    instances = std::move(places);
    std::vector<vk::TransformMatrixKHR> rows;
    rows.reserve(instances.size());
    for (const glm::mat4 &place : instances) { rows.push_back(tlasInstanceTransform(place)); }
    instanceRowsStart = batch.stageStorage(instanceRows, "mesh instances", std::as_bytes(std::span(rows))).address;
}

void Model::placeLastMesh(std::size_t first, std::size_t count)
{
    const std::span<const glm::mat4> places = std::span<const glm::mat4>(instances).subspan(first, count);
    const auto mirrored = std::ranges::find_if(places, mirrorsWinding);
    meshes.back().setInstances(MeshInstances{ .places = places,
      .kept = static_cast<std::size_t>(mirrored - places.begin()),
      .rows = instanceRowsStart + (first * kInstanceRowsBytes) });
}

std::vector<uint32_t> Model::getStillMeshRuns() const
{
    std::vector<uint32_t> runs;
    const std::size_t still = meshes.size() - std::min<std::size_t>(getPosedMeshCount(), meshes.size());
    for (std::size_t mesh = 0; mesh < still; ++mesh) {
        const bool goes_on =
          mesh > 0 && meshes[mesh].getInstances().places.data() == meshes[mesh - 1].getInstances().places.data();
        if (goes_on) {
            ++runs.back();
        } else {
            runs.push_back(1);
        }
    }
    return runs;
}

void Model::set_model(glm::mat4 new_model) { this->model = new_model; }

PoseChange Model::pose(const AnimationClock &clock)
{
    if (rig == nullptr) { return {}; }
    const PoseChange change = rig->pose(clock);
    if (change.meshes) {
        const std::vector<RigPart> &parts = rig->getParts();
        const std::vector<MeshPose> &poses = rig->getMeshPoses();
        for (std::size_t i = 0; i < parts.size() && i < poses.size(); ++i) {
            if (Mesh *mesh = getMesh(parts[i].mesh); mesh != nullptr) {
                mesh->setPose(poses[i].bounds, poses[i].winding);
            }
        }
        if (traceMeshes != nullptr) { traceMeshes->poseChanged(); }
    }
    if (change.lights) { setPunctualLights(rig->getAnimator().lights()); }
    return change;
}

void Model::addTexture(Texture &&newTexture, GltfSamplerDesc samplerDesc)
{
    modelTextures.emplace_back(std::move(newTexture));
    addSampler(modelTextures.back(), samplerDesc);
}

void Model::createDrawTextureSets()
{
    if (device == nullptr || device->materialTextureIndexing() != MaterialTextureIndexing::DrawSet) { return; }
    if (meshes.empty() || modelTextures.empty()) { return; }

    drawTextureSets.cleanUp();
    drawTextureSets.addBindings(VulkanRendererInternals::drawTextureBindings());
    if (!drawTextureSets.create(device, "draw textures", getMeshCount())) { return; }
    for (uint32_t mesh = 0; mesh < getMeshCount(); ++mesh) {
        const DrawTextureSlots &slots = meshes[mesh].getDrawTextureSlots();
        for (uint32_t binding = 0; binding < static_cast<uint32_t>(slots.size()); ++binding) {
            const std::size_t texture = boundDrawTexture(slots[binding], modelTextures.size());
            drawTextureSets.writeImage(mesh,
              binding,
              modelTextures[texture].getImageView(),
              vk::ImageLayout::eShaderReadOnlyOptimal,
              modelTextureSamplers[texture]);
        }
        meshes[mesh].setDrawTextureSet(drawTextureSets.sets()[mesh]);
    }
}

Model::~Model() { cleanUp(); }

void Model::addSampler(const Texture &newTexture, const GltfSamplerDesc &samplerDesc)
{
    const SamplerKey key{ newTexture.getMipLevel(), samplerDesc };

    if (std::optional<std::size_t> existing = findSampler(ownedSamplerKeys, key); existing.has_value()) {
        modelTextureSamplers.push_back(ownedSamplers[*existing]);
        return;
    }

    // Not for nearest filtering, whose blocky look the author chose, nor for glTF's mipmap-less min filters.
    const bool aniso = device->supportsSamplerAnisotropy() && anisotropyAllowed(samplerDesc);

    vk::SamplerCreateInfo sampler_create_info = buildSamplerCreateInfo(samplerDesc,
      static_cast<float>(key.mipLevel),
      aniso,
      resolveMaxAnisotropy(aniso, device->maxSamplerAnisotropy()),
      vk::BorderColor::eFloatOpaqueBlack);

    vk::Sampler newSampler =
      vkCheck(device->getLogicalDevice().createSampler(sampler_create_info), "Failed to create texture sampler!");
    debug::nameObject(device->getLogicalDevice(), newSampler, debug::ObjectName("model sampler", ownedSamplers.size()));

    ownedSamplerKeys.push_back(key);
    ownedSamplers.push_back(newSampler);
    modelTextureSamplers.push_back(newSampler);
}