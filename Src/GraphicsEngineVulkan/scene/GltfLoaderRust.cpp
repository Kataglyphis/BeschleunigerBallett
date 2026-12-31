module;

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <vulkan/vulkan.hpp>

#include <glm/glm.hpp>

#include "scene/MeshInstances.hpp"
#include "scene/ModelEmitters.hpp"
#include "scene/ModelPicker.hpp"
#include "scene/SceneEdits.hpp"
#include "scene/TextureFit.hpp"
#include "scene/animation/RigTypes.hpp"
#include "scene/sky_box/SkyVisibility.hpp"
#include "spdlog/spdlog.h"

#include "oxidant_bridge/gltf.h"
#include "oxidant_bridge/settings.h"

module kataglyphis.vulkan.gltf_loader;

import kataglyphis.shared.util.utf8_path;
import kataglyphis.vulkan.mesh_range;
import kataglyphis.vulkan.model_animator;
import kataglyphis.vulkan.model_rig;
import kataglyphis.vulkan.obj_material;
import kataglyphis.vulkan.oxidant_diagnostics;
import kataglyphis.vulkan.punctual_light;
import kataglyphis.vulkan.sampler_builder;
import kataglyphis.vulkan.trace_meshes;
import kataglyphis.vulkan.vertex;

namespace Kataglyphis {

namespace {
    namespace ox = kataglyphis::oxidant::gltf;

    // The bridge's vertices are read as Vertex in place, so the two layouts must agree field by field.
    static_assert(sizeof(ox::GltfVertex) == sizeof(Vertex));
    static_assert(alignof(ox::GltfVertex) >= alignof(Vertex));
    static_assert(offsetof(ox::GltfVertex, position) == offsetof(Vertex, position));
    static_assert(offsetof(ox::GltfVertex, normal) == offsetof(Vertex, normal));
    static_assert(offsetof(ox::GltfVertex, color) == offsetof(Vertex, color));
    static_assert(offsetof(ox::GltfVertex, uv0) == offsetof(Vertex, texture_coords));
    static_assert(offsetof(ox::GltfVertex, tangent) == offsetof(Vertex, tangent));
    static_assert(offsetof(ox::GltfVertex, uv1) == offsetof(Vertex, texture_coords1));
    static_assert(std::is_same_v<std::uint32_t, unsigned int> && std::is_same_v<std::uint8_t, unsigned char>);

    // So are its unposed vertices and morph deltas, whose C++ types the pose shader's layout is pinned to.
    static_assert(sizeof(ox::RigVertex) == sizeof(RigVertex));
    static_assert(alignof(ox::RigVertex) >= alignof(RigVertex));
    static_assert(offsetof(ox::RigVertex, position) == offsetof(RigVertex, position));
    static_assert(offsetof(ox::RigVertex, normal) == offsetof(RigVertex, normal));
    static_assert(offsetof(ox::RigVertex, tangent) == offsetof(RigVertex, tangent));
    static_assert(offsetof(ox::RigVertex, joints) == offsetof(RigVertex, joints));
    static_assert(offsetof(ox::RigVertex, weights) == offsetof(RigVertex, weights));
    static_assert(sizeof(ox::RigDelta) == sizeof(RigDelta));
    static_assert(alignof(ox::RigDelta) >= alignof(RigDelta));
    static_assert(offsetof(ox::RigDelta, position) == offsetof(RigDelta, position));
    static_assert(offsetof(ox::RigDelta, normal) == offsetof(RigDelta, normal));
    static_assert(offsetof(ox::RigDelta, tangent) == offsetof(RigDelta, tangent));

    // The bridge's tag is read as ChainFormat, so the two enumerations must agree value by value.
    constexpr bool sameTag(ox::GltfTextureFormat tag, ChainFormat format)
    { return static_cast<std::uint8_t>(tag) == static_cast<std::uint8_t>(format); }
    static_assert(sameTag(ox::GltfTextureFormat::Rgba8, ChainFormat::Rgba8));
    static_assert(sameTag(ox::GltfTextureFormat::Bc1, ChainFormat::Bc1));
    static_assert(sameTag(ox::GltfTextureFormat::Bc3, ChainFormat::Bc3));
    static_assert(sameTag(ox::GltfTextureFormat::Bc5, ChainFormat::Bc5));
    static_assert(sameTag(ox::GltfTextureFormat::Bc7, ChainFormat::Bc7));
    static_assert(sameTag(ox::GltfTextureFormat::Etc2Rgba8, ChainFormat::Etc2Rgba8));
    static_assert(sameTag(ox::GltfTextureFormat::Astc4x4, ChainFormat::Astc4x4));

