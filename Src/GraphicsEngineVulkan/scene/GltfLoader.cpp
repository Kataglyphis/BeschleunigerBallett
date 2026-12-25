module;

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <vulkan/vulkan.hpp>

#include <glm/glm.hpp>

#include "scene/MeshInstances.hpp"
#include "scene/TextureFit.hpp"
#include "shared/util/environment.hpp"
#include "spdlog/spdlog.h"
#include <stb_image.h>

module kataglyphis.vulkan.gltf_loader;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.model;
import kataglyphis.vulkan.model_rig;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.mesh_range;
import kataglyphis.vulkan.model_assembly;
import kataglyphis.vulkan.sampler_builder;
import kataglyphis.vulkan.texture_decode;
import kataglyphis.vulkan.trace_meshes;
import kataglyphis.vulkan.upload_queue;

namespace Kataglyphis {

GltfLoader::GltfLoader() = default;

GltfLoader::GltfLoader(std::shared_ptr<VulkanDevice> in_device,// DEVICE_SINK_OK: moved into member
  vk::CommandPool in_command_pool)
  : device(std::move(in_device)), command_pool(in_command_pool)
{}

GltfLoader::GltfLoader(GltfLoader &&other) noexcept
  : device(std::move(other.device)), command_pool(other.command_pool), upload_queue(other.upload_queue)
{ adoptParsed(std::move(other)); }

GltfLoader &GltfLoader::operator=(GltfLoader &&other) noexcept
{
    if (this == &other) { return *this; }
    device = std::move(other.device);
    command_pool = other.command_pool;
    upload_queue = other.upload_queue;
    adoptParsed(std::move(other));
    return *this;
}

GltfLoadOptions gltfLoadOptionsFromEnvironment()
{
    return GltfLoadOptions{ .mikktspaceTangents =
                              antfrastructure::environment::flag("KATAGLYPHIS_MIKKTSPACE_TANGENTS") };
}

std::shared_ptr<Model> GltfLoader::loadModel(const std::string &modelFile, const GltfLoadOptions &options)
{
    if (!parseCpu(modelFile, options)) {
        spdlog::error("Failed to parse glTF: {}", modelFile);
        return nullptr;
    }
    return uploadParsed();
}

void GltfLoader::adoptParsed(GltfLoader &&other)
{
    bridge = std::move(other.bridge);
    vertices = other.vertices;
    indices = other.indices;
    materials = std::move(other.materials);
    materialIndex = other.materialIndex;
    textures = std::move(other.textures);
    textureSamplerDescs = std::move(other.textureSamplerDescs);
    textureSrgb = std::move(other.textureSrgb);
    meshRanges = std::move(other.meshRanges);
    instances = std::move(other.instances);
    punctualLights = std::move(other.punctualLights);
    sun = other.sun;
    metadata = std::move(other.metadata);
    rig = std::move(other.rig);
    skyOccluders = std::move(other.skyOccluders);
    traceMeshes = std::move(other.traceMeshes);
    textureDecodeThread = other.textureDecodeThread;
    // The moved-from loader reads as unparsed, not as a second view of these arrays.
    other.clearParsed();
}

std::shared_ptr<Model> GltfLoader::uploadParsed()
{
    if (!uploadPreconditionsMet(device, vertices.size(), "GltfLoader")) { return nullptr; }

    std::shared_ptr<Model> model = std::make_shared<Model>(device);

    // Every slot and every mesh buffer through one staging ring; `staged` holds still until the batch has written it.
    std::size_t upload_bytes = 0;
    for (const ParsedTexture &parsed : textures) { upload_bytes += parsed.data.size(); }
    const std::span<const unsigned int> mesh_indices = getIndices();
    const std::span<const unsigned int> mesh_material_indices = getMaterialIndices();
    const std::size_t mesh_count = std::max<std::size_t>(meshRanges.size(), 1);
    upload_bytes += vertices.size_bytes() + mesh_indices.size_bytes() + mesh_material_indices.size_bytes()
                    + materials.size() * sizeof(ObjMaterial);
    // Every upload's start is aligned in the ring: three per mesh, the materials, one per texture, and the rig's.
    std::size_t uploads = textures.size() + 3 * mesh_count + 1;
    if (!instances.empty()) {
        upload_bytes += instances.size() * kInstanceRowsBytes;
        ++uploads;
    }
    if (rig != nullptr) {
        upload_bytes += ModelRig::uploadBytes(*rig);
        uploads += ModelRig::kUploads;
    }
    if (traceMeshes != nullptr) {
        upload_bytes += traceMeshes->uploadBytes();
        uploads += TraceMeshes::kUploads;
    }
    upload_bytes += static_cast<std::size_t>(UploadBatch::kOffsetAlignment) * uploads;
    std::vector<Texture> staged(textures.size());
    std::vector<unsigned char> recorded(textures.size(), 0);
    {
        UploadBatch batch(device, command_pool, upload_bytes, upload_queue);
        for (std::size_t i = 0; i < textures.size(); ++i) {
            const ParsedTexture &parsed = textures[i];
            // levelCount 0 is an image no decoder read.
            recorded[i] = parsed.levelCount > 0
                              && staged[i].createFromLevels(device,
                                command_pool,
                                debug::ObjectName("model texture", i),
                                { parsed.format, parsed.width, parsed.height, parsed.levelCount },
                                parsed.data,
                                textureSrgb[i] != 0,
                                &batch)
                            ? 1
                            : 0;
        }
        // Before the meshes, which view the model's places.
        if (!instances.empty()) { model->setInstances(instances, batch); }
        // One mesh per glTF primitive; all read the model's one material buffer by its original indices.
        addMeshesForRangesInPlace(
          *model, device, command_pool, vertices, mesh_indices, mesh_material_indices, materials, meshRanges, batch);
        if (rig != nullptr) { model->setRig(ModelRig::upload(device, *rig, batch)); }
        if (traceMeshes != nullptr) { model->setTraceMeshes(TraceMeshes::upload(device, *traceMeshes, batch)); }
        std::ignore = batch.finish();
        uploadSubmits = batch.submitCount();
        model->setUploadTicket(batch.ticket());
    }

    // Upload order must match the textureIDs parseCpu assigned.
    std::size_t block_textures = 0;
    for (std::size_t i = 0; i < textures.size(); ++i) {
        const bool created = recorded[i] != 0 && staged[i].hasImageView();
        if (created && textures[i].format != ChainFormat::Rgba8) { ++block_textures; }
        addTextureOrDefault(*model, device, command_pool, created, std::move(staged[i]), textureSamplerDescs[i]);
    }
    if (block_textures > 0) {
        spdlog::info("GltfLoader: {} of {} textures uploaded as stored blocks.", block_textures, textures.size());
    }
    ensureAtLeastOneTexture(*model, device, command_pool);
    model->createDrawTextureSets();

    model->setPunctualLights(punctualLights);
    model->setSun(sun);
    model->setMetadata(metadata);
    model->setSkyOccluders(skyOccluders);
    model->setPicker(picker);
    return model;
}

void GltfLoader::clearParsed()
{
    vertices = {};
    indices = {};
    materials.clear();
    materialIndex = {};
    textures.clear();
    textureSamplerDescs.clear();
    textureSrgb.clear();
    meshRanges.clear();
    instances.clear();
    punctualLights.clear();
    sun.reset();
    metadata = {};
    // Its arrays view the bridge's.
    rig.reset();
    skyOccluders.reset();
    traceMeshes.reset();
    textureDecodeThread = {};
    bridge.reset();
}

void GltfLoader::decodeStbTextures()
{
    textureDecodeThread = std::this_thread::get_id();
    for (std::size_t i = 0; i < textures.size(); ++i) {
        ParsedTexture &parsed = textures[i];
        if (parsed.levelCount > 0 || parsed.encoded.empty()) { continue; }
        int width = 0;
        int height = 0;
        std::uint64_t size = 0;
        std::unique_ptr<unsigned char, decltype(&stbi_image_free)> const base(
          TextureDecode::decodeMemoryRGBA8(parsed.encoded.data(), parsed.encoded.size(), &width, &height, &size),
          stbi_image_free);
        if (!base) {
            spdlog::warn("GltfLoader: texture {} ({} bytes) does not decode; it gets the default texture.",
              i,
              parsed.encoded.size());
            continue;
        }
        // The chain OxidANT builds for every other RGBA8 slot, so the upload blits nothing either.
        const bool srgb = textureSrgb[i] != 0;
        auto chain = std::make_shared<std::vector<unsigned char>>(base.get(), base.get() + size);
        FittedRgba8 level{ static_cast<uint32_t>(width), static_cast<uint32_t>(height), 0, {} };
        const uint32_t level_count = mipLevelCount(level.width, level.height);
        const unsigned char *previous = base.get();
        for (uint32_t step = 1; step < level_count; ++step) {
            level = halveRgba8(previous, level.width, level.height, srgb);
            const std::size_t offset = chain->size();
            chain->insert(chain->end(), level.texels.begin(), level.texels.end());
            previous = chain->data() + offset;
        }
        parsed.width = static_cast<uint32_t>(width);
        parsed.height = static_cast<uint32_t>(height);
        parsed.levelCount = level_count;
        parsed.format = ChainFormat::Rgba8;
        parsed.data = { chain->data(), chain->size() };
        parsed.decoded = std::move(chain);
    }
}

bool GltfLoader::parseCpu(const std::string &modelFile, const GltfLoadOptions &options)
{
    // A reused loader starts empty, and a failed parse leaves it empty.
    clearParsed();
    parseError.clear();
    const bool parsed = parseWithRust(modelFile, options);
    if (!parsed) {
        clearParsed();
        return false;
    }
    decodeStbTextures();
    return true;
}

}// namespace Kataglyphis
