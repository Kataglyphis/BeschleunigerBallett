// The C++ half of a glTF load: the mapping into the engine's types; kataglyphis_assets' tests/flat.rs tests the parser.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "GltfVariant.hpp"
#include "RepoFiles.hpp"
#include "ScopedTempDir.hpp"
#include "scene/TextureFit.hpp"

import kataglyphis.shared.util.utf8_path;
import kataglyphis.vulkan.gltf_loader;
import kataglyphis.vulkan.punctual_light;
import kataglyphis.vulkan.vertex;
import kataglyphis.vulkan.obj_material;
import kataglyphis.vulkan.scene_config;

namespace {

using antfrastructure::temp_files::TempFile;
using Kataglyphis::TestSupport::oxidantGltfFixture;

std::string test_gltf() { return oxidantGltfFixture("cube.glb"); }

std::string test_textured_gltf() { return oxidantGltfFixture("cube_textured.gltf"); }

std::string test_punctual_gltf() { return oxidantGltfFixture("point_light.gltf"); }

std::string test_directional_gltf() { return sceneConfig::resolveModelPath("Models/GltfTest/directional_light.gltf"); }

// Levels from width x height down to 1x1 over the longer side.
uint32_t fullChainLevels(uint32_t width, uint32_t height)
{
    uint32_t levels = 1;
    for (uint32_t side = std::max(width, height); side > 1U; side /= 2U) { ++levels; }
    return levels;
}

// The bytes a packed chain holds: each level halves its sides, never below 1, four bytes a texel or whole blocks.
std::size_t chainBytes(const Kataglyphis::ParsedTexture &texture)
{
    std::size_t bytes = 0;
    for (uint32_t level = 0; level < texture.levelCount; ++level) {
        const std::size_t width = std::max(texture.width >> level, 1U);
        const std::size_t height = std::max(texture.height >> level, 1U);
        bytes += texture.format == Kataglyphis::ChainFormat::Rgba8 ? width * height * 4U
                                                                   : ((width + 3U) / 4U) * ((height + 3U) / 4U) * 16U;
    }
    return bytes;
}

// The first texel of an RGBA8 chain's level `level`, past the levels above it; none past its levels.
std::vector<unsigned char> firstTexelOfLevel(const Kataglyphis::ParsedTexture &texture, uint32_t level)
{
    if (level >= texture.levelCount || level >= 32U) { return {}; }
    std::size_t offset = 0;
    for (uint32_t above = 0; above < level; ++above) {
        offset +=
          static_cast<std::size_t>(std::max(texture.width >> above, 1U)) * std::max(texture.height >> above, 1U) * 4U;
    }
    if (offset + 4U > texture.data.size()) { return {}; }
    return { texture.data.begin() + static_cast<std::ptrdiff_t>(offset),
        texture.data.begin() + static_cast<std::ptrdiff_t>(offset + 4U) };
}

}// namespace

TEST(GltfParseUnit, ParsesACubeWithoutAVulkanDevice)
{
    if (!std::filesystem::exists(test_gltf())) { GTEST_SKIP() << "test glb not present"; }

    Kataglyphis::GltfLoader loader;// no device: this is the CPU-only path
    ASSERT_TRUE(loader.parseCpu(test_gltf()));

    EXPECT_GT(loader.getVertices().size(), 0U);
    EXPECT_GT(loader.getIndices().size(), 0U);
    EXPECT_EQ(loader.getIndices().size() % 3U, 0U) << "indices must form whole triangles";
    EXPECT_GE(loader.getVertices().size(), 8U) << "a cube has at least eight corners";
}

// The loader views the bridge's arrays instead of copying them (about 0.5 GB for the Colosseum), so copies share them.
TEST(GltfParseUnit, LoadersShareTheBridgeArraysInsteadOfCopyingThem)
{
    if (!std::filesystem::exists(test_textured_gltf())) { GTEST_SKIP() << "textured test gltf not present"; }

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(test_textured_gltf()));
    ASSERT_FALSE(loader.getVertices().empty());
    ASSERT_FALSE(loader.getTextures().empty());

    const Kataglyphis::GltfLoader copy = loader;
    EXPECT_EQ(copy.getVertices().data(), loader.getVertices().data());
    EXPECT_EQ(copy.getIndices().data(), loader.getIndices().data());
    EXPECT_EQ(copy.getMaterialIndices().data(), loader.getMaterialIndices().data());
    EXPECT_EQ(copy.getTextures()[0].data.data(), loader.getTextures()[0].data.data());

    // The device-owning uploader takes the worker's parse the same way, and the worker reads as unparsed after.
    const Vertex *parsed_vertices = loader.getVertices().data();
    const glm::vec3 first_position = loader.getVertices()[0].position;
    {
        Kataglyphis::GltfLoader uploader;
        uploader.adoptParsed(std::move(loader));
        EXPECT_EQ(uploader.getVertices().data(), parsed_vertices);
        EXPECT_TRUE(loader.getVertices().empty());
        EXPECT_TRUE(loader.getTextures().empty());
    }
    // ASan reports this read if the uploader freed what the copy still views.
    EXPECT_EQ(copy.getVertices()[0].position, first_position);
}

// A moved-from loader's views would point into the parse its destination now owns, and dangle once that goes.
TEST(GltfParseUnit, AMovedFromLoaderReadsAsUnparsed)
{
    if (!std::filesystem::exists(test_textured_gltf())) { GTEST_SKIP() << "textured test gltf not present"; }

    Kataglyphis::GltfLoader source;
    ASSERT_TRUE(source.parseCpu(test_textured_gltf()));
    ASSERT_FALSE(source.getVertices().empty());
    const glm::vec3 first_position = source.getVertices()[0].position;
    const auto expect_unparsed = [](const Kataglyphis::GltfLoader &loader, const char *how) {
        EXPECT_TRUE(loader.getVertices().empty()) << how;
        EXPECT_TRUE(loader.getIndices().empty()) << how;
        EXPECT_TRUE(loader.getMaterialIndices().empty()) << how;
        EXPECT_TRUE(loader.getMaterials().empty()) << how;
        EXPECT_TRUE(loader.getTextures().empty()) << how;
        EXPECT_TRUE(loader.getMeshRanges().empty()) << how;
    };

    Kataglyphis::GltfLoader assigned;
    {
        Kataglyphis::GltfLoader moved = std::move(source);
        expect_unparsed(source, "after the move constructor");
        ASSERT_FALSE(moved.getVertices().empty());
        EXPECT_EQ(moved.getVertices()[0].position, first_position);
        assigned = std::move(moved);
        expect_unparsed(moved, "after the move assignment");
    }
    ASSERT_FALSE(assigned.getVertices().empty());
    EXPECT_EQ(assigned.getVertices()[0].position, first_position);
}

TEST(GltfParseUnit, AMissingFileFailsInsteadOfCrashing)
{
    Kataglyphis::GltfLoader loader;
    EXPECT_FALSE(loader.parseCpu("this/path/does/not/exist.glb"));
    EXPECT_TRUE(loader.getVertices().empty());
    EXPECT_TRUE(loader.getIndices().empty());
}