    // Pinned for every glTF material: only an OBJ material's roughness falls back to shininess.
    constexpr float kGltfShininess = 1.0F;

    glm::vec3 toVec3(const std::array<float, 3> &value) { return { value[0], value[1], value[2] }; }

    glm::vec4 toVec4(const std::array<float, 4> &value) { return { value[0], value[1], value[2], value[3] }; }

    SceneMetadata toMetadata(const ox::GltfModel &model)
    {
        SceneMetadata metadata{ .cameras = {},
            .activeCamera = model.active_camera,
            .credit = std::string(model.credit),
            .bounds = SceneBounds{
              .valid = model.bounds.valid, .min = toVec3(model.bounds.min), .max = toVec3(model.bounds.max) } };
        for (const ox::GltfCamera &camera : model.cameras) {
            metadata.cameras.push_back(SceneCamera{ .name = std::string(camera.name),
              .eye = toVec3(camera.eye),
              .forward = toVec3(camera.forward),
              .yfovRadians = camera.yfov_rad });
        }
        return metadata;
    }

    ObjMaterial toObjMaterial(const ox::GltfMaterial &material)
    {
        return ObjMaterial{
            .diffuse = toVec3(material.diffuse),
            .emission = toVec3(material.emission),
            .shininess = kGltfShininess,
            .dissolve = material.dissolve,
            .textureID = material.base_texture,
            .alphaCutoff = material.alpha_cutoff,
            .uv_transform_row0 = toVec3(material.base_uv_row0),
            .uv_transform_row1 = toVec3(material.base_uv_row1),
            .metallic = material.metallic,
            .roughness = material.roughness,
            .emissiveTextureID = material.emissive_texture,
            .normalTextureID = material.normal_texture,
            .normalScale = material.normal_scale,
            .metallicRoughnessTextureID = material.metallic_roughness_texture,
            .normal_uv_transform_row0 = toVec3(material.normal_uv_row0),
            .normal_uv_transform_row1 = toVec3(material.normal_uv_row1),
            .metallic_roughness_uv_transform_row0 = toVec3(material.metallic_roughness_uv_row0),
            .metallic_roughness_uv_transform_row1 = toVec3(material.metallic_roughness_uv_row1),
            .emissive_uv_transform_row0 = toVec3(material.emissive_uv_row0),
            .emissive_uv_transform_row1 = toVec3(material.emissive_uv_row1),
            .unlit = material.unlit ? 1 : 0,
            .alphaTextureID = material.alpha_texture,
            .uv1SlotMask = static_cast<int>(material.uv1_slot_mask),
            .alphaMode = static_cast<int>(material.alpha_mode),
            .occlusionTextureID = material.occlusion_texture,
            .occlusionStrength = material.occlusion_strength,
            .occlusion_uv_transform_row0 = toVec3(material.occlusion_uv_row0),
            .occlusion_uv_transform_row1 = toVec3(material.occlusion_uv_row1),
            .dielectric = toVec4(material.dielectric),
            .lobes = toVec4(material.lobes),
            .sheen = toVec4(material.sheen),
            .glass = toVec4(material.glass),
            .absorption = toVec4(material.absorption),
            .film = toVec4(material.film),
        };
    }

    vk::SamplerAddressMode toAddressMode(std::uint8_t wrap)
    {
        switch (wrap) {
        case 1:
            return vk::SamplerAddressMode::eMirroredRepeat;
        case 2:
            return vk::SamplerAddressMode::eClampToEdge;
        default:
            return vk::SamplerAddressMode::eRepeat;
        }
    }

    GltfSamplerDesc toSamplerDesc(const ox::GltfSampler &sampler)
    {
        GltfSamplerDesc desc{};
        desc.addressModeU = toAddressMode(sampler.wrap_u);
        desc.addressModeV = toAddressMode(sampler.wrap_v);
        desc.magFilter = sampler.mag_nearest ? vk::Filter::eNearest : vk::Filter::eLinear;
        desc.minFilter = sampler.min_nearest ? vk::Filter::eNearest : vk::Filter::eLinear;
        desc.mipmapMode = sampler.mip_nearest ? vk::SamplerMipmapMode::eNearest : vk::SamplerMipmapMode::eLinear;
        desc.mipmaps = sampler.mipmaps;
        return desc;
    }

