// What OxidANT's OBJ reader hands ObjMaterial and MeshRange; GltfLoader{} has no device, so no parse may touch Vulkan.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "ScopedTempDir.hpp"
#include "scene/SceneEdits.hpp"
#include "shared/scene/ObjMaterial.hpp"

import kataglyphis.vulkan.gltf_loader;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.mesh_range;
import kataglyphis.vulkan.model_assembly;
import kataglyphis.vulkan.obj_material;
import kataglyphis.vulkan.scene_config;
import kataglyphis.vulkan.scene;

namespace {

namespace fs = std::filesystem;
using antfrastructure::temp_files::write_file;
using Kataglyphis::TestSupport::ScopedTempDir;

std::string test_model()
{
    // The purpose-built shadow rig: small, committed, and known-good.
    return sceneConfig::resolveModelPath("Models/ShadowTest/shadow_rig.obj");
}

std::string dinosaurs() { return sceneConfig::resolveModelPath("Models/Dinosaurs/dinosaurs.obj"); }

// A 1x1 PSD header, the one format OxidANT hands to stb as the file's bytes, so a tag after it names the file.
constexpr std::size_t kPsdHeaderSize = 22;

std::string psdTagged(const std::string &tag)
{
    std::string bytes("8BPS\0\x01\0\0\0\0\0\0\0\x03\0\0\0\x01\0\0\0\x01", kPsdHeaderSize);
    return bytes + tag;
}

/// A folder with `model.mtl` and a textured triangle per material in `materials`, plus `files`.
ScopedTempDir writeModel(const char *name,
  const std::string &mtl,
  std::initializer_list<const char *> materials,
  std::initializer_list<std::pair<const char *, const char *>> files = {})
{
    ScopedTempDir dir(name);
    write_file(dir.path() / "model.mtl", mtl);
    std::string obj = "mtllib model.mtl\nvt 0 0\nvt 1 0\nvt 0 1\n";
    float x = 0.0F;
    for (const char *material : materials) {
        obj += "v " + std::to_string(x) + " 0 0\nv " + std::to_string(x + 1.0F) + " 0 0\nv " + std::to_string(x)
               + " 1 0\nusemtl " + material + "\nf -3/1 -2/2 -1/3\n";
        x += 2.0F;
    }
    write_file(dir.path() / "model.obj", obj);
    // Non-empty: OxidANT gives an empty file no slot.
    for (const auto &[file, bytes] : files) { write_file(dir.path() / file, psdTagged(bytes)); }
    return dir;
}

std::string bytesOf(const Kataglyphis::GltfLoader &loader, int slot)
{
    if (slot < 0) { return {}; }
    // A PSD, which OxidANT hands over as the file's bytes for stb; the tag follows its header.
    const std::span<const unsigned char> image = loader.getTextures()[static_cast<std::size_t>(slot)].encoded;
    if (image.size() < kPsdHeaderSize) { return {}; }
    return { image.begin() + static_cast<std::ptrdiff_t>(kPsdHeaderSize), image.end() };
}

}// namespace

TEST(ObjParseUnit, ParsesWithoutAVulkanDevice)
{
    if (!fs::exists(test_model())) { GTEST_SKIP() << "test model not present"; }

    Kataglyphis::GltfLoader loader;// no device, no queue, no command pool
    ASSERT_TRUE(loader.parseCpu(test_model()));

    EXPECT_GT(loader.getVertices().size(), 0U);
    EXPECT_GT(loader.getIndices().size(), 0U);
    EXPECT_EQ(loader.getIndices().size() % 3U, 0U) << "indices must form whole triangles";
}

TEST(ObjParseUnit, FacesWithoutAMaterialIndexInsideTheMaterialsArray)
{
    if (!fs::exists(test_model())) { GTEST_SKIP() << "test model not present"; }

    // shadow_rig.obj names no mtllib; an out-of-range id would make every material fetch read out of bounds.
    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(test_model()));

    ASSERT_FALSE(loader.getMaterials().empty()) << "a file without materials must still yield the default material";
    for (const unsigned int index : loader.getMaterialIndices()) {
        ASSERT_LT(index, loader.getMaterials().size())
          << "face material index escapes the materials array (GPU OOB read)";
    }
}