TEST(GltfParseUnit, ReadsSamplerWrapAndFilterFromTheDocument)
{
    // getTextureSamplerDescs() is index-parallel with getTextures().
    const char *doc = R"GLTF({
      "asset": { "version": "2.0" },
      "materials": [
        { "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 } } }
      ],
      "textures": [ { "source": 0, "sampler": 0 } ],
      "samplers": [ { "wrapS": 33071, "wrapT": 33071, "magFilter": 9728 } ],
      "images": [
        { "uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAAFklEQVR4nGPQuGPz/47Gif8MIALEAQBX2AoVR8sp2gAAAABJRU5ErkJggg==" }
      ],
      "meshes": [ { "primitives": [ {
        "attributes": { "POSITION": 0 }
      } ] } ],
      "nodes": [ { "mesh": 0 } ],
      "scenes": [ { "nodes": [ 0 ] } ],
      "accessors": [ { "componentType": 5126, "count": 3, "type": "VEC3",
                       "min": [0,0,0], "max": [1,1,0], "bufferView": 0 } ],
      "bufferViews": [ { "buffer": 0, "byteLength": 36 } ],
      "buffers": [ { "byteLength": 36,
        "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA" } ]
    })GLTF";
    const TempFile file("sampler_wrap_filter", ".gltf", doc);

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(file.path().string()));

    ASSERT_EQ(loader.getTextureSamplerDescs().size(), 1U);
    const Kataglyphis::GltfSamplerDesc &desc = loader.getTextureSamplerDescs()[0];
    EXPECT_EQ(desc.addressModeU, vk::SamplerAddressMode::eClampToEdge);
    EXPECT_EQ(desc.addressModeV, vk::SamplerAddressMode::eClampToEdge);
    EXPECT_EQ(desc.magFilter, vk::Filter::eNearest);
    // minFilter was not set by the document - defaults survive untouched.
    EXPECT_EQ(desc.minFilter, vk::Filter::eLinear);
    EXPECT_EQ(desc.mipmapMode, vk::SamplerMipmapMode::eLinear);
}

TEST(GltfParseUnit, MipmaplessMinFiltersReadTheBaseLevelOnly)
{
    // NEAREST (9728) and LINEAR (9729) are glTF's mipmap-less min filters; 9985 (LINEAR_MIPMAP_NEAREST) and none mip.
    const char *doc = R"GLTF({
      "asset": { "version": "2.0" },
      "materials": [
        { "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 } } },
        { "pbrMetallicRoughness": { "baseColorTexture": { "index": 1 } } },
        { "pbrMetallicRoughness": { "baseColorTexture": { "index": 2 } } },
        { "pbrMetallicRoughness": { "baseColorTexture": { "index": 3 } } }
      ],
      "textures": [ { "source": 0, "sampler": 0 }, { "source": 0, "sampler": 1 }, { "source": 0, "sampler": 2 },
                    { "source": 0, "sampler": 3 } ],
      "samplers": [ { "minFilter": 9729 }, { "minFilter": 9728 }, { "minFilter": 9985 }, { "magFilter": 9729 } ],
      "images": [
        { "uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAAFklEQVR4nGPQuGPz/47Gif8MIALEAQBX2AoVR8sp2gAAAABJRU5ErkJggg==" }
      ],
      "meshes": [ { "primitives": [ {
        "attributes": { "POSITION": 0 }
      } ] } ],
      "nodes": [ { "mesh": 0 } ],
      "scenes": [ { "nodes": [ 0 ] } ],
      "accessors": [ { "componentType": 5126, "count": 3, "type": "VEC3",
                       "min": [0,0,0], "max": [1,1,0], "bufferView": 0 } ],
      "bufferViews": [ { "buffer": 0, "byteLength": 36 } ],
      "buffers": [ { "byteLength": 36,
        "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA" } ]
    })GLTF";
    const TempFile file("mipmapless_min_filters", ".gltf", doc);

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(file.path().string()));

    const auto &descs = loader.getTextureSamplerDescs();
    ASSERT_EQ(descs.size(), 4U) << "one slot per (image, sampler)";
    EXPECT_FALSE(descs[0].mipmaps) << "LINEAR minification sampled the mip chain";
    EXPECT_EQ(descs[0].minFilter, vk::Filter::eLinear);
    EXPECT_FALSE(descs[1].mipmaps) << "NEAREST minification sampled the mip chain";
    EXPECT_EQ(descs[1].minFilter, vk::Filter::eNearest);
    EXPECT_TRUE(descs[2].mipmaps);
    EXPECT_EQ(descs[2].mipmapMode, vk::SamplerMipmapMode::eNearest);
    EXPECT_TRUE(descs[3].mipmaps) << "an unset min filter is glTF's trilinear default";
}

TEST(GltfParseUnit, OneImageWithTwoSamplersGetsTwoSlots)
{
    // The dedup key is (image, sampler settings, srgb), so different settings must not collapse onto one slot.
    const char *doc = R"GLTF({
      "asset": { "version": "2.0" },
      "materials": [
        { "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 } } },
        { "pbrMetallicRoughness": { "baseColorTexture": { "index": 1 } } }
      ],
      "textures": [ { "source": 0, "sampler": 0 }, { "source": 0, "sampler": 1 } ],
      "samplers": [
        { "wrapS": 10497, "wrapT": 10497 },
        { "wrapS": 33071, "wrapT": 33071, "magFilter": 9728 }
      ],
      "images": [
        { "uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAAFklEQVR4nGPQuGPz/47Gif8MIALEAQBX2AoVR8sp2gAAAABJRU5ErkJggg==" }
      ],
      "meshes": [ { "primitives": [ {
        "attributes": { "POSITION": 0 }
      } ] } ],
      "nodes": [ { "mesh": 0 } ],
      "scenes": [ { "nodes": [ 0 ] } ],
      "accessors": [ { "componentType": 5126, "count": 3, "type": "VEC3",
                       "min": [0,0,0], "max": [1,1,0], "bufferView": 0 } ],
      "bufferViews": [ { "buffer": 0, "byteLength": 36 } ],
      "buffers": [ { "byteLength": 36,
        "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA" } ]
    })GLTF";
    const TempFile file("two_samplers_one_image", ".gltf", doc);

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(file.path().string()));

    ASSERT_EQ(loader.getTextures().size(), 2U) << "same image, different sampler must still get two slots";
    ASSERT_EQ(loader.getTextureSamplerDescs().size(), 2U);
    ASSERT_EQ(loader.getMaterials().size(), 3U) << "the two declared materials, plus the neutral fallback";
    EXPECT_EQ(loader.getMaterials()[0].textureID, 0);
    EXPECT_EQ(loader.getMaterials()[1].textureID, 1);
    EXPECT_EQ(loader.getTextureSamplerDescs()[0].addressModeU, vk::SamplerAddressMode::eRepeat);
    EXPECT_EQ(loader.getTextureSamplerDescs()[1].addressModeU, vk::SamplerAddressMode::eClampToEdge);
    EXPECT_EQ(loader.getTextureSamplerDescs()[1].magFilter, vk::Filter::eNearest);
}