    // The editor adopts this Sun, so it takes the editor's ranges once, at load, through OxidANT's sanitize.
    PunctualLight toSun(const ox::GltfLight &source)
    {
        namespace settings = kataglyphis::oxidant::settings;
        PunctualLight sun = toPunctualLight(source);
        settings::SceneSettings scene = settings::default_scene_settings();
        // The bridge holds the way towards the Sun; a glTF light points the way it shines.
        scene.sun.direction = { -sun.direction.x, -sun.direction.y, -sun.direction.z };
        scene.sun.color = { sun.color.r, sun.color.g, sun.color.b };
        const settings::SunSettings sane = settings::sanitize(scene).sun;
        sun.direction = -glm::vec3(sane.direction[0], sane.direction[1], sane.direction[2]);
        sun.color = glm::vec3(sane.color[0], sane.color[1], sane.color[2]);
        return sun;
    }

    MeshRange toMeshRange(const ox::GltfMeshRange &range)
    {
        return MeshRange{ range.vertex_base,
            range.vertex_count,
            range.index_start,
            range.index_count,
            range.tri_start,
            range.tri_count,
            range.double_sided,
            range.alpha_blended,
            range.first_instance,
            range.instance_count,
            range.first_level,
            range.level_count };
    }

    MeshLevelRange toMeshLevelRange(const ox::GltfMeshLevel &level)
    {
        return MeshLevelRange{ .vertexBase = level.vertex_base,
            .vertexCount = level.vertex_count,
            .indexStart = level.index_start,
            .indexCount = level.index_count,
            .triStart = level.tri_start,
            .triCount = level.tri_count,
            .error = level.error };
    }

    glm::mat4 toPlace(const ox::GltfInstance &instance)
    {
        glm::mat4 place(1.0F);
        for (glm::length_t row = 0; row < 3; ++row) {
            for (glm::length_t column = 0; column < 4; ++column) {
                place[column][row] = instance.rows[static_cast<std::size_t>((row * 4) + column)];
            }
        }
        return place;
    }

    ParsedRig toParsedRig(const ox::GltfModel &model)
    {
        ParsedRig rig{ .animator = ModelAnimator(*model.animator),
            .clips = {},
            .parts = {},
            .vertices = { reinterpret_cast<const RigVertex *>(model.rig_vertices.data()), model.rig_vertices.size() },
            .deltas = { reinterpret_cast<const RigDelta *>(model.rig_deltas.data()), model.rig_deltas.size() } };
        for (const ox::AnimationClip &clip : model.clips) {
            rig.clips.push_back(AnimationClip{ .name = std::string(clip.name), .durationS = clip.duration_s });
        }
        for (const ox::RigPart &part : model.rig_parts) {
            rig.parts.push_back(RigPart{ .mesh = static_cast<std::uint32_t>(part.range),
              .firstVertex = static_cast<std::uint32_t>(part.first_vertex),
              .firstDelta = static_cast<std::uint32_t>(part.first_delta),
              .firstMatrix = static_cast<std::uint32_t>(part.first_matrix) });
        }
        return rig;
    }

    std::shared_ptr<const ModelEmitters> toEmitters(const ox::GltfModel &model)
    {
        if (model.emitter_cells.empty()) { return nullptr; }
        auto emitters = std::make_shared<ModelEmitters>();
        emitters->cells.assign(model.emitter_cells.begin(), model.emitter_cells.end());
        for (const ox::RangeEmitters &range : model.range_emitters) {
            emitters->meshes.push_back(MeshEmitters{ .head = range.head, .light = range.light });
        }
        return emitters;
    }

    // What GltfLoader::bridge keeps alive, local to this file so the module interface names no bridge type.
    struct BridgeModel
    { ox::GltfModel model; };
}// namespace

std::string modelCredit(const std::filesystem::path &file)
{
    const std::vector<std::uint8_t> path = Shared::utf8PathBytes(file);
    return std::string(ox::model_credit(rust::Slice<const std::uint8_t>(path.data(), path.size())));
}

namespace {
    // Rust's library leaf for a file: its stem, as UTF-8.
    std::vector<std::uint8_t> loadName(const std::filesystem::path &modelPath)
    { return Shared::utf8PathBytes(modelPath.stem()); }

    rust::Slice<const std::uint8_t> bytes(std::span<const std::uint8_t> text) { return { text.data(), text.size() }; }