TEST(ObjParseUnit, AnObjWithoutAnMtlGetsAWhiteNonEmittingMaterial)
{
    // No authored Ke means no emitted radiance; no Kd is glTF's white (owner, 2026-11-19).
    const ScopedTempDir dir("no_mtllib");
    const fs::path model = dir.path() / "model.obj";
    write_file(model, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(model.string()));

    const ObjMaterial &material = loader.getMaterials()[loader.getMaterialIndices()[0]];
    EXPECT_EQ(material.emission, glm::vec3(0.0F));
    EXPECT_EQ(material.diffuse, glm::vec3(1.0F));
    EXPECT_FLOAT_EQ(material.roughness, 1.0F) << "neither Pr nor Ns is roughness 1";
}

TEST(ObjParseUnit, UntexturedMtlMaterialsRouteToTheDiffuseFallback)
{
    if (!fs::exists(dinosaurs())) { GTEST_SKIP() << "test model not present"; }

    // The shaders' diffuse fallback keys on -1; slot 0 would sample a texture instead of Kd.
    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(dinosaurs()));

    // The materials the triangles draw with; the last one is the neutral fallback no OBJ range uses.
    std::vector<unsigned int> used(loader.getMaterialIndices().begin(), loader.getMaterialIndices().end());
    std::sort(used.begin(), used.end());
    used.erase(std::unique(used.begin(), used.end()), used.end());
    ASSERT_EQ(used.size(), 2U) << "dinosaurs.mtl's None and bone";
    for (const unsigned int id : used) {
        const ObjMaterial &material = loader.getMaterials()[id];
        EXPECT_EQ(material.textureID, -1) << "a material without map_Kd must route to the diffuse fallback";
        EXPECT_EQ(material.emissiveTextureID, -1) << "a material without map_Ke must keep the sentinel";
        EXPECT_NEAR(material.metallic, 0.0F, 1e-6F) << "a .mtl without Pm must default to metallic 0.0";
    }
    EXPECT_TRUE(loader.getTextures().empty()) << "dinosaurs.mtl names no texture";
}

TEST(ObjParseUnit, MtlPbrChannelsReachTheMaterial)
{
    const ScopedTempDir dir =
      writeModel("mtl_pbr_channels", "newmtl painted\nKd 1 1 1\nPm 1.0\nPr 0.25\n", { "painted" });

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu((dir.path() / "model.obj").string()));

    const ObjMaterial &material = loader.getMaterials()[loader.getMaterialIndices()[0]];
    EXPECT_FLOAT_EQ(material.metallic, 1.0F);
    EXPECT_FLOAT_EQ(material.roughness, 0.25F);
}

TEST(ObjParseUnit, AnMtlWithoutPrTakesItsRoughnessFromNs)
{
    // The shaders' shininess curve, applied once in OxidANT: sqrt(2 / (Ns + 2)).
    const ScopedTempDir dir = writeModel("mtl_no_pr", "newmtl painted\nKd 1 1 1\nNs 96.0\n", { "painted" });

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu((dir.path() / "model.obj").string()));

    const ObjMaterial &material = loader.getMaterials()[loader.getMaterialIndices()[0]];
    EXPECT_NEAR(material.roughness, std::sqrt(2.0F / 98.0F), 1e-6F);
}

TEST(ObjParseUnit, ADissolveBelowOneBlendsItsMesh)
{
    // d below 1 is BLEND, as in the WebGPU renderer (owner, 2026-11-19); tinyobjloader's ObjLoader stayed opaque.
    const ScopedTempDir dir =
      writeModel("mtl_blend", "newmtl glass\nKd 1 1 1\nd 0.4\nnewmtl solid\nKd 1 1 1\n", { "glass", "solid" });

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu((dir.path() / "model.obj").string()));

    ASSERT_EQ(loader.getMeshRanges().size(), 2U);
    for (const Kataglyphis::MeshRange &range : loader.getMeshRanges()) {
        const ObjMaterial &material = loader.getMaterials()[loader.getMaterialIndices()[range.triStart]];
        EXPECT_EQ(range.alphaBlended, material.dissolve < 1.0F);
        EXPECT_EQ(material.alphaMode == ALPHA_BLEND, material.dissolve < 1.0F);
    }
}