TEST(GltfParseUnit, GltfShininessIsThePinnedFallbackValue)
{
    // Shininess is pinned for every glTF material, with or without a pbr block, and ignores roughnessFactor.
    const char *doc = R"GLTF({
      "asset": { "version": "2.0" },
      "materials": [
        { "pbrMetallicRoughness": { "baseColorFactor": [1,1,1,1], "roughnessFactor": 0.1 } },
        {}
      ],
      "meshes": [ { "primitives": [
        { "attributes": { "POSITION": 0 }, "material": 0 },
        { "attributes": { "POSITION": 0 }, "material": 1 }
      ] } ],
      "nodes": [ { "mesh": 0 } ],
      "scenes": [ { "nodes": [ 0 ] } ],
      "accessors": [ { "componentType": 5126, "count": 3, "type": "VEC3",
                       "min": [0,0,0], "max": [1,1,0], "bufferView": 0 } ],
      "bufferViews": [ { "buffer": 0, "byteLength": 36 } ],
      "buffers": [ { "byteLength": 36,
        "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA" } ]
    })GLTF";
    const TempFile file("shininess_pinned", ".gltf", doc);

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(file.path().string()));

    ASSERT_GE(loader.getMaterials().size(), 2U);
    const auto &withPbr = loader.getMaterials()[0];
    const auto &withoutPbr = loader.getMaterials()[1];

    EXPECT_NEAR(withPbr.roughness, 0.1F, 1e-5F)
      << "the authored roughnessFactor must still reach ObjMaterial::roughness";
    EXPECT_FLOAT_EQ(withoutPbr.roughness, 1.0F)
      << "the material without pbrMetallicRoughness takes glTF's default roughnessFactor of 1";

    EXPECT_FLOAT_EQ(withPbr.shininess, 1.0F)
      << "shininess must be the pinned fallback value regardless of roughnessFactor";
    EXPECT_FLOAT_EQ(withoutPbr.shininess, 1.0F)
      << "shininess must be the pinned fallback value regardless of roughnessFactor";
}

TEST(GltfParseUnit, MaskCardFixtureLoadsWithCutoutTextureAndCutoff)
{
    // The MASK goldens build on mask_card, so a failing golden must mean the renderer, not a broken fixture.
    const auto path = sceneConfig::resolveModelPath("Models/GltfTest/mask_card.gltf");
    if (!std::filesystem::exists(path)) { GTEST_SKIP() << "mask_card fixture not present"; }

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(path));

    EXPECT_EQ(loader.getVertices().size(), 6U) << "a quad card without NORMAL has a vertex per triangle corner";
    EXPECT_EQ(loader.getIndices().size(), 6U) << "two triangles";

    ASSERT_GT(loader.getMaterials().size(), 0U);
    EXPECT_NEAR(loader.getMaterials()[0].alphaCutoff, 0.5F, 1e-6F)
      << "the fixture's MASK cutoff must reach ObjMaterial";

    ASSERT_EQ(loader.getTextures().size(), 1U) << "the one cut-out base-colour texture";
    const Kataglyphis::ParsedTexture &texture = loader.getTextures()[0];
    EXPECT_TRUE(texture.encoded.empty()) << "OxidANT decodes the PNG; nothing is left for stb";
    ASSERT_GT(texture.levelCount, 0U);
    EXPECT_EQ(texture.levelCount, fullChainLevels(texture.width, texture.height)) << "a full chain";
    EXPECT_EQ(texture.data.size(), chainBytes(texture));
}

// The rows material_layers reads: a coat, its roughness, an anisotropy and its rotation, then the sheen's colour and roughness.
TEST(GltfParseUnit, AMaterialsLayersArriveInTheShadersRows)
{
    const auto layered = Kataglyphis::TestSupport::GltfVariant::create(
      sceneConfig::resolveModelPath("Models/GltfTest/emissive_card.gltf"),
      "kataglyphis_layered.gltf",
      [](nlohmann::json &gltf) {
          nlohmann::json &extensions = gltf["materials"][0]["extensions"];
          extensions["KHR_materials_clearcoat"] = { { "clearcoatFactor", 0.75 }, { "clearcoatRoughnessFactor", 0.25 } };
          extensions["KHR_materials_sheen"] = { { "sheenColorFactor", { 0.25, 0.5, 1.0 } },
              { "sheenRoughnessFactor", 0.375 } };
          extensions["KHR_materials_anisotropy"] = { { "anisotropyStrength", 0.5 }, { "anisotropyRotation", 1.5 } };
          gltf["extensionsUsed"] = { "KHR_materials_clearcoat", "KHR_materials_sheen", "KHR_materials_anisotropy" };
      });
    ASSERT_TRUE(layered.has_value()) << "could not write the layered variant";

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(layered->string()));
    ASSERT_FALSE(loader.getMaterials().empty());
    EXPECT_EQ(loader.getMaterials()[0].lobes, glm::vec4(0.75F, 0.25F, 0.5F, 1.5F));
    EXPECT_EQ(loader.getMaterials()[0].sheen, glm::vec4(0.25F, 0.5F, 1.0F, 0.375F));
    EXPECT_TRUE(anyTriangleHasLayers(loader.getMaterialIndices(), loader.getMaterials()));

    ASSERT_TRUE(loader.parseCpu(sceneConfig::resolveModelPath("Models/GltfTest/emissive_card.gltf")));
    EXPECT_EQ(loader.getMaterials()[0].lobes, glm::vec4(0.0F)) << "no extension, no layer";
    EXPECT_EQ(loader.getMaterials()[0].sheen, glm::vec4(0.0F));
    EXPECT_FALSE(anyTriangleHasLayers(loader.getMaterialIndices(), loader.getMaterials()));
}

// The rows lay_glass and lay_film read: what goes through, the index, a volume or a skin, then its absorption and a film.
TEST(GltfParseUnit, AGlassMaterialArrivesInTheShadersRows)
{
    const auto glass =
      Kataglyphis::TestSupport::GltfVariant::create(sceneConfig::resolveModelPath("Models/GltfTest/emissive_card.gltf"),
        "kataglyphis_glass_rows.gltf",
        [](nlohmann::json &gltf) {
            nlohmann::json &extensions = gltf["materials"][0]["extensions"];
            extensions["KHR_materials_transmission"] = { { "transmissionFactor", 0.75 } };
            extensions["KHR_materials_ior"] = { { "ior", 1.25 } };
            extensions["KHR_materials_volume"] = {
                { "thicknessFactor", 0.5 }, { "attenuationDistance", 2.0 }, { "attenuationColor", { 1.0, 0.5, 0.25 } }
            };
            extensions["KHR_materials_iridescence"] = {
                { "iridescenceFactor", 0.5 }, { "iridescenceIor", 1.75 }, { "iridescenceThicknessMaximum", 300.0 }
            };
            gltf["extensionsUsed"] = {
                "KHR_materials_transmission", "KHR_materials_ior", "KHR_materials_volume", "KHR_materials_iridescence"
            };
        });
    ASSERT_TRUE(glass.has_value()) << "could not write the glass variant";

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(glass->string()));
    ASSERT_FALSE(loader.getMaterials().empty());
    const ObjMaterial &material = loader.getMaterials()[0];
    EXPECT_FLOAT_EQ(material.glass.x, 0.75F);
    EXPECT_FLOAT_EQ(material.glass.y, 1.25F);
    EXPECT_GT(material.glass.z, 0.0F) << "the thickness makes it a body";
    // Beer and Lambert's coefficient of each channel, -ln(colour) / distance.
    EXPECT_NEAR(material.absorption.x, 0.0F, 1.0e-6F);
    EXPECT_NEAR(material.absorption.y, std::log(2.0F) / 2.0F, 1.0e-5F);
    EXPECT_NEAR(material.absorption.z, std::log(4.0F) / 2.0F, 1.0e-5F);
    EXPECT_FLOAT_EQ(material.film.x, 0.5F);
    EXPECT_FLOAT_EQ(material.film.y, 1.75F);
    EXPECT_FLOAT_EQ(material.film.z, 300.0F);
    EXPECT_TRUE(isGlass(material));
    EXPECT_TRUE(anyTriangleIsGlass(loader.getMaterialIndices(), loader.getMaterials()));
    EXPECT_TRUE(anyTriangleHasLayers(loader.getMaterialIndices(), loader.getMaterials()));

    ASSERT_TRUE(loader.parseCpu(sceneConfig::resolveModelPath("Models/GltfTest/emissive_card.gltf")));
    EXPECT_FALSE(isGlass(loader.getMaterials()[0])) << "no extension, no glass";
    EXPECT_FALSE(anyTriangleIsGlass(loader.getMaterialIndices(), loader.getMaterials()));
}