    std::string progressText(const std::filesystem::path &modelPath, ox::LoadStage stage)
    {
        const std::vector<std::uint8_t> name = loadName(modelPath);
        // Neither stage counts anything, so the fraction is the bridge's unknown.
        return std::string(ox::load_progress_text(bytes(name), stage, -1.0F));
    }
}// namespace

std::string loadParsingText(const std::filesystem::path &modelPath)
{ return progressText(modelPath, ox::LoadStage::Parsing); }

std::string loadUploadingText(const std::filesystem::path &modelPath)
{ return progressText(modelPath, ox::LoadStage::Uploading); }

std::string loadFailedText(const std::filesystem::path &modelPath, std::string_view error)
{
    const std::vector<std::uint8_t> name = loadName(modelPath);
    const std::span<const std::uint8_t> reason(reinterpret_cast<const std::uint8_t *>(error.data()), error.size());
    return std::string(ox::load_failed_text(bytes(name), bytes(reason)));
}

bool GltfLoader::parseWithRust(const std::string &modelFile, const GltfLoadOptions &options)
{
    const std::vector<std::uint8_t> path = Shared::utf8PathBytes(std::filesystem::path(modelFile));
    const BlockSupport &blocks = options.blocks;
    const ox::GltfLoadOptions bridgeOptions{ .mikktspace_tangents = options.mikktspaceTangents,
        .blocks =
          ox::GltfBlockSupport{ .bc = blocks.bc, .etc2 = blocks.etc2, .astc = blocks.astc, .max_side = blocks.maxSide },
        .share_meshes = options.shareMeshes,
        .trace_bvh = options.traceBvh,
        .level_chains = options.levelChains };
    auto parsed = std::make_shared<BridgeModel>(
      BridgeModel{ ox::load_gltf_flat_with(rust::Slice<const std::uint8_t>(path.data(), path.size()), bridgeOptions) });
    logOxidantRecords();
    const ox::GltfModel &model = parsed->model;
    if (!model.ok) {
        parseError = std::string(model.error);
        spdlog::warn("GltfLoader (Rust): {}", parseError);
        return false;
    }

    // Rust's allocation holds implicit-lifetime Vertex objects: no C++ code ever reads it as GltfVertex.
    vertices = { reinterpret_cast<const Vertex *>(model.vertices.data()), model.vertices.size() };
    indices = { model.indices.data(), model.indices.size() };
    materialIndex = { model.material_index.data(), model.material_index.size() };
    for (const ox::GltfMaterial &material : model.materials) { materials.push_back(toObjMaterial(material)); }
    for (const ox::GltfTexture &texture : model.textures) {
        textures.push_back(ParsedTexture{ .width = texture.width,
          .height = texture.height,
          .levelCount = texture.level_count,
          .format = static_cast<ChainFormat>(texture.format),
          .data = { texture.data.data(), texture.data.size() },
          .encoded = { texture.encoded.data(), texture.encoded.size() },
          .decoded = nullptr });
        textureSamplerDescs.push_back(toSamplerDesc(texture.sampler));
        textureSrgb.push_back(texture.srgb ? 1 : 0);
    }
    for (const ox::GltfMeshRange &range : model.mesh_ranges) { meshRanges.push_back(toMeshRange(range)); }
    levels.vertices = { reinterpret_cast<const Vertex *>(model.level_vertices.data()), model.level_vertices.size() };
    levels.indices = { model.level_indices.data(), model.level_indices.size() };
    levels.materialIndex = { model.level_material_index.data(), model.level_material_index.size() };
    for (const ox::GltfMeshLevel &level : model.levels) { levels.ranges.push_back(toMeshLevelRange(level)); }
    for (const ox::GltfInstance &instance : model.instances) { instances.push_back(toPlace(instance)); }
    // A mesh's primitives name one run, which a second sort leaves as it is.
    for (const MeshRange &range : meshRanges) {
        if (range.firstInstance > instances.size() || range.instanceCount > instances.size() - range.firstInstance) {
            parseError = "a mesh names instances the file does not have";
            return false;
        }
        sortByWinding(std::span(instances).subspan(range.firstInstance, range.instanceCount));
    }
    for (const ox::GltfLight &light : model.lights) { punctualLights.push_back(toPunctualLight(light)); }
    if (model.has_sun) { sun = toSun(model.sun); }
    metadata = toMetadata(model);
    if (!model.clips.empty()) { rig = std::make_shared<const ParsedRig>(toParsedRig(model)); }
    skyOccluders = std::make_shared<const SkyOccluders>(parsed->model);
    picker = std::make_shared<const ModelPicker>(parsed->model);
    editable = std::make_shared<const EditableScene>(parsed->model);
    emitters = toEmitters(model);
    if (options.traceBvh) { traceMeshes = std::make_shared<const ParsedTraceMeshes>(parsed->model); }
    bridge = std::move(parsed);
    // The engine draws no empty scene, where Rust's would show nothing.
    if (vertices.empty()) { parseError = "it holds no triangles"; }
    return !vertices.empty();
}

}// namespace Kataglyphis