TEST(ObjParseUnit, EachUsemtlRunIsOneMeshRange)
{
    // One range per usemtl run (owner 2026-11-24): dinosaurs.obj's three objects use two materials, `bone` twice.
    if (!fs::exists(dinosaurs())) { GTEST_SKIP() << "test model not present"; }

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(dinosaurs()));

    const auto &ranges = loader.getMeshRanges();
    EXPECT_EQ(ranges.size(), 3U);

    // Re-basing by -vertexBase is valid only if the ranges tile the arrays and no index leaves its block.
    std::size_t vsum = 0;
    std::size_t isum = 0;
    std::size_t tsum = 0;
    for (const auto &r : ranges) {
        EXPECT_EQ(r.vertexBase, vsum) << "vertex blocks must be contiguous";
        EXPECT_EQ(r.indexStart, isum) << "index blocks must be contiguous";
        EXPECT_EQ(r.triStart, tsum) << "material-index blocks must be contiguous";
        EXPECT_GT(r.vertexCount, 0U);
        for (std::size_t i = 0; i < r.indexCount; ++i) {
            const unsigned int idx = loader.getIndices()[r.indexStart + i];
            EXPECT_GE(static_cast<std::size_t>(idx), r.vertexBase);
            EXPECT_LT(static_cast<std::size_t>(idx), r.vertexBase + r.vertexCount)
              << "an index escapes its own vertex block - the re-base would corrupt it";
        }
        for (std::size_t t = 0; t < r.triCount; ++t) {
            EXPECT_EQ(loader.getMaterialIndices()[r.triStart + t], loader.getMaterialIndices()[r.triStart])
              << "a range draws one material";
        }
        vsum += r.vertexCount;
        isum += r.indexCount;
        tsum += r.triCount;
    }
    EXPECT_EQ(vsum, loader.getVertices().size()) << "ranges must cover every vertex";
    EXPECT_EQ(isum, loader.getIndices().size()) << "ranges must cover every index";
    EXPECT_EQ(tsum, loader.getMaterialIndices().size()) << "ranges must cover every face material";
}

// Each run of a material is a mesh of its own, with its own levels beside the whole one, and only when asked for.
TEST(ObjParseUnit, ALoadThatAsksForLevelsOfDetailGetsThemForEachMesh)
{
    constexpr int SIDE = 12;
    const ScopedTempDir dir("obj_levels");
    write_file(dir.path() / "model.mtl", "newmtl left\nnewmtl right\n");
    std::string obj = "mtllib model.mtl\nvt 0 0\nvn 0 0 1\n";
    for (int row = 0; row <= SIDE; ++row) {
        for (int column = 0; column <= SIDE; ++column) {
            const float height = 0.3F * std::sin(0.5F * static_cast<float>(row + column));
            obj += "v " + std::to_string(column) + " " + std::to_string(row) + " " + std::to_string(height) + "\n";
        }
    }
    const auto corner = [](
                          int row, int column) { return " " + std::to_string(row * (SIDE + 1) + column + 1) + "/1/1"; };
    for (int cell = 0; cell < SIDE * SIDE; ++cell) {
        const int row = cell / SIDE;
        const int column = cell % SIDE;
        if (cell == 0) { obj += "usemtl left\n"; }
        if (cell == SIDE * SIDE / 2) { obj += "usemtl right\n"; }
        obj += "f" + corner(row, column) + corner(row, column + 1) + corner(row + 1, column + 1) + "\n";
        obj += "f" + corner(row, column) + corner(row + 1, column + 1) + corner(row + 1, column) + "\n";
    }
    write_file(dir.path() / "model.obj", obj);
    const std::string path = (dir.path() / "model.obj").string();

    Kataglyphis::GltfLoader whole;
    ASSERT_TRUE(whole.parseCpu(path));
    EXPECT_TRUE(whole.getMeshLevels().ranges.empty()) << "levels nobody asked for";
    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(path, Kataglyphis::GltfLoadOptions{ .levelChains = true }));
    ASSERT_EQ(loader.getMeshRanges().size(), 2U);
    EXPECT_EQ(loader.getIndices().size(), whole.getIndices().size()) << "the levels went into the whole mesh's arrays";
    std::size_t next = 0;
    for (const Kataglyphis::MeshRange &range : loader.getMeshRanges()) {
        EXPECT_EQ(range.firstLevel, next);
        ASSERT_GE(range.levelCount, 1U);
        next += range.levelCount;
        const auto levels = Kataglyphis::meshLevelsOf(range, loader.getMeshLevels());
        ASSERT_EQ(levels.size(), range.levelCount) << "a level does not fit its arrays";
        std::size_t finer = range.triCount;
        for (const Kataglyphis::MeshLevel &level : levels) {
            EXPECT_LT(level.materialIndex.size, finer);
            finer = level.materialIndex.size;
            EXPECT_EQ(level.indices.size, level.materialIndex.size * 3U);
            EXPECT_GT(level.error, 0.0F);
            const auto indices = level.indices.span();
            EXPECT_LT(*std::max_element(indices.begin(), indices.end()), level.vertices.size());
            for (const unsigned int material : level.materialIndex.span()) {
                EXPECT_EQ(material, loader.getMaterialIndices()[range.triStart]) << "a level of another material";
            }
        }
    }
    EXPECT_EQ(next, loader.getMeshLevels().ranges.size());

    // The views stay good in the loader a parse moves to, and a next parse without the option drops them.
    Kataglyphis::GltfLoader adopted;
    adopted.adoptParsed(std::move(loader));
    EXPECT_EQ(adopted.getMeshLevels().ranges.size(), next);
    ASSERT_TRUE(adopted.parseCpu(path));
    EXPECT_TRUE(adopted.getMeshLevels().ranges.empty());
}