// Deferred draws a mesh with layers twice, so a file's other meshes must not count as such.
TEST(GltfParseUnit, OnlyATrianglesOwnMaterialGivesItLayers)
{
    const ObjMaterial bare{ .lobes = { 0.0F, 0.5F, 0.0F, 2.0F }, .sheen = { 0.0F, 0.0F, 0.0F, 0.5F } };
    EXPECT_FALSE(hasLayers(bare)) << "a roughness or a rotation alone is no layer";
    const std::vector<ObjMaterial> materials{ bare,
        ObjMaterial{ .lobes = { 0.1F, 0.0F, 0.0F, 0.0F } },
        ObjMaterial{ .lobes = { 0.0F, 0.0F, 0.1F, 0.0F } },
        ObjMaterial{ .sheen = { 0.0F, 0.0F, 0.1F, 0.0F } },
        ObjMaterial{ .glass = { 0.1F, 1.5F, 0.0F, 0.0F } },
        ObjMaterial{ .film = { 0.1F, 1.3F, 400.0F, 0.0F } } };
    for (unsigned int layered = 1; layered < materials.size(); ++layered) {
        EXPECT_TRUE(hasLayers(materials[layered])) << "material " << layered;
        EXPECT_TRUE(anyTriangleHasLayers(std::vector<unsigned int>{ 0U, layered }, materials));
    }
    EXPECT_FALSE(anyTriangleHasLayers(std::vector<unsigned int>{ 0U, 0U }, materials)) << "another mesh's coat";
    EXPECT_FALSE(anyTriangleHasLayers(std::vector<unsigned int>{ 7U }, materials)) << "an index past the materials";
}

// The options' block families reach OxidANT: a KTX2 crosses as BC7, else ETC2, else ASTC 4x4 blocks, none as RGBA8.
TEST(GltfParseUnit, ABasisTextureArrivesAsTheBlocksTheOptionsSample)
{
    using Kataglyphis::ChainFormat;
    const std::string path = oxidantGltfFixture("cube_basisu.gltf");
    struct Case
    {
        Kataglyphis::BlockSupport blocks;
        ChainFormat expected;
    };
    const std::vector<Case> cases = {
        { { .bc = true, .etc2 = true, .astc = true, .maxSide = 16384 }, ChainFormat::Bc7 },
        { { .bc = false, .etc2 = true, .astc = true, .maxSide = 16384 }, ChainFormat::Etc2Rgba8 },
        { { .bc = false, .etc2 = false, .astc = true, .maxSide = 16384 }, ChainFormat::Astc4x4 },
        { {}, ChainFormat::Rgba8 },
        // 32, 16, 8 and 4 are past a 2-texel side, and 2x2 is no whole block to start from.
        { { .bc = true, .etc2 = false, .astc = false, .maxSide = 2 }, ChainFormat::Rgba8 },
    };
    for (const Case &test : cases) {
        Kataglyphis::GltfLoader loader;
        ASSERT_TRUE(loader.parseCpu(path, Kataglyphis::GltfLoadOptions{ .blocks = test.blocks }));
        ASSERT_EQ(loader.getTextures().size(), 1U);
        const Kataglyphis::ParsedTexture &texture = loader.getTextures()[0];
        EXPECT_EQ(texture.format, test.expected) << "format " << static_cast<int>(test.expected);
        EXPECT_EQ(texture.levelCount, 6U) << "the KTX2's six levels, as blocks or as RGBA8";
        EXPECT_EQ(texture.data.size(), chainBytes(texture));
        EXPECT_TRUE(texture.encoded.empty());
    }
}

// A 6x6 Basis base is no whole block, so every device gets RGBA8: the file's red, green and blue levels.
TEST(GltfParseUnit, APartialBlockBasisArrivesAsTheFilesLevelsOnEveryDevice)
{
    const std::string path = oxidantGltfFixture("cube_basisu_partial_blocks.gltf");
    const std::vector<Kataglyphis::BlockSupport> devices = {
        {},
        { .bc = true, .etc2 = true, .astc = true, .maxSide = 16384 },
        { .bc = false, .etc2 = true, .astc = false, .maxSide = 16384 },
    };
    const std::vector<std::vector<unsigned char>> levels = {
        { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 0, 255, 255 }
    };
    for (const Kataglyphis::BlockSupport &blocks : devices) {
        Kataglyphis::GltfLoader loader;
        ASSERT_TRUE(loader.parseCpu(path, Kataglyphis::GltfLoadOptions{ .blocks = blocks }));
        ASSERT_EQ(loader.getTextures().size(), 1U);
        const Kataglyphis::ParsedTexture &texture = loader.getTextures()[0];
        EXPECT_EQ(texture.format, Kataglyphis::ChainFormat::Rgba8) << "bc " << blocks.bc << " etc2 " << blocks.etc2;
        ASSERT_EQ(texture.levelCount, 3U) << "6x6, 3x3 and 1x1";
        EXPECT_EQ(texture.data.size(), chainBytes(texture));
        for (uint32_t level = 0; level < texture.levelCount; ++level) {
            EXPECT_EQ(firstTexelOfLevel(texture, level), levels[level]) << "level " << level << " bc " << blocks.bc;
        }
    }
}