TEST(ObjParseUnit, SingleMaterialObjIsOneMeshRangeSpanningEverything)
{
    if (!fs::exists(test_model())) { GTEST_SKIP() << "test model not present"; }

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(test_model()));

    const auto &ranges = loader.getMeshRanges();
    ASSERT_EQ(ranges.size(), 1U) << "shadow_rig.obj names no material -> one mesh";
    EXPECT_EQ(ranges[0].vertexCount, loader.getVertices().size());
    EXPECT_EQ(ranges[0].indexCount, loader.getIndices().size());
    EXPECT_EQ(ranges[0].triCount, loader.getMaterialIndices().size());
}

TEST(ModelPickerUnit, GltfModelsAppearInTheAvailableList)
{
    // The picker must offer glTF too, not only .obj.
    const auto paths = sceneConfig::getAvailableModelPaths();
    if (paths.empty()) { GTEST_SKIP() << "no Resources/Models directory in this environment"; }

    const bool has_gltf = std::any_of(paths.begin(), paths.end(), [](const std::string &path) {
        auto lower = path;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return lower.ends_with(".glb") || lower.ends_with(".gltf");
    });
    EXPECT_TRUE(has_gltf) << "no glTF asset in the model picker list - the extension filter is OBJ-only again";
}

TEST(ModelPickerUnit, AddingANullModelIsSafeNotACrash)
{
    // Loaders return nullptr for malformed assets the GUI can pick.
    Kataglyphis::Scene scene;
    scene.add_model(nullptr);
    EXPECT_EQ(scene.getModelCount(), 0U) << "a failed load must leave the scene unchanged";
}

TEST(ObjParseUnit, AMissingFileFailsInsteadOfKillingTheProcess)
{
    // The GUI picker hands this arbitrary files, so a bad one must fail the parse, not exit.
    Kataglyphis::GltfLoader loader;

    EXPECT_FALSE(loader.parseCpu("this/path/does/not/exist.obj"));
    EXPECT_TRUE(loader.getVertices().empty()) << "a failed parse must leave no partial geometry";
}

TEST(ObjParseUnit, ReparsingReplacesRatherThanAppends)
{
    if (!fs::exists(test_model())) { GTEST_SKIP() << "test model not present"; }

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(test_model()));
    const size_t first_vertices = loader.getVertices().size();
    const size_t first_indices = loader.getIndices().size();

    ASSERT_TRUE(loader.parseCpu(test_model()));

    // Reload reuses a loader; accumulating doubles the mesh, which looks like z-fighting, not a leak.
    EXPECT_EQ(loader.getVertices().size(), first_vertices);
    EXPECT_EQ(loader.getIndices().size(), first_indices);
}