// A one-level BC1 KTX2 stays one level of blocks where BC samples, else decodes and halves to 1x1 as glTF asks.
TEST(GltfParseUnit, AOneLevelBcKtx2IsCompletedWhereDecodedAndKeptWhereSampled)
{
    const std::string path = oxidantGltfFixture("cube_ktx2_bc1_one_level.gltf");
    Kataglyphis::GltfLoader decoded;
    ASSERT_TRUE(decoded.parseCpu(path));
    ASSERT_EQ(decoded.getTextures().size(), 1U);
    const Kataglyphis::ParsedTexture &rgba8 = decoded.getTextures()[0];
    EXPECT_EQ(rgba8.format, Kataglyphis::ChainFormat::Rgba8);
    ASSERT_EQ(rgba8.levelCount, fullChainLevels(rgba8.width, rgba8.height)) << "8x8 decoded, the rest halved";
    EXPECT_EQ(rgba8.data.size(), chainBytes(rgba8));
    EXPECT_EQ(firstTexelOfLevel(rgba8, rgba8.levelCount - 1U), firstTexelOfLevel(rgba8, 0)) << "a solid image";

    Kataglyphis::GltfLoader sampled;
    ASSERT_TRUE(sampled.parseCpu(
      path, Kataglyphis::GltfLoadOptions{ .blocks = { .bc = true, .etc2 = false, .astc = false, .maxSide = 16384 } }));
    ASSERT_EQ(sampled.getTextures().size(), 1U);
    const Kataglyphis::ParsedTexture &blocks = sampled.getTextures()[0];
    EXPECT_EQ(blocks.format, Kataglyphis::ChainFormat::Bc1);
    EXPECT_EQ(blocks.levelCount, 1U) << "blocks keep the file's one level";
}

// Once refused: a stored ETC2 or ASTC KTX2 decodes, or crosses as its blocks where the options sample them.
TEST(GltfParseUnit, AStoredEtc2OrAstcKtx2ArrivesDecodedOrAsTheBlocksTheOptionsSample)
{
    using Kataglyphis::ChainFormat;
    struct Case
    {
        const char *name;
        uint32_t vkFormat;
        // The data format descriptor's colour model.
        char colourModel;
        std::vector<unsigned char> block;
        std::size_t blocks;
        // What a device sampling ETC2 and ASTC 4x4 gets.
        ChainFormat sampled;
        std::vector<unsigned char> texel;
    };
    constexpr char kEtc2 = static_cast<char>(161);
    constexpr char kAstc = static_cast<char>(162);
    // Red's 31 of 31 with ETC2's smallest step, +2, on every channel; the punch-through block picks index 2 throughout.
    const std::vector<unsigned char> red = { 0xF8, 0, 0, 0x02, 0, 0, 0, 0 };
    const std::vector<unsigned char> cut_out = { 0xF8, 0, 0, 0, 0xFF, 0xFF, 0, 0 };
    // EAC alpha: base 131, one step of -3.
    const std::vector<unsigned char> half_red = { 131, 0x10, 0, 0, 0, 0, 0, 0, 0xF8, 0, 0, 0x02, 0, 0, 0, 0 };
    // ASTC's void extent: one colour, as four 16-bit components.
    const std::vector<unsigned char> solid = {
        0xFC, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 200, 200, 100, 100, 50, 50, 128, 128
    };
    const std::vector<Case> cases = {
        { "ETC2 RGB8", 148, kEtc2, red, 4, ChainFormat::Rgba8, { 255, 2, 2, 255 } },
        { "ETC2 RGB8A1", 150, kEtc2, cut_out, 4, ChainFormat::Rgba8, { 0, 0, 0, 0 } },
        { "ETC2 RGBA8", 152, kEtc2, half_red, 4, ChainFormat::Etc2Rgba8, { 255, 2, 2, 128 } },
        { "ASTC 4x4", 158, kAstc, solid, 4, ChainFormat::Astc4x4, { 200, 100, 50, 128 } },
        { "ASTC 8x8", 172, kAstc, solid, 1, ChainFormat::Rgba8, { 200, 100, 50, 128 } },
    };

    // OxidANT's 8x8 BC1 file with another format and other blocks: header, level index, descriptor, level.
    const std::filesystem::path fixture = oxidantGltfFixture("cube_ktx2_bc1_one_level.gltf");
    const std::string bc1 =
      Kataglyphis::TestSupport::readFileText(fixture.parent_path() / "red_bc1.ktx2").value_or(std::string{});
    constexpr std::size_t kLevelOffset = 0x98;
    ASSERT_EQ(bc1.size(), kLevelOffset + 32U) << "the fixture changed its layout";
    const Kataglyphis::TestSupport::ScopedTempDir dir("stored-ktx2");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path gltf = dir.path() / "cube.gltf";
    std::error_code error;
    ASSERT_TRUE(std::filesystem::copy_file(fixture, gltf, error)) << error.message();

    for (const Case &test : cases) {
        const std::size_t level_bytes = test.block.size() * test.blocks;
        std::string ktx2 = bc1.substr(0, kLevelOffset);
        ktx2[0x0C] = static_cast<char>(test.vkFormat);
        ktx2[0x74] = test.colourModel;
        // The level's length, stored and uncompressed.
        ktx2[0x58] = static_cast<char>(level_bytes);
        ktx2[0x60] = static_cast<char>(level_bytes);
        std::vector<unsigned char> level;
        for (std::size_t block = 0; block < test.blocks; ++block) {
            level.insert(level.end(), test.block.begin(), test.block.end());
        }
        ktx2.append(level.begin(), level.end());
        ASSERT_TRUE(antfrastructure::temp_files::write_file(dir.path() / "red_bc1.ktx2", ktx2)) << test.name;

        Kataglyphis::GltfLoader decoded;
        ASSERT_TRUE(decoded.parseCpu(gltf.string())) << test.name;
        ASSERT_EQ(decoded.getTextures().size(), 1U) << test.name << " was refused";
        const Kataglyphis::ParsedTexture &rgba8 = decoded.getTextures()[0];
        EXPECT_EQ(rgba8.format, ChainFormat::Rgba8) << test.name;
        ASSERT_EQ(rgba8.levelCount, 4U) << test.name << ": 8x8 decoded, the rest halved";
        EXPECT_EQ(firstTexelOfLevel(rgba8, 0), test.texel) << test.name;
        EXPECT_EQ(firstTexelOfLevel(rgba8, 3), test.texel) << test.name << ": a solid image";

        Kataglyphis::GltfLoader sampled;
        ASSERT_TRUE(sampled.parseCpu(gltf.string(),
          Kataglyphis::GltfLoadOptions{ .blocks = { .bc = false, .etc2 = true, .astc = true, .maxSide = 16384 } }))
          << test.name;
        ASSERT_EQ(sampled.getTextures().size(), 1U) << test.name;
        const Kataglyphis::ParsedTexture &texture = sampled.getTextures()[0];
        EXPECT_EQ(texture.format, test.sampled) << test.name;
        if (test.sampled == ChainFormat::Rgba8) {
            EXPECT_EQ(firstTexelOfLevel(texture, 0), test.texel) << test.name;
        } else {
            EXPECT_EQ(texture.levelCount, 1U) << test.name << ": blocks keep the file's one level";
            EXPECT_EQ(std::vector<unsigned char>(texture.data.begin(), texture.data.end()), level) << test.name;
        }
    }
}