TEST(ObjParseUnit, ParsesOnAWorkerThreadWithTheSameResult)
{
    if (!fs::exists(test_model())) { GTEST_SKIP() << "test model not present"; }

    // The async loader needs a parse free of thread-local and device state.
    Kataglyphis::GltfLoader on_main;
    ASSERT_TRUE(on_main.parseCpu(test_model()));

    Kataglyphis::GltfLoader on_worker;
    bool worker_ok = false;
    std::thread worker([&] { worker_ok = on_worker.parseCpu(test_model()); });
    worker.join();

    ASSERT_TRUE(worker_ok);
    ASSERT_EQ(on_worker.getVertices().size(), on_main.getVertices().size());
    ASSERT_EQ(on_worker.getIndices().size(), on_main.getIndices().size());
    for (size_t i = 0; i < on_main.getIndices().size(); ++i) {
        ASSERT_EQ(on_worker.getIndices()[i], on_main.getIndices()[i]) << "index " << i << " differs off-thread";
    }
}

TEST(ObjParseUnit, AFaceWithAnOutOfRangeIndexIsDroppedWhole)
{
    // Dropping only the bad corner desyncs materialIndex from indices/3, so the whole face goes.
    const ScopedTempDir dir("bad_face");
    const fs::path model = dir.path() / "model.obj";
    write_file(model, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\nf 1 2 999999\n");

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(model.string()));

    EXPECT_EQ(loader.getIndices().size(), 3U) << "the good face survives, the bad one is gone entirely";
    EXPECT_EQ(loader.getMaterialIndices().size(), loader.getIndices().size() / 3U);
}

TEST(ObjParseUnit, AFileWithOnlyMalformedFacesFailsTheParse)
{
    // Nothing would draw, and an empty load must differ from a failed one.
    const ScopedTempDir dir("only_bad_face");
    const fs::path model = dir.path() / "model.obj";
    write_file(model, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 999999\n");

    Kataglyphis::GltfLoader loader;
    EXPECT_FALSE(loader.parseCpu(model.string()));
    EXPECT_TRUE(loader.getVertices().empty());
}

TEST(ObjParseUnit, DegenerateTrianglesDoNotProduceNaNNormals)
{
    // A zero-area triangle's cross product would normalize to a NaN normal.
    const ScopedTempDir dir("degenerate_face");
    const fs::path model = dir.path() / "model.obj";
    write_file(model, "v 0 0 0\nv 0 0 0\nv 1 0 0\nf 1 2 3\n");

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(model.string()));

    ASSERT_FALSE(loader.getVertices().empty());
    for (const auto &vertex : loader.getVertices()) {
        EXPECT_TRUE(std::isfinite(vertex.normal.x) && std::isfinite(vertex.normal.y) && std::isfinite(vertex.normal.z));
        EXPECT_TRUE(std::isfinite(vertex.tangent.x) && std::isfinite(vertex.tangent.w));
    }
}

TEST(ObjParseUnit, FacesWithoutANormalIndexGetAFlatNormal)
{
    // Only the second face omits `vn`, so a whole-file check would leave it with zero normals.
    const ScopedTempDir dir("mixed_normals");
    const fs::path model = dir.path() / "model.obj";
    write_file(model,
      "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
      "v 0 0 1\nv 1 0 1\nv 0 1 1\n"
      "vn 0 0 1\n"
      "f 1//1 2//1 3//1\n"
      "f 4 5 6\n");

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(model.string()));

    ASSERT_EQ(loader.getVertices().size(), 6U);
    for (const auto &vertex : loader.getVertices()) {
        EXPECT_NEAR(glm::dot(vertex.normal, vertex.normal), 1.0F, 1e-4F);
        EXPECT_NEAR(vertex.normal.z, 1.0F, 1e-4F) << "both triangles face +Z";
    }
}

TEST(ObjParseUnit, MtlTexturesResolveBesideTheMtlUnderTexturesAndThroughABackslash)
{
    // Beside the .mtl is the format's rule; textures/ is every shipped OBJ's layout; `\` is a Windows export's.
    const ScopedTempDir dir = writeModel("mtl_texture_paths",
      "newmtl beside\nmap_Kd paint.png\nnewmtl sub\nmap_Kd wood.png\nnewmtl windows\nmap_Kd textures\\stone.png\n",
      { "beside", "sub", "windows" },
      { { "paint.png", "paint" }, { "textures/wood.png", "wood" }, { "textures/stone.png", "stone" } });

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu((dir.path() / "model.obj").string()));

    ASSERT_EQ(loader.getMaterials().size(), 4U) << "three, then the neutral fallback";
    EXPECT_EQ(bytesOf(loader, loader.getMaterials()[0].textureID), "paint");
    EXPECT_EQ(bytesOf(loader, loader.getMaterials()[1].textureID), "wood");
    EXPECT_EQ(bytesOf(loader, loader.getMaterials()[2].textureID), "stone");
}

TEST(ObjParseUnit, TexturesResolveBesideAnMtlInASubfolderAndNeverOutsideTheModelsFolder)
{
    // The .mtl's folder is the base (tinyobjloader's rule); a path out of the OBJ's folder is refused like a glTF's.
    const ScopedTempDir dir("mtl_subfolder");
    const fs::path folder = dir.path() / "model";
    write_file(dir.path() / "secret.png", psdTagged("secret"));
    write_file(folder / "sub" / "x.mtl", "newmtl near\nmap_Kd near.png\nnewmtl out\nmap_Kd ../../secret.png\n");
    write_file(folder / "sub" / "near.png", psdTagged("near"));
    write_file(folder / "near.png", psdTagged("wrong"));
    write_file(
      folder / "model.obj", "mtllib sub/x.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl near\nf 1 2 3\nusemtl out\nf 1 2 3\n");

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu((folder / "model.obj").string()));

    ASSERT_EQ(bytesOf(loader, loader.getMaterials()[0].textureID), "near");
    EXPECT_EQ(loader.getMaterials()[1].textureID, -1) << "a texture outside the model's folder is never read";
    EXPECT_EQ(loader.getTextures().size(), 1U);
}

TEST(ObjParseUnit, OneFileSharesASlotPerColourSpace)
{
    // A slot carries one image format: sRGB uses of one file share it, a linear use needs its own.
    const ScopedTempDir dir = writeModel("mtl_shared_texture",
      "newmtl first\nmap_Kd wood.png\nmap_Ke wood.png\nKe 1 1 1\nmap_Bump wood.png\n"
      "newmtl second\nmap_Kd ./wood.png\n",
      { "first", "second" },
      { { "wood.png", "wood" } });

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu((dir.path() / "model.obj").string()));

    const ObjMaterial &first = loader.getMaterials()[0];
    const ObjMaterial &second = loader.getMaterials()[1];
    EXPECT_EQ(first.textureID, second.textureID) << "two spellings of one file share a slot";
    EXPECT_EQ(first.textureID, first.emissiveTextureID) << "map_Kd and map_Ke are both sRGB";
    EXPECT_NE(first.textureID, first.normalTextureID);
    ASSERT_EQ(loader.getTextures().size(), 2U);
    EXPECT_EQ(loader.getTextureSrgbFlags()[static_cast<std::size_t>(first.textureID)], 1);
    EXPECT_EQ(loader.getTextureSrgbFlags()[static_cast<std::size_t>(first.normalTextureID)], 0);
}

TEST(ObjParseUnit, NormWinsOverMapBumpWithItsOwnBumpMultiplier)
{
    // norm is a tangent-space normal map, map_Bump conventionally a height map; the winner's -bm counts.
    const ScopedTempDir dir = writeModel("mtl_norm_preferred",
      "newmtl leak\nmap_Bump -bm 3.0 height.png\nnorm rock_n.png\n"
      "newmtl scaled\nnorm -bm 0.5 rock_n.png\n"
      "newmtl bump\nmap_Bump height.png\n"
      "newmtl plain\nKd 1 1 1\n",
      { "leak", "scaled", "bump", "plain" },
      { { "height.png", "height" }, { "rock_n.png", "normal" } });

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu((dir.path() / "model.obj").string()));

    const auto &m = loader.getMaterials();
    EXPECT_EQ(bytesOf(loader, m[0].normalTextureID), "normal");
    EXPECT_FLOAT_EQ(m[0].normalScale, 1.0F) << "map_Bump's -bm must not leak onto the preferred norm";
    EXPECT_FLOAT_EQ(m[1].normalScale, 0.5F);
    EXPECT_EQ(bytesOf(loader, m[2].normalTextureID), "height") << "map_Bump alone is the normal map";
    EXPECT_EQ(m[3].normalTextureID, -1);
}