// BC5 has no sRGB variant, so a colour slot's BC5 reads linear on every device: decoded and halved so, or sampled.
TEST(GltfParseUnit, ABc5Ktx2InAColourSlotReadsLinearWhereDecodedAndWhereSampled)
{
    const std::string path = oxidantGltfFixture("cube_ktx2_bc5_base_colour.gltf");
    Kataglyphis::GltfLoader decoded;
    ASSERT_TRUE(decoded.parseCpu(path));
    ASSERT_EQ(decoded.getTextures().size(), 1U);
    ASSERT_EQ(decoded.getTextureSrgbFlags().size(), 1U);
    EXPECT_EQ(decoded.getTextureSrgbFlags()[0], 0) << "uploaded UNORM, as its blocks would be";
    const Kataglyphis::ParsedTexture &rgba8 = decoded.getTextures()[0];
    EXPECT_EQ(rgba8.format, Kataglyphis::ChainFormat::Rgba8);
    ASSERT_EQ(rgba8.levelCount, 4U) << "the file's 8x8 and 4x4, then 2x2 and 1x1 halved";
    EXPECT_EQ(rgba8.data.size(), chainBytes(rgba8));
    EXPECT_EQ(firstTexelOfLevel(rgba8, 1), (std::vector<unsigned char>{ 255, 192, 0, 255 })) << "the file's level";
    EXPECT_EQ(firstTexelOfLevel(rgba8, 2), (std::vector<unsigned char>{ 128, 192, 0, 255 }))
      << "the red checker halved linearly; sRGB halving gives 188";

    Kataglyphis::GltfLoader sampled;
    ASSERT_TRUE(sampled.parseCpu(
      path, Kataglyphis::GltfLoadOptions{ .blocks = { .bc = true, .etc2 = false, .astc = false, .maxSide = 16384 } }));
    ASSERT_EQ(sampled.getTextures().size(), 1U);
    ASSERT_EQ(sampled.getTextureSrgbFlags().size(), 1U);
    EXPECT_EQ(sampled.getTextureSrgbFlags()[0], 0);
    EXPECT_EQ(sampled.getTextures()[0].format, Kataglyphis::ChainFormat::Bc5);
    EXPECT_EQ(sampled.getTextures()[0].levelCount, 2U) << "blocks keep the file's levels";
}

// The corrupt image gets no slot, and the valid image's material is renumbered onto slot 0 instead of slot 1.
TEST(GltfParseUnit, ACorruptImageGetsNoSlotAndLaterIdsAreRenumbered)
{
    const auto path = sceneConfig::resolveModelPath("Models/GltfTest/corrupt_embedded_image.gltf");
    if (!std::filesystem::exists(path)) { GTEST_SKIP() << "corrupt-image fixture not present"; }

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(path));
    ASSERT_EQ(loader.getTextures().size(), 1U);
    EXPECT_EQ(loader.getMaterials().at(0).textureID, -1) << "the corrupt image's material draws untextured";
    EXPECT_EQ(loader.getMaterials().at(1).textureID, 0) << "the valid image's material is renumbered";
    EXPECT_GT(loader.getTextures()[0].levelCount, 0U);
}

// The scene of eight shared places, whose floor and clip-moved meshes keep their vertices in the model's space.
TEST(GltfParseUnit, AMeshOfSeveralPlacesIsStoredOnceUnlessTheLoadAsksForCopies)
{
    const std::string path = Kataglyphis::TestSupport::oxidantGltfFixture("instanced_props.gltf");
    Kataglyphis::GltfLoader shared;
    Kataglyphis::GltfLoader copied;
    ASSERT_TRUE(shared.parseCpu(path));
    ASSERT_TRUE(copied.parseCpu(path, Kataglyphis::GltfLoadOptions{ .shareMeshes = false }));
    using Run = std::pair<std::size_t, std::size_t>;
    std::vector<Run> runs;
    for (const Kataglyphis::MeshRange &range : shared.getMeshRanges()) {
        runs.emplace_back(range.firstInstance, range.instanceCount);
    }
    std::vector<Run> expected{ { 0, 0 }, { 0, 2 }, { 0, 2 }, { 2, 4 }, { 2, 4 }, { 6, 2 } };
    ASSERT_EQ(runs.size(), 12U) << "six still meshes and six a clip moves";
    EXPECT_TRUE(std::all_of(runs.begin() + 6, runs.end(), [](const Run &run) { return run.second == 0; }))
      << "a mesh a clip moves is shared";
    runs.resize(6);
    EXPECT_EQ(runs, expected);
    EXPECT_EQ(shared.getInstances().size(), 8U);

    EXPECT_EQ(copied.getMeshRanges().size(), 21U);
    EXPECT_TRUE(copied.getInstances().empty());
    EXPECT_LT(shared.getVertices().size(), copied.getVertices().size());
    EXPECT_LT(glm::distance(shared.getMetadata().bounds.min, copied.getMetadata().bounds.min), 1e-4F);
    EXPECT_LT(glm::distance(shared.getMetadata().bounds.max, copied.getMetadata().bounds.max), 1e-4F);

    // A loader given a parse holds its places, and one reused for a file without any keeps none.
    Kataglyphis::GltfLoader adopted;
    adopted.adoptParsed(std::move(shared));
    EXPECT_EQ(adopted.getInstances().size(), 8U);
    ASSERT_TRUE(adopted.parseCpu(Kataglyphis::TestSupport::oxidantGltfFixture("cube.gltf")));
    EXPECT_TRUE(adopted.getInstances().empty());
}

TEST(GltfParseUnit, ReparsingTheSameLoaderDoesNotAccumulateMeshRanges)
{
    // A second parse must replace meshRanges, not append to them.
    const auto path = sceneConfig::resolveModelPath("Models/GltfTest/two_primitives.gltf");
    if (!std::filesystem::exists(path)) { GTEST_SKIP() << "two-primitive fixture not present"; }

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(path));
    const std::size_t firstCount = loader.getMeshRanges().size();

    ASSERT_TRUE(loader.parseCpu(path));
    EXPECT_EQ(loader.getMeshRanges().size(), firstCount) << "reparsing must not accumulate mesh ranges";

    const auto &last = loader.getMeshRanges().back();
    EXPECT_EQ(last.indexStart + last.indexCount, loader.getIndices().size())
      << "the last range must still end exactly at the flat index array's end";
}