TEST(ObjParseUnit, MapDBecomesAnAlphaTextureAndAMaskCutoff)
{
    // map_d is a linear cut-out mask at 0.5; the shaders sample it beside the base colour.
    const ScopedTempDir dir = writeModel("mtl_map_d",
      "newmtl leafy\nKd 1 1 1\nmap_Kd base.png\nmap_d mask.png\nnewmtl solid\nKd 1 1 1\nmap_Kd base.png\n",
      { "leafy", "solid" },
      { { "base.png", "base" }, { "mask.png", "mask" } });

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu((dir.path() / "model.obj").string()));

    const ObjMaterial &leafy = loader.getMaterials()[0];
    ASSERT_EQ(bytesOf(loader, leafy.alphaTextureID), "mask");
    EXPECT_EQ(loader.getTextureSrgbFlags()[static_cast<std::size_t>(leafy.alphaTextureID)], 0);
    EXPECT_FLOAT_EQ(leafy.alphaCutoff, 0.5F);
    EXPECT_EQ(leafy.alphaMode, ALPHA_MASK);

    const ObjMaterial &solid = loader.getMaterials()[1];
    EXPECT_EQ(solid.alphaTextureID, -1) << "a material without map_d must keep the sentinel";
    EXPECT_EQ(solid.alphaMode, ALPHA_OPAQUE) << "a material without map_d must not become a MASK material";
}

TEST(ObjParseUnit, AMissingTextureDrawsTheMaterialUntextured)
{
    const ScopedTempDir dir =
      writeModel("mtl_missing_texture", "newmtl gone\nKd 1 0 0\nmap_Kd nowhere.png\n", { "gone" });

    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu((dir.path() / "model.obj").string()));

    EXPECT_EQ(loader.getMaterials()[0].textureID, -1);
    EXPECT_TRUE(loader.getTextures().empty());
}

TEST(ObjParseUnit, UploadParsedOnADeviceFreeLoaderReturnsNull)
{
    // The device check comes first, so a device-free loader reports the device.
    if (!fs::exists(test_model())) { GTEST_SKIP() << "test model not present"; }

    Kataglyphis::GltfLoader loader;// device-free constructor
    ASSERT_TRUE(loader.parseCpu(test_model()));

    EXPECT_EQ(loader.uploadParsed(), nullptr) << "uploadParsed must refuse to run without a device";
}

// The editor's rows come from OxidANT's reader for an OBJ as for a glTF, and nothing moves before an edit.
TEST(ObjParseUnit, AnObjModelsMaterialsCanBeEditedAndReset)
{
    const ScopedTempDir dir = writeModel("mtl_edits",
      "newmtl painted\nKd 0.5 0.25 0.75\nPr 0.5\nnewmtl plain\nKd 1 1 1\nPr 0.25\n",
      { "painted", "plain", "painted" });
    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu((dir.path() / "model.obj").string()));
    ASSERT_NE(loader.getEditable(), nullptr) << "the inspectors have nothing to show";
    const Kataglyphis::EditableScene &scene = *loader.getEditable();
    Kataglyphis::SceneEdits edits;
    const auto drawn = [&](std::size_t material) {
        ObjMaterial now = loader.getMaterials()[material];
        edits.applyTo(now, scene, material);
        return now;
    };
    using Bits = std::array<unsigned char, sizeof(ObjMaterial)>;
    const auto same = [](const ObjMaterial &a, const ObjMaterial &b) {
        return std::bit_cast<Bits>(a) == std::bit_cast<Bits>(b);
    };
    const std::size_t painted = loader.getMaterialIndices().front();
    const std::size_t plain = 1U - painted;
    EXPECT_TRUE(same(drawn(painted), loader.getMaterials()[painted])) << "a value moved without an edit";

    const auto rows = edits.materialRows(scene, painted);
    const auto roughness = std::ranges::find(rows, "Roughness", &Kataglyphis::EditRow::label);
    ASSERT_NE(roughness, rows.end());
    edits.setMaterialRow(scene, painted, static_cast<std::size_t>(roughness - rows.begin()), { 0.875F });
    EXPECT_FLOAT_EQ(drawn(painted).roughness, 0.875F);
    EXPECT_TRUE(same(drawn(plain), loader.getMaterials()[plain])) << "another material changed";
    edits.resetMaterial(painted);
    EXPECT_TRUE(same(drawn(painted), loader.getMaterials()[painted])) << "a reset left something behind";
}