namespace {

// Three vertices whose TEXCOORD_1 is TEXCOORD_0 turned a quarter; textures and alphaMode are the caller's.
std::string dual_uv_triangle(const std::string &material, bool with_uv1 = true)
{
    const std::string attributes =
      with_uv1 ? R"("POSITION": 0, "TEXCOORD_0": 1, "TEXCOORD_1": 2)" : R"("POSITION": 0, "TEXCOORD_0": 1)";
    return R"({
      "asset": { "version": "2.0" },
      "extensionsUsed": [ "KHR_texture_transform" ],
      "materials": [ )"
           + material + R"( ],
      "textures": [ { "source": 0 } ],
      "images": [
        { "uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAAFklEQVR4nGPQuGPz/47Gif8MIALEAQBX2AoVR8sp2gAAAABJRU5ErkJggg==" }
      ],
      "meshes": [ { "primitives": [ { "attributes": { )"
           + attributes + R"( }, "material": 0 } ] } ],
      "nodes": [ { "mesh": 0 } ],
      "scenes": [ { "nodes": [ 0 ] } ],
      "accessors": [
        { "componentType": 5126, "count": 3, "type": "VEC3", "min": [0,0,0], "max": [1,1,0], "bufferView": 0 },
        { "componentType": 5126, "count": 3, "type": "VEC2", "bufferView": 1 },
        { "componentType": 5126, "count": 3, "type": "VEC2", "bufferView": 2 }
      ],
      "bufferViews": [
        { "buffer": 0, "byteOffset": 0, "byteLength": 36 },
        { "buffer": 0, "byteOffset": 36, "byteLength": 24 },
        { "buffer": 0, "byteOffset": 60, "byteLength": 24 }
      ],
      "buffers": [ { "byteLength": 84,
        "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAgD8AAAAAAAAAAAAAgD8AAIA/" } ]
    })";
}

std::optional<Kataglyphis::GltfLoader> parse_document(const std::string &doc)
{
    const TempFile file("document", ".gltf", doc);
    Kataglyphis::GltfLoader loader;
    if (!loader.parseCpu(file.path().string())) { return std::nullopt; }
    return loader;
}

}// namespace

TEST(GltfParseUnit, GeneratedTangentsFollowTheNormalTexturesUvSet)
{
    // TEXCOORD_1 is TEXCOORD_0 turned a quarter, so a frame built from the wrong set points 90 degrees off.
    const auto on_uv0 = parse_document(dual_uv_triangle(R"({ "normalTexture": { "index": 0, "texCoord": 0 } })"));
    const auto on_uv1 = parse_document(dual_uv_triangle(R"({ "normalTexture": { "index": 0, "texCoord": 1 } })"));
    ASSERT_TRUE(on_uv0.has_value() && on_uv1.has_value());

    // One triangle: its frame is dP/du of the chosen set, orthogonal to the normal, and its bitangent runs up the picture, against dP/dv.
    const auto frame = [](const Kataglyphis::GltfLoader &loader, bool uv1) {
        const auto vertices = loader.getVertices();
        const auto uv = [&](std::size_t i) { return uv1 ? vertices[i].texture_coords1 : vertices[i].texture_coords; };
        const glm::vec3 e1 = vertices[1].position - vertices[0].position;
        const glm::vec3 e2 = vertices[2].position - vertices[0].position;
        const glm::vec2 d1 = uv(1) - uv(0);
        const glm::vec2 d2 = uv(2) - uv(0);
        const float r = 1.0F / ((d1.x * d2.y) - (d2.x * d1.y));
        const glm::vec3 t = ((e1 * d2.y) - (e2 * d1.y)) * r;
        const glm::vec3 b = ((e2 * d1.x) - (e1 * d2.x)) * r;
        const glm::vec3 n = vertices[0].normal;
        const glm::vec3 tangent = glm::normalize(t - (n * glm::dot(n, t)));
        return glm::vec4(tangent, glm::dot(glm::cross(n, tangent), b) > 0.0F ? -1.0F : 1.0F);
    };
    ASSERT_EQ(on_uv0->getVertices().size(), 3U);
    ASSERT_EQ(on_uv1->getVertices().size(), 3U);
    const glm::vec4 expected_uv0 = frame(*on_uv0, false);
    const glm::vec4 expected_uv1 = frame(*on_uv1, true);
    EXPECT_GT(glm::length(glm::vec3(expected_uv0) - glm::vec3(expected_uv1)), 0.1F)
      << "the fixture's two UV sets must give different frames, or this test proves nothing";
    for (size_t i = 0; i < 3U; ++i) {
        EXPECT_LT(glm::length(on_uv0->getVertices()[i].tangent - expected_uv0), 1e-5F) << "vertex " << i << ", UV0";
        EXPECT_LT(glm::length(on_uv1->getVertices()[i].tangent - expected_uv1), 1e-5F) << "vertex " << i << ", UV1";
    }
}

TEST(GltfParseUnit, UploadParsedOnADeviceFreeLoaderReturnsNull)
{
    // The device check comes first, so a device-free loader that never parsed reports the device.
    if (!std::filesystem::exists(test_gltf())) { GTEST_SKIP() << "test glb not present"; }

    Kataglyphis::GltfLoader loader;// device-free constructor
    ASSERT_TRUE(loader.parseCpu(test_gltf()));

    EXPECT_EQ(loader.uploadParsed(), nullptr) << "uploadParsed must refuse to run without a device";
}

TEST(GltfParseUnit, UploadParsedBeforeAnyParseReturnsNull)
{
    Kataglyphis::GltfLoader loader;// device-free, and parseCpu never called

    EXPECT_EQ(loader.uploadParsed(), nullptr) << "uploadParsed must refuse to run before a successful parseCpu";
}

// Both lights sit on mesh-less nodes, which the mesh walk alone would skip.
TEST(GltfParseUnit, ReadsPunctualLightsPosedByTheirNodes)
{
    if (!std::filesystem::exists(test_punctual_gltf())) { GTEST_SKIP() << "test gltf not present"; }

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(test_punctual_gltf()));
    const auto &lights = loader.getPunctualLights();
    ASSERT_EQ(lights.size(), 2U);

    const Kataglyphis::PunctualLight &point = lights[0];
    EXPECT_EQ(point.kind, Kataglyphis::PunctualLightKind::Point);
    EXPECT_NEAR(point.position.x, -1.2F, 1e-5F);
    EXPECT_NEAR(point.position.y, 1.0F, 1e-5F);
    EXPECT_NEAR(point.intensity, 15.0F, 1e-5F);
    EXPECT_NEAR(point.range, 6.0F, 1e-5F);
    EXPECT_NEAR(point.color.g, 0.05F, 1e-5F);

    const Kataglyphis::PunctualLight &spot = lights[1];
    EXPECT_EQ(spot.kind, Kataglyphis::PunctualLightKind::Spot);
    // Rotated -90 degrees about X, so the node's -Z points straight down.
    EXPECT_NEAR(spot.direction.y, -1.0F, 1e-4F);
    EXPECT_NEAR(spot.cosInner, std::cos(0.35F), 1e-5F);
    EXPECT_NEAR(spot.cosOuter, std::cos(0.6F), 1e-5F);
}

TEST(GltfParseUnit, PackedLightsFollowTheModelMatrixAndCarryTheirCount)
{
    Kataglyphis::PunctualLight spot;
    spot.kind = Kataglyphis::PunctualLightKind::Spot;
    spot.color = glm::vec3(1.0F, 0.5F, 0.25F);
    spot.intensity = 2.0F;
    spot.range = 10.0F;
    spot.position = glm::vec3(1.0F, 2.0F, 3.0F);
    spot.direction = glm::vec3(0.0F, 0.0F, -1.0F);
    spot.cosInner = 0.9F;
    spot.cosOuter = 0.8F;
    const std::vector<Kataglyphis::PunctualLight> lights{ spot };
    // A quarter turn about Y and a shift: the light moves and turns with the model's meshes.
    const glm::mat4 model = glm::translate(glm::mat4(1.0F), glm::vec3(10.0F, 0.0F, 0.0F))
                            * glm::rotate(glm::mat4(1.0F), glm::radians(90.0F), glm::vec3(0.0F, 1.0F, 0.0F));
    const std::vector<Kataglyphis::PlacedPunctualLights> placed{ { lights, model } };

    const std::vector<glm::vec4> rows = Kataglyphis::packPunctualLights(placed);
    ASSERT_EQ(rows.size(), 1U + Kataglyphis::PUNCTUAL_LIGHT_ROWS);
    EXPECT_EQ(rows[0].x, 1.0F);
    EXPECT_NEAR(rows[1].x, 13.0F, 1e-4F);
    EXPECT_NEAR(rows[1].z, -1.0F, 1e-4F);
    EXPECT_EQ(rows[1].w, 2.0F) << "kind code 2 is a spot light";
    EXPECT_NEAR(rows[2].r, 2.0F, 1e-5F);
    EXPECT_NEAR(rows[2].g, 1.0F, 1e-5F);
    EXPECT_EQ(rows[2].w, 10.0F);
    EXPECT_NEAR(rows[3].x, -1.0F, 1e-4F);
    EXPECT_NEAR(rows[3].z, 0.0F, 1e-4F);
    EXPECT_EQ(rows[3].w, 0.9F);
    EXPECT_EQ(rows[4].x, 0.8F);

    EXPECT_EQ(Kataglyphis::packPunctualLights({}).size(), 1U) << "an empty scene keeps its count row";
}

// The Colosseum's 4098 lx sun was shaded as a second, unshadowed punctual light on top of the editor's own.
TEST(GltfParseUnit, TheFirstDirectionalLightIsTheSunNotAPunctualLight)
{
    if (!std::filesystem::exists(test_directional_gltf())) { GTEST_SKIP() << "test gltf not present"; }

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(test_directional_gltf()));
    ASSERT_TRUE(loader.getSun().has_value()) << "the directional light did not become the Sun";
    const Kataglyphis::PunctualLight &sun = *loader.getSun();
    EXPECT_EQ(sun.kind, Kataglyphis::PunctualLightKind::Directional);
    // The node turns -Z onto (0.6, -0.48, 0.64) and scales it by 3; the Sun keeps the unit direction.
    EXPECT_NEAR(sun.direction.x, 0.6F, 1e-4F);
    EXPECT_NEAR(sun.direction.y, -0.48F, 1e-4F);
    EXPECT_NEAR(sun.direction.z, 0.64F, 1e-4F);
    EXPECT_NEAR(sun.color.r, 1.0F, 1e-5F);
    EXPECT_NEAR(sun.color.g, 0.7F, 1e-5F);
    EXPECT_NEAR(sun.color.b, 0.4F, 1e-5F);

    ASSERT_EQ(loader.getPunctualLights().size(), 1U) << "the Sun must leave the punctual lights";
    EXPECT_EQ(loader.getPunctualLights()[0].kind, Kataglyphis::PunctualLightKind::Point);
    const std::vector<Kataglyphis::PlacedPunctualLights> placed{ { loader.getPunctualLights(), glm::mat4(1.0F) } };
    const std::vector<glm::vec4> rows = Kataglyphis::packPunctualLights(placed);
    ASSERT_EQ(rows[0].x, 1.0F);
    for (std::size_t row = 1; row < rows.size(); row += Kataglyphis::PUNCTUAL_LIGHT_ROWS) {
        EXPECT_NE(rows[row].w, 3.0F) << "a directional light reached the packed punctual-light rows";
    }

    // The worker's parse reaches the uploading loader, and a reused loader forgets the last file's Sun.
    Kataglyphis::GltfLoader uploader;
    uploader.adoptParsed(std::move(loader));
    ASSERT_TRUE(uploader.getSun().has_value()) << "adoptParsed dropped the Sun";
    EXPECT_NEAR(uploader.getSun()->direction.y, -0.48F, 1e-4F);
    ASSERT_TRUE(uploader.parseCpu(test_punctual_gltf()));
    EXPECT_FALSE(uploader.getSun().has_value()) << "a file without a directional light has no Sun";
}

// The editor adopts a file's Sun, so its colour takes the editor's range at load: OxidANT's sanitize (owner 2026-11-20).
TEST(GltfParseUnit, AFilesSunArrivesInTheEditorsRanges)
{
    if (!std::filesystem::exists(test_directional_gltf())) { GTEST_SKIP() << "test gltf not present"; }
    // 1e39 overflows to infinity as an f32, the one non-finite value JSON can carry.
    const auto wild = Kataglyphis::TestSupport::GltfVariant::create(
      test_directional_gltf(), "kataglyphis_wild_sun.gltf", [](nlohmann::json &gltf) {
          gltf["extensions"]["KHR_lights_punctual"]["lights"][0]["color"] = { 3.0, -0.5, 1e39 };
      });
    ASSERT_TRUE(wild.has_value()) << "could not write the wild Sun's variant";

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(wild->string()));
    ASSERT_TRUE(loader.getSun().has_value()) << "the directional light did not become the Sun";
    const Kataglyphis::PunctualLight &sun = *loader.getSun();
    EXPECT_EQ(sun.color.r, 1.0F) << "a channel over 1 clamps to the picker's top";
    EXPECT_EQ(sun.color.g, 0.0F) << "a negative channel clamps to 0";
    EXPECT_EQ(sun.color.b, 0.92F) << "an infinite channel takes the default Sun's";
    EXPECT_NEAR(sun.direction.x, 0.6F, 1e-4F) << "a unit direction is in range already";
    EXPECT_NEAR(sun.direction.y, -0.48F, 1e-4F);
    EXPECT_NEAR(sun.direction.z, 0.64F, 1e-4F);
}

TEST(GltfParseUnit, Utf8PathBytesAreTheUtf8OfThePath)
{
    const std::vector<std::uint8_t> bytes =
      Kataglyphis::Shared::utf8PathBytes(std::filesystem::path(u8"m/\u00fcber.glb"));
    const std::vector<std::uint8_t> expected{ 'm', '/', 0xC3, 0xBC, 'b', 'e', 'r', '.', 'g', 'l', 'b' };
    EXPECT_EQ(bytes, expected);
}

// A Windows std::string path is ANSI, so an umlaut anywhere in the checkout failed every glTF load in the bridge.
TEST(GltfParseUnit, ParsesAModelUnderADirectoryWithAnUmlaut)
{
    if (!std::filesystem::exists(test_gltf())) { GTEST_SKIP() << "test glb not present"; }

    const Kataglyphis::TestSupport::ScopedTempDir dir(std::filesystem::path(u8"gltf-\u00fcber"));
    ASSERT_FALSE(dir.path().empty()) << "could not make a directory named with an umlaut";
    const std::filesystem::path copy = dir.path() / "cube.glb";
    std::error_code error;
    std::filesystem::copy_file(test_gltf(), copy, std::filesystem::copy_options::overwrite_existing, error);
    ASSERT_FALSE(error) << error.message();

    Kataglyphis::GltfLoader loader;
    // The engine's callers hand parseCpu a path's string(), the ANSI code page on Windows.
    ASSERT_TRUE(loader.parseCpu(copy.string()))
      << "the loader could not open a model under a directory named with an umlaut";
    EXPECT_GE(loader.getVertices().size(), 8U);
}
