// Goldens: added, reloaded, multi-primitive and animated models draw with their own meshes, textures and poses.

#include "GoldenRenderHarness.hpp"

import kataglyphis.vulkan.renderer;

using namespace Kataglyphis::TestSupport::GoldenRender;

namespace {

using Kataglyphis::Test::GoldenMetrics::card_crop;

// A unit cube, metallic 0: a dielectric the library lists, so the editor's reload can pick it.
constexpr const char *DIELECTRIC_CUBE_MODEL = "Models/GltfTest/cube_textured.gltf";
// One mid-grey texel (128, 128, 128), as a glTF data URI.
constexpr const char *GREY_PNG =
  "data:image/png;base64,"
  "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR42mNoaGgAAAMEAYF1LgG8AAAAAElFTkSuQmCC";

}// namespace

// With one model objectIndex is always 0; this proves a second one renders, not the index arithmetic.
TEST(GoldenRender, SecondModelLoadsAndRenders)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.frustum_culling_enabled = true;

    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    const unsigned int meshes_with_one_model = harness.feedback.visibility.meshes_total;
    ASSERT_GT(meshes_with_one_model, 0U);

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> before = harness.capture_frame(width, height);
    ASSERT_FALSE(before.empty());

    // The large untextured rig cannot fail to change the frame if it renders.
    const glm::mat4 placement =
      glm::translate(glm::mat4(1.0F), glm::vec3(0.0F, 2.0F, 12.0F)) * glm::scale(glm::mat4(1.0F), glm::vec3(0.15F));
    const std::optional<uint32_t> second = harness.renderer->addModel("Models/ShadowTest/shadow_rig.obj", placement);

    ASSERT_TRUE(second.has_value()) << "the second model failed to load";
    EXPECT_EQ(*second, 1U) << "the second model must be index 1 - this is the objectIndex the raster path pushes";

    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost after adding a model.";

    // The raster path must now consider more meshes than before.
    EXPECT_GT(harness.feedback.visibility.meshes_total, meshes_with_one_model)
      << "adding a model did not change how many meshes the raster path considered; "
         "the new model never reached the draw loop";

    const std::vector<uint8_t> after = harness.capture_frame(width, height);
    ASSERT_EQ(after.size(), before.size());

    size_t changed = 0;
    for (size_t pixel = 0; pixel + 3 < after.size(); pixel += 4) {
        if (std::abs(luminance_of(after, pixel / 4) - luminance_of(before, pixel / 4)) > 4.0) { ++changed; }
    }
    EXPECT_GT(changed, 500U) << "the second model loaded and was counted, but changed only " << changed
                             << " pixels - it is being drawn somewhere invisible, or not drawn at all";
}

// Two meshes, and each draws its own quad: a zeroed index re-base still builds two but feeds the second wrong vertices.
TEST(GoldenRender, MultiPrimitiveGltfLoadsAsMultipleMeshes)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride model_override(TWO_PRIMITIVE_MODEL);

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.frustum_culling_enabled = false;// count every mesh, framing aside
    harness.settings.scene.shadows_enabled = false;
    // Face-on to the two quads, red on x in [-1, 0] and green on [0, 1], across the frame's middle.
    constexpr float DISTANCE = 3.0F;
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, DISTANCE));
    harness.camera->set_orientation(-90.0F, 0.0F);

    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost())
      << "Device lost rendering the two-primitive glTF - the split produced an invalid mesh.";

    EXPECT_EQ(harness.feedback.visibility.meshes_total, 2U)
      << "the two-primitive glTF must build two meshes (one per primitive), not one flattened mesh";

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
    ASSERT_FALSE(radiance.empty()) << "the two-primitive glTF captured no frame";

    const glm::dvec4 left =
      mean_hdr_rgba_in_square(radiance, width, card_column(-0.5F, DISTANCE, width, height), height / 2U, 12U);
    const glm::dvec4 right =
      mean_hdr_rgba_in_square(radiance, width, card_column(0.5F, DISTANCE, width, height), height / 2U, 12U);
    GTEST_LOG_(INFO) << "left quad (" << left.r << ", " << left.g << ", " << left.b << "), right quad (" << right.r
                     << ", " << right.g << ", " << right.b << ")";
    // Dominance, not values: the metallic quads show only the sun's specular, whose radiance varies by driver.
    EXPECT_GT(left.r, 2.0 * std::max(left.g, left.b)) << "the left quad, material 0, does not draw red";
    EXPECT_GT(right.g, 2.0 * std::max(right.r, right.b)) << "the right quad, material 1, does not draw green";
}

// textureIDs are model-local, so a second model needs its offset or it samples the first model's slots.
TEST(GoldenRender, SecondModelShadesWithItsOwnTextures)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    harness.useForwardRaster();
    harness.render_frames(WARMUP_FRAMES);

    // Sponza is the one bundled model with texture files; the others would sample the white default.
    const std::string sponza = sceneConfig::resolveModelPath("Models/crytek-sponza/sponza_triag.obj");
    if (!std::filesystem::exists(sponza)) { GTEST_SKIP() << "textured second model not present"; }

    // Sponza spans about +-1800 units; 0.01 fits it next to the rig inside the frame.
    const auto added = harness.renderer->addModel(sponza, glm::scale(glm::mat4(1.0F), glm::vec3(0.01F)));
    ASSERT_TRUE(added.has_value()) << "adding the second model failed";
    harness.render_frames(SETTLE_FRAMES);

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> frame = harness.capture_frame(width, height);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    ASSERT_FALSE(frame.empty());

    // Detail, not colour: the bricks are near-greyscale, but a flat white default has no detail.
    const double detail = detail_fraction(frame, width, height, card_crop(width, height));
    GTEST_LOG_(INFO) << "second-model texture-detail fraction (panel-free crop): " << detail;

    EXPECT_GT(detail, 0.02) << "The added model shows no texture detail - it is sampling the first "
                               "model's (flat white) texture slots.";
}

// gltfpack's EXT_ and KHR_meshopt_compression cubes, decoded by OxidANT, draw as the cube they were packed from.
TEST(GoldenRender, MeshoptCompressedCubesDrawLikeTheirUncompressedOriginal)
{
    SKIP_WITHOUT_GPU();

    const std::string original = Kataglyphis::TestSupport::oxidantGltfFixture("cube.gltf");
    ScopedModelOverride cube(original.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.useForwardRaster();
    harness.render_frames(WARMUP_FRAMES);

    // Load n sits 50 units along x, seen from its +x+y+z corner: the crop holds three faces and their decoded normals.
    constexpr float kSpacing = 50.0F;
    const auto crop_at = [&](float x) {
        harness.camera->set_camera_position(glm::vec3(x + 1.5F, 1.3F, 1.9F));
        harness.camera->set_orientation(-128.3F, -28.2F);
        harness.render_frames(SETTLE_FRAMES);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<uint8_t> frame = harness.capture_frame(width, height);
        std::vector<int> crop;
        if (frame.empty()) { return crop; }
        for (uint32_t y = height / 2U - 60U; y < height / 2U + 60U; ++y) {
            for (uint32_t px = width / 2U - 150U; px < width / 2U + 150U; ++px) {
                const size_t base = (static_cast<size_t>(y) * width + px) * 4U;
                for (size_t channel = 0; channel < 3U; ++channel) { crop.push_back(frame[base + channel]); }
            }
        }
        return crop;
    };
    const auto mean_difference = [](const std::vector<int> &a, const std::vector<int> &b) {
        double sum = 0.0;
        for (size_t i = 0; i < a.size(); ++i) { sum += std::abs(a[i] - b[i]); }
        return sum / static_cast<double>(a.size());
    };

    const std::array<const char *, 3> packed{ "cube_meshopt.glb", "cube_meshopt_filters.glb", "cube_meshopt_khr.glb" };
    const std::vector<int> drawn = crop_at(0.0F);
    const std::vector<int> empty = crop_at(kSpacing * static_cast<float>(packed.size() + 1U));
    ASSERT_FALSE(drawn.empty() || empty.empty());
    const double cover = mean_difference(drawn, empty);
    GTEST_LOG_(INFO) << "the original cube against the empty sky: " << cover;
    ASSERT_GT(cover, 20.0) << "the original cube does not fill the crop - check the framing";

    // All decode to cube.gltf's corners exactly (the round-trip suite), so only rasterization noise may differ.
    constexpr double kLimit = 0.5;
    for (uint32_t index = 1; index <= packed.size(); ++index) {
        const char *name = packed[index - 1U];
        const float x = kSpacing * static_cast<float>(index);
        const glm::mat4 placed = glm::translate(glm::mat4(1.0F), glm::vec3(x, 0.0F, 0.0F));
        ASSERT_EQ(harness.renderer->addModel(Kataglyphis::TestSupport::oxidantGltfFixture(name), placed),
          std::optional<uint32_t>(index))
          << name << " did not load";
        const std::vector<int> compressed = crop_at(x);
        ASSERT_FALSE(compressed.empty());
        const double difference = mean_difference(compressed, drawn);
        GTEST_LOG_(INFO) << name << " against the original: " << difference;
        EXPECT_LT(difference, kLimit) << name << " draws unlike the cube it was packed from";
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// RT/PT see only the acceleration structure, so addModel must rebuild it or the model is invisible to them.
TEST(GoldenRender, AddedModelAppearsInPathTracing)
{
    SKIP_WITHOUT_GPU();

    // The fixture leaves metallicFactor at glTF's default 1, which the Lambertian path tracer renders black.
    const auto card = write_gltf_variant(UV_TRANSFORM_MODEL,
      "kataglyphis_dielectric_uv_card.gltf",
      [](nlohmann::json &gltf) { gltf["materials"][0]["pbrMetallicRoughness"]["metallicFactor"] = 0.0; });
    ASSERT_TRUE(card.has_value()) << "could not write the dielectric twin of " << UV_TRANSFORM_MODEL;

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->tracesRays()) {
        GTEST_SKIP() << "Hardware raytracing unsupported; path tracing unavailable.";
    }

    auto &renderer_vars = harness.settings.renderer;
    renderer_vars.raytracing = false;
    renderer_vars.pathTracing = true;
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    // Three segments show the card as eight do, in half the time: the slab's shadow needs only one to be lit.
    renderer_vars.pathTracingMaxBounces = 3;
    // The control gets the same accumulated history as the capture after the add, so noise reads alike in both.
    renderer_vars.pathTracingSamplesPerPixel = path_traced_samples(8, 2);
    const int history = path_traced_history(60, 8);
    const PathTracedSettle frames = path_traced_settle({ 1, 1 });
    harness.render_frames(frames.warmup + frames.settle + history);

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> before = harness.capture_frame(width, height);
    ASSERT_FALSE(before.empty());

    const auto added = harness.renderer->addModel(card->string(), panel_free_card_placement());
    ASSERT_TRUE(added.has_value()) << "adding the card failed";
    // The AS rebuild resets history; deepen it so noise does not swamp the detail.
    harness.render_frames(frames.settle);
    harness.render_frames(history);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    const std::vector<uint8_t> frame = harness.capture_frame(width, height);
    ASSERT_FALSE(frame.empty());
    ASSERT_EQ(frame.size(), before.size());

    if (const auto dump = antfrastructure::environment::variable("KATAGLYPHIS_MASK_DUMP")) {
        const std::string base = *dump;
        stbi_write_png(
          (base + "-ptadd.png").c_str(), int(width), int(height), 4, frame.data(), static_cast<int>(width) * 4);
    }

    const Crop box = panel_free_card_box(width, height);
    // Under the dim cube map the slab's shadow is lit by interreflection alone; its noise steps stay under 48 levels.
    constexpr double CHECKER_STEP = 48.0;
    const double detail_before = detail_fraction(before, width, height, box, CHECKER_STEP);
    const double detail = detail_fraction(frame, width, height, box, CHECKER_STEP);
    GTEST_LOG_(INFO) << "added-model PT card-box detail fraction: before the add " << detail_before << ", after "
                     << detail;

    // Before the add stands in for a missing AS rebuild. Steps of 6 levels: RTX 2080 0.037 before, 0.328 after (2026-10-01).
    constexpr double DETAIL_THRESHOLD = 0.1;
    EXPECT_LT(detail_before, DETAIL_THRESHOLD) << "the card box already has detail without the card - check framing";
    EXPECT_GT(detail, DETAIL_THRESHOLD)
      << "the runtime-added card is not visible in path tracing - the AS was not rebuilt to include it";
}

namespace {

struct CheckerFractions
{
    double green = 0.0;
    double magenta = 0.0;
};

// cube_textured.gltf's green and magenta cells over the centre crop its front face fills from 2.2 units away.
CheckerFractions cube_checker_fractions(const std::vector<uint8_t> &rgba, uint32_t width, uint32_t height)
{
    size_t green = 0;
    size_t magenta = 0;
    size_t total = 0;
    for (uint32_t y = height / 2U - 150U; y < height / 2U + 150U; ++y) {
        for (uint32_t x = width / 2U - 150U; x < width / 2U + 150U; ++x) {
            const size_t base = (static_cast<size_t>(y) * width + x) * 4U;
            const int red = rgba[base];
            const int grn = rgba[base + 1U];
            if (grn > red + 40) { ++green; }
            if (red > grn + 40) { ++magenta; }
            ++total;
        }
    }
    return { static_cast<double>(green) / static_cast<double>(total),
        static_cast<double>(magenta) / static_cast<double>(total) };
}

}// namespace

// Drivers tolerate a descriptor on the destroyed TLAS, so validation errors are the primary oracle.
TEST(GoldenRender, ReloadedModelIsVisibleInPathTracing)
{
    SKIP_WITHOUT_GPU();

    // A small scene known good in PT; the dinosaur's large BLAS is not what this measures.
    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->tracesRays()) {
        GTEST_SKIP() << "Hardware raytracing unsupported; path tracing unavailable.";
    }

    auto &renderer_vars = harness.settings.renderer;
    auto &scene_vars = harness.settings.scene;
    renderer_vars.raytracing = false;
    renderer_vars.pathTracing = true;
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    harness.render_frames(WARMUP_FRAMES + SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    // A dielectric, so the frame measures the new model shaded; a metal card went black here, the rig still vanished.
    const int reload_index = sceneConfig::modelIndexOf(sceneConfig::getAvailableModelPaths(), DIELECTRIC_CUBE_MODEL);
    ASSERT_GE(reload_index, 0) << DIELECTRIC_CUBE_MODEL << " not found among the scanned models";

    ScopedValidationErrorCounter validation_errors;
    // The same flags the editor's library sets.
    scene_vars.selected_model_index = reload_index;
    scene_vars.model_reload_requested = true;
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    // The cube sits at the origin with the identity; from here its front face fills the image's centre.
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.6F, 2.2F));
    harness.camera->set_orientation(-90.0F, -15.0F);
    harness.render_frames(30);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    EXPECT_EQ(validation_errors.errorCount(), 0)
      << "the reload logged a Vulkan validation error - almost certainly the "
         "raytracing descriptor set still referencing the TLAS the AS rebuild destroyed";

    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<uint8_t> after = harness.capture_frame(width, height);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    ASSERT_FALSE(after.empty());

    // A stale TLAS shows the rig's grey, an empty one sky.
    const CheckerFractions checker = cube_checker_fractions(after, width, height);
    GTEST_LOG_(INFO) << "reloaded cube, centre crop: " << checker.green << " green and " << checker.magenta
                     << " magenta";

    EXPECT_GT(checker.green, 0.05) << "no green checker texels: the reloaded cube is not shaded in path tracing";
    EXPECT_GT(checker.magenta, 0.05) << "no magenta checker texels: the reloaded cube is not shaded in path tracing";
}

// A full rebuild counts two builds for the add and replaces the rig's BLAS; BlasReuse.hpp decides what stays.
TEST(GoldenRender, AddedModelBuildsOnlyItsOwnBlas)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    if (!harness.renderer->supportsHardwareRaytracing()) { GTEST_SKIP() << "Hardware raytracing unsupported."; }

    auto &renderer_vars = harness.settings.renderer;
    auto &scene_vars = harness.settings.scene;
    renderer_vars.raytracing = true;
    renderer_vars.pathTracing = false;
    renderer_vars.rasterizationMode = RasterizationMode::Forward;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    const std::vector<vk::AccelerationStructureKHR> loaded = harness.renderer->bottomLevelHandles();
    ASSERT_EQ(loaded.size(), 1U) << "the loaded rig has no BLAS";
    EXPECT_EQ(harness.renderer->bottomLevelBuildCount(), 1U);

    ScopedValidationErrorCounter validation_errors;
    const glm::mat4 beside = glm::translate(glm::mat4(1.0F), glm::vec3(3.0F, 1.0F, 8.0F));
    ASSERT_TRUE(harness.renderer->addModel(DIELECTRIC_CUBE_MODEL, beside).has_value()) << "adding the cube failed";
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    const std::vector<vk::AccelerationStructureKHR> added = harness.renderer->bottomLevelHandles();
    ASSERT_EQ(added.size(), 2U);
    EXPECT_EQ(harness.renderer->bottomLevelBuildCount(), 2U)
      << "adding one model rebuilt the BLAS of the model already in the scene";
    EXPECT_EQ(added[0], loaded[0]) << "the rig's BLAS was replaced by an addModel";

    // A reload replaces model 0, so neither BLAS may stay: one build, for the reloaded model.
    const int reload_index = sceneConfig::modelIndexOf(sceneConfig::getAvailableModelPaths(), DIELECTRIC_CUBE_MODEL);
    ASSERT_GE(reload_index, 0) << DIELECTRIC_CUBE_MODEL << " not found among the scanned models";
    scene_vars.selected_model_index = reload_index;
    scene_vars.model_reload_requested = true;
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    const std::vector<vk::AccelerationStructureKHR> reloaded = harness.renderer->bottomLevelHandles();
    ASSERT_EQ(reloaded.size(), 1U) << "the reload kept a BLAS of a model the scene no longer holds";
    EXPECT_EQ(harness.renderer->bottomLevelBuildCount(), 3U);

    // The next add appends to the reloaded scene, not to the BLAS the reload discarded.
    ASSERT_TRUE(harness.renderer->addModel(MASK_CARD_MODEL, beside).has_value()) << "adding the card failed";
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());

    const std::vector<vk::AccelerationStructureKHR> appended = harness.renderer->bottomLevelHandles();
    ASSERT_EQ(appended.size(), 2U);
    EXPECT_EQ(harness.renderer->bottomLevelBuildCount(), 4U);
    EXPECT_EQ(appended[0], reloaded[0]) << "the reloaded cube's BLAS was replaced by an addModel";
    EXPECT_EQ(validation_errors.errorCount(), 0) << "a traced frame or an AS build logged an error";
}

// Model 0 has two meshes and one texture, so the second model's hits need its mesh base and its texture offset.
TEST(GoldenRender, TracedSecondModelResolvesItsOwnMeshAndTextures)
{
    SKIP_WITHOUT_GPU();

    // The second primitive makes the cube's mesh base 2 against an instance index of 1; the grey texel fills slot 0.
    const auto first = write_gltf_variant(DIELECTRIC_CUBE_MODEL, "kataglyphis_grey_two_mesh_cube.gltf", [](auto &gltf) {
        gltf["images"][0]["uri"] = GREY_PNG;
        gltf["meshes"][0]["primitives"].push_back(gltf["meshes"][0]["primitives"][0]);
    });
    ASSERT_TRUE(first.has_value()) << "could not write the grey two-mesh cube";

    ScopedModelOverride first_model(first->string().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "Hardware raytracing unsupported."; }

    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.pathTracingSamplesPerPixel = 2;
    renderer_vars.pathTracingMaxBounces = 2;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_EQ(harness.scene->getMeshCountPerModel(), (std::vector<uint32_t>{ 2U }))
      << "the first cube is not two meshes";
    ASSERT_EQ(harness.scene->getTextureCount(0), 1U) << "the first cube must own texture slot 0";

    // Far enough along +X that the first cube stays out of the frame.
    const glm::mat4 placement = glm::translate(glm::mat4(1.0F), glm::vec3(10.0F, 0.0F, 0.0F));
    ASSERT_TRUE(harness.renderer->addModel(DIELECTRIC_CUBE_MODEL, placement).has_value()) << "adding the cube failed";
    harness.camera->set_camera_position(glm::vec3(10.0F, 0.6F, 2.2F));
    harness.camera->set_orientation(-90.0F, -15.0F);

    const auto measure = [&](const char *mode, int frames) {
        harness.render_frames(frames);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<uint8_t> frame = harness.capture_frame(width, height);
        EXPECT_FALSE(harness.renderer->hasDeviceLost());
        if (frame.empty()) { return CheckerFractions{}; }
        const CheckerFractions checker = cube_checker_fractions(frame, width, height);
        GTEST_LOG_(INFO) << mode << ": second cube, centre crop: " << checker.green << " green and " << checker.magenta
                         << " magenta";
        return checker;
    };

    const CheckerFractions forward = measure("forward", SETTLE_FRAMES);
    ASSERT_GT(forward.green, 0.05) << "the forward frame shows no green checker - check the framing";
    ASSERT_GT(forward.magenta, 0.05) << "the forward frame shows no magenta checker - check the framing";

    renderer_vars.raytracing = true;
    const CheckerFractions traced = measure("ray traced", SETTLE_FRAMES);
    EXPECT_GT(traced.green, 0.05) << "ray traced: the second cube shades with the first's grey - its object index "
                                     "lost InstanceID()'s mesh base, or its texture its offset";
    EXPECT_GT(traced.magenta, 0.05) << "ray traced: the second cube's magenta checker cells are missing";

    renderer_vars.raytracing = false;
    renderer_vars.pathTracing = true;
    const CheckerFractions path_traced = measure("path traced", 8);
    EXPECT_GT(path_traced.green, 0.05) << "path traced: the second cube shades with the first's grey - its object "
                                          "index lost CommittedInstanceID()'s mesh base, or its texture its offset";
    EXPECT_GT(path_traced.magenta, 0.05) << "path traced: the second cube's magenta checker cells are missing";
}

namespace {

using Kataglyphis::AnimationClock;

// OxidANT's fixture: a clip slides, bends and morphs a mesh each and moves a lamp; the second mirrors the sliding cube.
const std::string &moving_parts()
{
    static const std::string path = Kataglyphis::TestSupport::oxidantGltfFixture("moving_parts.gltf");
    return path;
}

// Each part at its furthest, on keys of the first clip; the second clip before and after its mirror.
constexpr AnimationClock kPosed{ .clip = 0, .playing = false, .speed = 1.0F, .timeS = 1.0F };
constexpr AnimationClock kUnmirrored{ .clip = 1, .playing = false, .speed = 1.0F, .timeS = 0.25F };
constexpr AnimationClock kMirrored{ .clip = 1, .playing = false, .speed = 1.0F, .timeS = 0.75F };

// The fixture without its clips, its nodes and weights stored where the first clip has them at kPosed.
std::optional<GltfVariant> moving_parts_stored_posed()
{
    return GltfVariant::create(moving_parts(), "moving_parts_posed.gltf", [](nlohmann::json &gltf) {
        const float half_turn = glm::radians(-60.0F) * 0.5F;
        gltf["nodes"][1]["translation"] = { -1.5, 0.7, 0.0 };
        gltf["nodes"][4]["rotation"] = { 0.0, 0.0, std::sin(half_turn), std::cos(half_turn) };
        gltf["meshes"][3]["weights"] = { 1.0, 0.5 };
        gltf["nodes"][6]["translation"] = { 1.5, 1.8, 1.5 };
        gltf.erase("animations");
    });
}

enum class DrawnMode : std::uint8_t { Forward, Deferred, RayTraced, PathTraced };

struct NamedMode
{
    DrawnMode mode;
    const char *name;
};

// Raster alone on a device that traces nothing.
std::vector<NamedMode> drawable_modes(const EngineHarness &harness)
{
    std::vector<NamedMode> modes{ { DrawnMode::Forward, "forward" }, { DrawnMode::Deferred, "deferred" } };
    if (harness.renderer->tracesRays()) {
        modes.push_back({ DrawnMode::RayTraced, "ray traced" });
        modes.push_back({ DrawnMode::PathTraced, "path traced" });
    }
    return modes;
}

void draw_in(EngineHarness &harness, DrawnMode mode)
{
    auto &vars = harness.useForwardRaster();
    if (mode == DrawnMode::Deferred) { vars.rasterizationMode = RasterizationMode::Deferred; }
    vars.raytracing = mode == DrawnMode::RayTraced;
    vars.pathTracing = mode == DrawnMode::PathTraced;
    vars.pathTracingSamplesPerPixel = 4;
    vars.pathTracingMaxBounces = 2;
}

// Radiance of `mode` with the scene at `clock`; the path tracer starts over, so two captures hold the same samples.
std::vector<float> capture_at(EngineHarness &harness, DrawnMode mode, const AnimationClock &clock)
{
    draw_in(harness, mode);
    harness.settings.scene.animation = clock;
    harness.render_frames(SETTLE_FRAMES);
    harness.settings.renderer.pathTracingRestartRequested = true;
    uint32_t width = 0;
    uint32_t height = 0;
    return harness.capture_hdr_frame(width, height);
}

// How far two pictures lie apart as the display shows them, over all pixels.
double shown_distance(const std::vector<float> &a, const std::vector<float> &b)
{
    if (a.empty() || a.size() != b.size()) { return 1.0; }
    const auto shown = [](const std::vector<float> &hdr, std::size_t i) {
        const glm::dvec3 rgb(hdr[i], hdr[i + 1U], hdr[i + 2U]);
        return rgb / (1.0 + glm::dot(rgb, glm::dvec3(0.2126, 0.7152, 0.0722)));
    };
    double squares = 0.0;
    for (std::size_t i = 0; i + 3U < a.size(); i += 4U) {
        const glm::dvec3 off = shown(a, i) - shown(b, i);
        squares += glm::dot(off, off);
    }
    return std::sqrt(squares / static_cast<double>(a.size() / 4U));
}

}// namespace

// The mean follows what a clip skins, morphs and turns: mid-clip it lies nearer the held pose's mean than one frame.
TEST(GoldenRender, TemporalAaKeepsAPlayingClipsEdgesSmooth)
{
    SKIP_WITHOUT_GPU();
    // Without lights, as a moving part's shadow has no motion of its own and the traced mode draws it at every setting.
    const std::optional<GltfVariant> unlit =
      GltfVariant::create(moving_parts(), "moving_parts_without_lights.gltf", [](nlohmann::json &gltf) {
          for (nlohmann::json &node : gltf["nodes"]) { node.erase("extensions"); }
      });
    ASSERT_TRUE(unlit.has_value()) << "could not write the twin of " << moving_parts() << " without lights";
    ScopedModelOverride scene(unlit->string().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.settings.renderer;
    harness.settings.scene.directional_light_radiance = 0.0F;
    ScopedValidationErrorCounter validation_errors;
    constexpr int kSteps = 40;
    const auto at_step = [](int step) {
        return AnimationClock{ .clip = 0,
            .playing = false,
            .speed = 1.0F,
            .timeS = kPosed.timeS - 0.01F * static_cast<float>(kSteps - step) };
    };
    const auto capture = [&harness] {
        uint32_t width = 0;
        uint32_t height = 0;
        return harness.capture_hdr_frame(width, height);
    };
    for (const NamedMode &drawn : drawable_modes(harness)) {
        if (drawn.mode == DrawnMode::PathTraced) { continue; }
        draw_in(harness, drawn.mode);
        renderer_vars.temporal_aa = false;
        harness.settings.scene.animation = kPosed;
        harness.render_frames(SETTLE_FRAMES);
        const std::vector<float> single = capture();
        renderer_vars.temporal_aa = true;
        harness.render_frames(70);
        const std::vector<float> held = capture();
        for (int step = 0; step < kSteps; ++step) {
            harness.settings.scene.animation = at_step(step);
            harness.render_frame();
        }
        harness.settings.scene.animation = kPosed;
        const std::vector<float> playing = capture();
        renderer_vars.temporal_aa = false;
        const double alone = shown_distance(single, held);
        const double moving = shown_distance(playing, held);
        GTEST_LOG_(INFO) << drawn.name << ": mid-clip the mean strays " << moving << ", one frame " << alone;
        EXPECT_GT(alone, 0.001) << drawn.name << ": one frame is smooth already, so the measure sees no mean";
        EXPECT_LT(moving, 0.8 * alone) << drawn.name;
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation_errors.errorCount(), 0) << "the motion picture of a clip logged a validation error";
}

// The control is a still file the loader bakes; the pose pass must put each vertex, normal, light and triangle there.
TEST(GoldenRender, AnAnimatedSceneDrawsAsTheFileStoredAtThatPoseInEveryMode)
{
    SKIP_WITHOUT_GPU();
    const std::optional<GltfVariant> stored = moving_parts_stored_posed();
    ASSERT_TRUE(stored.has_value()) << "could not write the posed twin of " << moving_parts();

    ScopedModelOverride scene(moving_parts().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    ASSERT_EQ(harness.feedback.animationClips.size(), 2U) << "the fixture's clips did not reach the editor";
    const std::vector<NamedMode> modes = drawable_modes(harness);
    ScopedValidationErrorCounter validation_errors;

    std::vector<std::vector<float>> unposed;
    std::vector<std::vector<float>> posed;
    // The start pose first, so each mode's capture follows a move of its own.
    for (const NamedMode &drawn : modes) {
        unposed.push_back(capture_at(harness, drawn.mode, AnimationClock{ .playing = false }));
        posed.push_back(capture_at(harness, drawn.mode, kPosed));
    }
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost posing the scene.";

    harness.scene->beginModelReplaceAsync(stored->string());
    harness.render_frames(1);
    ASSERT_TRUE(harness.feedback.animationClips.empty()) << "the still twin did not replace the animated scene";
    for (std::size_t i = 0; i < modes.size(); ++i) {
        const std::vector<float> control = capture_at(harness, modes[i].mode, AnimationClock{});
        const double off = differing_share(posed[i], control);
        const double moved = differing_share(unposed[i], control);
        GTEST_LOG_(INFO) << modes[i].name << ": " << off << " of the pixels differ from the stored pose, " << moved
                         << " do before the clip moves";
        EXPECT_LT(off, 0.004) << modes[i].name << " draws the posed scene unlike the file stored at that pose";
        EXPECT_GT(moved, 0.05) << modes[i].name << " cannot tell the pose from the start: the control shows nothing";
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation_errors.errorCount(), 0) << "posing or replacing the scene logged a validation error";
}

// The fog lies in the files' box: in the posed meshes' it would breathe with a clip, and with it all that stands still.
TEST(GoldenRender, TheFogStaysWhereItIsWhileAClipPlays)
{
    SKIP_WITHOUT_GPU();
    ScopedModelOverride scene(moving_parts().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    // A moving part's shadow would cross what stands still.
    harness.settings.scene.shadows_enabled = false;
    const auto start_and_posed = [&harness] {
        return std::array{ capture_at(harness, DrawnMode::Forward, AnimationClock{ .playing = false }),
            capture_at(harness, DrawnMode::Forward, kPosed) };
    };
    const auto clear = start_and_posed();
    harness.settings.scene.fog_enabled = true;
    const auto foggy = start_and_posed();
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    ASSERT_FALSE(clear[0].empty()) << "no frame was captured";
    const auto same = [](const std::vector<float> &a, const std::vector<float> &b, std::size_t pixel) {
        return a[pixel * 4U] == b[pixel * 4U] && a[pixel * 4U + 1U] == b[pixel * 4U + 1U]
               && a[pixel * 4U + 2U] == b[pixel * 4U + 2U];
    };
    std::size_t still = 0;
    std::size_t fogged = 0;
    std::size_t breathing = 0;
    const std::size_t pixels = clear[0].size() / 4U;
    for (std::size_t pixel = 0; pixel < pixels; ++pixel) {
        if (!same(clear[0], clear[1], pixel)) { continue; }
        ++still;
        fogged += same(clear[0], foggy[0], pixel) ? 0U : 1U;
        breathing += same(foggy[0], foggy[1], pixel) ? 0U : 1U;
    }
    GTEST_LOG_(INFO) << still << " of " << pixels << " pixels stand still, " << fogged << " of them in fog, "
                     << breathing << " change with the clip";
    EXPECT_GT(still, pixels / 4U);
    EXPECT_LT(still, pixels) << "the clip moves nothing, so the test measures nothing";
    EXPECT_GT(fogged, still / 2U) << "hardly any fog in view, so the test measures nothing";
    // A part that moves within its own colour changes a few pixels' depth alone.
    EXPECT_LT(breathing, still / 1000U) << "the fog follows the clip";
}

// Deferred rebuilds positions from depth: between the framing's planes, one from 0 to 1 left stripes on the lit faces.
TEST(GoldenRender, DeferredLightsAFramedSceneAsForwardDoes)
{
    SKIP_WITHOUT_GPU();
    ScopedModelOverride scene(moving_parts().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.camera->set_camera_position(glm::vec3(0.0F, 1.5F, 7.0F));
    harness.camera->set_orientation(-90.0F, -10.0F);
    harness.camera->set_near_plane(0.0004F);
    harness.camera->set_far_plane(20.0F);
    const std::vector<float> forward = capture_at(harness, DrawnMode::Forward, kPosed);
    const std::vector<float> deferred = capture_at(harness, DrawnMode::Deferred, kPosed);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    const double off = differing_share(forward, deferred);
    GTEST_LOG_(INFO) << off << " of the pixels differ between the raster paths";
    EXPECT_LT(off, 0.002) << "deferred shades a framed scene unlike forward";
}

// A cube mirrored through its middle is the same cube, so only a winding that was not mirrored with it shows.
TEST(GoldenRender, AMeshAClipMirrorsKeepsItsFrontFacesInEveryMode)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride scene(moving_parts().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    // The slider is the one mesh a clip mirrors; its number goes with whether the device shares repeated meshes.
    const auto mirrored_meshes = [&harness] {
        return std::ranges::count_if(
          harness.scene->getObjectDescriptions(), [](const auto &mesh) { return mesh.winding != 0U; });
    };
    ScopedValidationErrorCounter validation_errors;
    for (const NamedMode &drawn : drawable_modes(harness)) {
        const std::vector<float> before = capture_at(harness, drawn.mode, kUnmirrored);
        ASSERT_EQ(mirrored_meshes(), 0);
        const std::vector<float> after = capture_at(harness, drawn.mode, kMirrored);
        ASSERT_EQ(mirrored_meshes(), 1) << "the clip did not mirror the cube";
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        const double off = differing_share(before, after);
        GTEST_LOG_(INFO) << drawn.name << ": " << off << " of the pixels change when the cube is mirrored";
        // The cube covers about 2 % of the frame.
        EXPECT_LT(off, 0.002) << drawn.name << " shows the mirrored cube from its inside";
    }
    EXPECT_EQ(validation_errors.errorCount(), 0) << "mirroring a mesh logged a validation error";
}

// The same for a skin of two cubes of which the clip mirrors one's joint: no winding holds for the whole mesh.
TEST(GoldenRender, AJointAClipMirrorsKeepsItsFrontFacesInEveryMode)
{
    SKIP_WITHOUT_GPU();

    const std::string single_sided = Kataglyphis::TestSupport::oxidantGltfFixture("skinned_mirroring.gltf");
    const std::optional<GltfVariant> double_sided = GltfVariant::create(single_sided,
      "skinned_mirroring_double_sided.gltf",
      [](nlohmann::json &gltf) { gltf["materials"][0]["doubleSided"] = true; });
    ASSERT_TRUE(double_sided.has_value()) << "could not write the double-sided twin of " << single_sided;

    for (const std::string &path : { single_sided, double_sided->path().string() }) {
        ScopedModelOverride scene(path.c_str());
        EngineHarness harness;
        SKIP_WITHOUT_FRAME_CAPTURE(harness);
        ScopedValidationErrorCounter validation_errors;
        harness.camera->set_camera_position(glm::vec3(0.0F, 0.6F, 4.0F));
        harness.camera->set_orientation(-90.0F, -8.0F);
        AnimationClock clock{ .clip = 0, .playing = false, .speed = 1.0F, .timeS = 0.25F };
        for (const NamedMode &drawn : drawable_modes(harness)) {
            clock.timeS = 0.25F;
            const std::vector<float> before = capture_at(harness, drawn.mode, clock);
            ASSERT_EQ(harness.scene->getObjectDescriptions()[0].winding, 0U);
            clock.timeS = 0.75F;
            const std::vector<float> after = capture_at(harness, drawn.mode, clock);
            ASSERT_EQ(harness.scene->getObjectDescriptions()[0].winding, 2U) << "the clip did not mirror one joint";
            ASSERT_FALSE(harness.renderer->hasDeviceLost());
            const double off = differing_share(before, after);
            GTEST_LOG_(INFO) << path << ", " << drawn.name << ": " << off << " of the pixels change";
            EXPECT_LT(off, 0.002) << drawn.name << " shows the mirrored cube from its inside";
        }
        EXPECT_EQ(validation_errors.errorCount(), 0) << "mirroring a joint logged a validation error";
    }
}

namespace {

// OxidANT's scene whose nodes and EXT_mesh_gpu_instancing use a mesh again, mirrored and stretched ones among them.
const std::string &instanced_props()
{
    static const std::string path = Kataglyphis::TestSupport::oxidantGltfFixture("instanced_props.gltf");
    return path;
}

// The fixture's own camera, which a replace returns to.
void look_at_the_props(EngineHarness &harness)
{
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.3F, 5.5F));
    harness.camera->set_orientation(-90.0F, 0.0F);
    harness.camera->set_far_plane(40.0F);
    harness.camera->set_fixed_pose(harness.camera->pose(harness.camera->fixed_pose().shadowDistance));
}

void take_view(EngineHarness &harness, const Kataglyphis::CameraPose &view)
{
    harness.camera->apply_pose(view);
    harness.settings.scene.shadow_distance = view.shadowDistance;
}

// Loads `path` in place of the scene but keeps the view, and returns the one the load framed.
Kataglyphis::CameraPose replace_scene(EngineHarness &harness, const std::string &path, bool shared)
{
    const Kataglyphis::CameraPose view = harness.camera->pose(harness.settings.scene.shadow_distance);
    harness.scene->setMeshSharing(shared);
    harness.scene->beginModelReplaceAsync(path);
    harness.render_frames(SETTLE_FRAMES);
    const Kataglyphis::CameraPose framed = harness.camera->pose(harness.settings.scene.shadow_distance);
    take_view(harness, view);
    return framed;
}

// The cube at `side` times `side` places in front of a camera at the origin's height, each a node of its own.
std::optional<GltfVariant> write_cube_grid(int side)
{
    return GltfVariant::create(
      Kataglyphis::TestSupport::oxidantGltfFixture("cube.gltf"), "cube_grid.gltf", [side](nlohmann::json &gltf) {
          nlohmann::json nodes = nlohmann::json::array();
          nlohmann::json names = nlohmann::json::array();
          for (int row = 0; row < side; ++row) {
              for (int column = 0; column < side; ++column) {
                  const double across = 1.5 * (column - 0.5 * (side - 1));
                  nodes.push_back({ { "mesh", 0 }, { "translation", { across, 0.0, -1.5 * row } } });
                  names.push_back(names.size());
              }
          }
          gltf["nodes"] = nodes;
          gltf["scenes"][0]["nodes"] = names;
      });
}

}// namespace

// The control has every place's vertices stored in the model's space: a wrong place, side, normal or shadow shows.
TEST(GoldenRender, MeshesSharedByTheirPlacesDrawAsTheirCopiesInEveryMode)
{
    SKIP_WITHOUT_GPU();
    const ScopedModelOverride scene(instanced_props().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    look_at_the_props(harness);
    harness.render_frames(SETTLE_FRAMES);
    std::vector<NamedMode> modes = drawable_modes(harness);
    // Which paths meet glass goes with the mesh's number, and a copy has another: the path tracer gets solid panes.
    std::erase_if(modes, [](const NamedMode &drawn) { return drawn.mode == DrawnMode::PathTraced; });
    ScopedValidationErrorCounter validation_errors;

    struct Moment
    {
        const char *name;
        AnimationClock clock;
        float turn;
    };
    const std::array<Moment, 3> moments{ { { "at rest", AnimationClock{ .playing = false }, 0.0F },
      { "mid-clip", kPosed, 0.0F },
      { "turned by the editor", kPosed, 35.0F } } };
    const auto capture_all = [&](std::span<const NamedMode> drawn_modes, std::span<const Moment> when) {
        std::vector<std::vector<float>> frames;
        for (const Moment &moment : when) {
            harness.settings.scene.model_rotation[1] = moment.turn;
            harness.settings.scene.model_position[1] = moment.turn * 0.01F;
            harness.settings.scene.model_transform_changed = true;
            harness.render_frame();
            harness.settings.scene.model_transform_changed = false;
            for (const NamedMode &drawn : drawn_modes) {
                frames.push_back(capture_at(harness, drawn.mode, moment.clock));
            }
        }
        return frames;
    };
    const auto expect_alike = [&moments](std::span<const NamedMode> drawn_modes,
                                const std::vector<std::vector<float>> &places,
                                const std::vector<std::vector<float>> &copies) {
        for (std::size_t m = 0; m < moments.size(); ++m) {
            for (std::size_t i = 0; i < drawn_modes.size(); ++i) {
                const std::size_t frame = (m * drawn_modes.size()) + i;
                const double off = differing_share(places[frame], copies[frame]);
                const std::string what = std::string(drawn_modes[i].name) + ", " + moments[m].name;
                GTEST_LOG_(INFO) << what << ": " << off << " of the pixels differ";
                EXPECT_LT(off, 0.004) << what << ": shared places draw unlike copies";
            }
        }
    };

    if (!harness.renderer->supportsHardwareRaytracing()) {
        EXPECT_EQ(harness.scene->getMeshCount(0), 21U) << "without buffer addresses every place keeps its copy";
        GTEST_SKIP() << "Without buffer addresses no mesh is shared.";
    }
    ASSERT_EQ(harness.scene->getMeshCount(0), 12U) << "the scene's repeated meshes were not shared";
    const auto shared = capture_all(modes, moments);
    const Kataglyphis::CameraPose view = harness.camera->pose(harness.settings.scene.shadow_distance);
    const Kataglyphis::CameraPose framed =
      replace_scene(harness, Kataglyphis::TestSupport::oxidantGltfFixture("copied_props.gltf"), false);
    ASSERT_EQ(harness.scene->getMeshCount(0), 21U) << "the control shares its meshes too";
    const auto copied = capture_all(modes, moments);
    expect_alike(modes, shared, copied);

    // Why the view is kept: other planes and another shadow distance move every cascade's texels, which no ray sees.
    GTEST_LOG_(INFO) << "planes " << view.nearPlane << " to " << view.farPlane << ", shadows to " << view.shadowDistance
                     << "; the load framed " << framed.nearPlane << " to " << framed.farPlane << ", "
                     << framed.shadowDistance;
    take_view(harness, framed);
    const auto reframed = capture_all(modes, std::span(moments).first(1));
    take_view(harness, view);
    for (std::size_t i = 0; i < modes.size(); ++i) {
        GTEST_LOG_(INFO) << modes[i].name
                         << ", copies under the framed view: " << differing_share(reframed[i], copied[i])
                         << " of the pixels differ";
    }

    // What the measure makes of one of the places without its mirror and stretch, and of the clip.
    const std::optional<GltfVariant> plain = GltfVariant::create(
      instanced_props(), "plain_props.gltf", [](nlohmann::json &gltf) { gltf["nodes"][2].erase("scale"); });
    ASSERT_TRUE(plain.has_value()) << "could not write the twin of " << instanced_props() << " without a mirror";
    replace_scene(harness, plain->string(), true);
    const auto unmirrored = capture_all(std::span(modes).first(1), std::span(moments).first(1));
    const double other_place = differing_share(unmirrored[0], copied[0]);
    const double other_pose = differing_share(shared[0], copied[modes.size()]);
    GTEST_LOG_(INFO) << "without one mirror " << other_place << ", at another time " << other_pose;
    EXPECT_GT(other_place, 0.01) << "a wrong place would not show";
    EXPECT_GT(other_pose, 0.01) << "a wrong pose would not show";

    if (harness.renderer->tracesRays()) {
        const auto without_glass = [](nlohmann::json &gltf) {
            for (nlohmann::json &material : gltf["materials"]) {
                if (material.value("alphaMode", "") == "BLEND") { material.erase("alphaMode"); }
            }
        };
        const std::optional<GltfVariant> solid =
          GltfVariant::create(instanced_props(), "solid_props.gltf", without_glass);
        const std::optional<GltfVariant> solid_copies = GltfVariant::create(
          Kataglyphis::TestSupport::oxidantGltfFixture("copied_props.gltf"), "solid_copies.gltf", without_glass);
        ASSERT_TRUE(solid.has_value() && solid_copies.has_value()) << "could not write the twins with solid panes";
        const std::array<NamedMode, 1> paths{ { { DrawnMode::PathTraced, "path traced" } } };
        replace_scene(harness, solid->string(), true);
        ASSERT_EQ(harness.scene->getMeshCount(0), 12U) << "the solid twin's repeated meshes were not shared";
        const auto shared_paths = capture_all(paths, moments);
        replace_scene(harness, solid_copies->string(), false);
        ASSERT_EQ(harness.scene->getMeshCount(0), 21U) << "the solid control shares its meshes too";
        expect_alike(paths, shared_paths, capture_all(paths, moments));
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation_errors.errorCount(), 0) << "a shared mesh's draws or builds logged an error";
}

// Each place is an instance of the TLAS. The sun is a point here, so its traced shadows hold no noise to compare.
TEST(GoldenRender, PlacesCastTheTracedShadowsOfTheirCopies)
{
    SKIP_WITHOUT_GPU();
    const ScopedModelOverride scene(instanced_props().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->supportsHardwareRaytracing()) { GTEST_SKIP() << "Hardware raytracing unsupported."; }
    look_at_the_props(harness);
    harness.settings.renderer.traced_shadows = true;
    auto &shadows = harness.settings.scene.shadows_enabled;
    ScopedValidationErrorCounter validation_errors;
    const auto capture = [&](bool shadowed) {
        shadows = shadowed;
        return capture_at(harness, DrawnMode::Deferred, kPosed);
    };
    const std::vector<float> shared = capture(true);
    const std::vector<float> unshadowed = capture(false);
    shadows = true;
    replace_scene(harness, Kataglyphis::TestSupport::oxidantGltfFixture("copied_props.gltf"), false);
    const std::vector<float> copied = capture(true);
    const double in_shadow = differing_share(shared, unshadowed);
    const double off = differing_share(shared, copied);
    GTEST_LOG_(INFO) << in_shadow << " of the pixels are in shadow, " << off << " differ from the copies'";
    EXPECT_GT(in_shadow, 0.01) << "no place's shadow is in view; the test measures nothing";
    EXPECT_LT(off, 0.004) << "a place casts another shadow than its copy";
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation_errors.errorCount(), 0) << "the traced shadows logged an error";
}

// 1089 places are past what one vkCmdUpdateBuffer holds (1024 instances), so the move takes two.
TEST(GoldenRender, AMeshOfManyPlacesIsStoredBuiltAndDrawnOnce)
{
    SKIP_WITHOUT_GPU();
    constexpr unsigned int kPlaces = 33U * 33U;
    const std::optional<GltfVariant> grid = write_cube_grid(33);
    ASSERT_TRUE(grid.has_value()) << "could not write the grid of cubes";
    const std::string grid_path = grid->string();
    const ScopedModelOverride scene(grid_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.camera->set_camera_position(glm::vec3(0.0F, 3.0F, 6.0F));
    harness.camera->set_orientation(-90.0F, -15.0F);
    harness.camera->set_fixed_pose(harness.camera->pose(harness.camera->fixed_pose().shadowDistance));
    harness.render_frames(SETTLE_FRAMES);
    const bool traces = harness.renderer->supportsHardwareRaytracing();
    ScopedValidationErrorCounter validation_errors;

    struct Seen
    {
        std::vector<std::vector<float>> frames;
        unsigned int drawn = 0;
        unsigned int calls = 0;
    };
    const auto turn_to = [&harness](float degrees) {
        harness.settings.scene.model_rotation[1] = degrees;
        harness.settings.scene.model_transform_changed = true;
        harness.render_frame();
        harness.settings.scene.model_transform_changed = false;
    };
    const auto look = [&](unsigned int meshes) {
        Seen seen;
        const auto &visibility = harness.feedback.visibility;
        EXPECT_EQ(harness.scene->getMeshCount(0), meshes);
        turn_to(0.0F);
        harness.settings.renderer.frustum_culling_enabled = false;
        seen.frames.push_back(capture_at(harness, DrawnMode::Forward, AnimationClock{}));
        EXPECT_EQ(visibility.meshes_total, kPlaces);
        EXPECT_EQ(visibility.meshes_drawn, kPlaces);
        EXPECT_EQ(visibility.mesh_draw_calls, meshes);
        EXPECT_EQ(visibility.shadow_casters_drawn, kPlaces);
        EXPECT_EQ(harness.renderer->cascadeDrawCalls(), meshes);
        harness.settings.renderer.frustum_culling_enabled = true;
        seen.frames.push_back(capture_at(harness, DrawnMode::Forward, AnimationClock{}));
        EXPECT_EQ(visibility.meshes_total, kPlaces);
        seen.drawn = visibility.meshes_drawn;
        seen.calls = visibility.mesh_draw_calls;
        if (!traces) { return seen; }

        seen.frames.push_back(capture_at(harness, DrawnMode::RayTraced, AnimationClock{}));
        EXPECT_EQ(harness.renderer->bottomLevelHandles().size(), 1U);
        EXPECT_EQ(harness.renderer->accelerationStructures().getTlasInstanceCount(), meshes == 1U ? kPlaces : 1U);
        const std::uint64_t builds = harness.renderer->topLevelBuildCount();
        const std::uint64_t updates = harness.renderer->topLevelUpdateCount();
        turn_to(20.0F);
        seen.frames.push_back(capture_at(harness, DrawnMode::RayTraced, AnimationClock{}));
        EXPECT_EQ(harness.renderer->topLevelBuildCount(), builds) << "a move built the TLAS again";
        EXPECT_GT(harness.renderer->topLevelUpdateCount(), updates);
        return seen;
    };
    const Seen shared = look(1U);
    replace_scene(harness, grid_path, false);
    const Seen copied = look(kPlaces);

    ASSERT_EQ(shared.frames.size(), copied.frames.size());
    for (std::size_t i = 0; i < shared.frames.size(); ++i) {
        EXPECT_LT(differing_share(shared.frames[i], copied.frames[i]), 0.004) << "frame " << i;
    }
    EXPECT_LT(differing_share(shared.frames[0], shared.frames[1]), 1e-6) << "culling took a cube in view";
    if (traces) {
        EXPECT_GT(differing_share(shared.frames[2], shared.frames[3]), 0.02) << "the move did not reach the TLAS";
    }
    GTEST_LOG_(INFO) << shared.drawn << " of " << kPlaces << " cubes in view, in " << shared.calls << " draws; "
                     << copied.drawn << " as copies";
    // A place is culled by its own box, not by the grid's.
    EXPECT_EQ(shared.drawn, copied.drawn);
    EXPECT_LT(shared.drawn, kPlaces);
    EXPECT_GT(shared.drawn, 0U);
    EXPECT_LT(shared.calls * 4U, shared.drawn);
    harness.settings.scene.shadows_enabled = false;
    draw_in(harness, DrawnMode::Forward);
    harness.render_frame();
    EXPECT_EQ(harness.renderer->cascadeDrawCalls(), 0U) << "a frame without shadows tells of the last one's draws";
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation_errors.errorCount(), 0) << "a mesh of many places logged an error";
}

// Two meshes used once each: no buffer of places, a draw a mesh and one BLAS for both, as before meshes were shared.
TEST(GoldenRender, AStillSceneWithoutRepeatsHoldsNoPlaces)
{
    SKIP_WITHOUT_GPU();
    const ScopedModelOverride scene(Kataglyphis::TestSupport::oxidantGltfFixture("cube_on_plane.gltf").c_str());
    EngineHarness harness;
    harness.settings.renderer.frustum_culling_enabled = false;
    harness.useForwardRaster();
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_EQ(harness.scene->getMeshCount(0), 2U);
    for (std::size_t mesh = 0; mesh < 2U; ++mesh) {
        EXPECT_TRUE(harness.scene->findModel(0)->getMesh(mesh)->getInstances().places.empty()) << "mesh " << mesh;
    }
    EXPECT_EQ(harness.feedback.visibility.mesh_draw_calls, 2U);
    EXPECT_EQ(harness.feedback.visibility.meshes_drawn, 2U);
    if (!harness.renderer->supportsHardwareRaytracing()) { return; }
    EXPECT_EQ(harness.renderer->bottomLevelHandles().size(), 1U);
    EXPECT_EQ(harness.renderer->accelerationStructures().getTlasInstanceCount(), 1U);
}

// The motion picture must find where each place was: a place drawn at the model's matrix would leave trails.
TEST(GoldenRender, TemporalAaKeepsSlidingPlacesEdgesSmooth)
{
    SKIP_WITHOUT_GPU();
    // Without the panes, as glass has no motion of its own.
    const std::optional<GltfVariant> opaque = GltfVariant::create(instanced_props(),
      "opaque_props.gltf",
      [](nlohmann::json &gltf) { gltf["scenes"][0]["nodes"] = { 0, 1, 2, 3, 6, 7, 8, 9 }; });
    ASSERT_TRUE(opaque.has_value()) << "could not write the twin of " << instanced_props() << " without glass";
    const std::string opaque_path = opaque->string();
    const ScopedModelOverride scene(opaque_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    look_at_the_props(harness);
    // The lamp slides with the model, the sun does not.
    harness.settings.scene.directional_light_radiance = 0.0F;
    auto &renderer_vars = harness.settings.renderer;
    auto &scene_vars = harness.settings.scene;
    ScopedValidationErrorCounter validation_errors;
    constexpr int kSteps = 40;
    const auto slide_to = [&](int step) {
        scene_vars.model_position[0] = 0.0025F * static_cast<float>(step);
        scene_vars.model_transform_changed = true;
        harness.render_frame();
        scene_vars.model_transform_changed = false;
    };
    const auto capture = [&harness] {
        uint32_t width = 0;
        uint32_t height = 0;
        return harness.capture_hdr_frame(width, height);
    };
    struct Strayed
    {
        double alone = 0.0;
        double sliding = 0.0;
    };
    const auto measure = [&](DrawnMode mode) {
        draw_in(harness, mode);
        renderer_vars.temporal_aa = false;
        slide_to(kSteps);
        harness.render_frames(SETTLE_FRAMES);
        const std::vector<float> single = capture();
        renderer_vars.temporal_aa = true;
        harness.render_frames(70);
        const std::vector<float> held = capture();
        for (int step = 0; step <= kSteps; ++step) { slide_to(step); }
        const std::vector<float> sliding = capture();
        renderer_vars.temporal_aa = false;
        return Strayed{ .alone = shown_distance(single, held), .sliding = shown_distance(sliding, held) };
    };
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_GT(harness.scene->findModel(0)->getMesh(1)->getInstances().places.size(), 1U) << "nothing is shared";
    std::vector<Strayed> shared;
    std::vector<Strayed> copied;
    for (std::vector<Strayed> *strayed : { &shared, &copied }) {
        for (const NamedMode &drawn : drawable_modes(harness)) {
            if (drawn.mode != DrawnMode::PathTraced) { strayed->push_back(measure(drawn.mode)); }
        }
        if (strayed == &shared) { replace_scene(harness, opaque_path, false); }
    }
    ASSERT_EQ(shared.size(), copied.size());
    for (std::size_t i = 0; i < shared.size(); ++i) {
        GTEST_LOG_(INFO) << drawable_modes(harness)[i].name << ": sliding, the mean strays " << shared[i].sliding
                         << ", copies' " << copied[i].sliding << ", one frame " << shared[i].alone;
        EXPECT_GT(shared[i].alone, 0.001) << "one frame is smooth already, so the measure sees no mean";
        EXPECT_LT(shared[i].sliding, 0.8 * shared[i].alone);
        EXPECT_LT(shared[i].sliding, 1.1 * copied[i].sliding) << "places move unlike copies";
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation_errors.errorCount(), 0) << "the motion picture of shared places logged a validation error";
}

// Each model has its own matrices, weights and meshes after another's in the same buffers and acceleration structures.
TEST(GoldenRender, TwoAnimatedModelsEachTakeTheirOwnPose)
{
    SKIP_WITHOUT_GPU();
    const std::string sliding = Kataglyphis::TestSupport::oxidantGltfFixture("cube_animated.gltf");
    // At 1 s its cube stands half way between -1.5 and 1.5.
    const std::optional<GltfVariant> slid = GltfVariant::create(sliding, "cube_slid.gltf", [](nlohmann::json &gltf) {
        gltf["nodes"][0]["translation"] = { 0.0, 0.0, 0.0 };
        gltf.erase("animations");
    });
    const std::optional<GltfVariant> stored = moving_parts_stored_posed();
    ASSERT_TRUE(slid.has_value() && stored.has_value()) << "could not write the posed twins";

    // The first model stands in front of the second's wall, above its moving parts.
    const glm::mat4 behind = glm::translate(glm::mat4(1.0F), glm::vec3(0.0F, -2.0F, -2.0F));
    const auto capture_both = [&behind](const std::string &first, const std::string &second) {
        ScopedModelOverride scene(first.c_str());
        EngineHarness harness;
        std::vector<std::vector<float>> frames;
        if (!Kataglyphis::TestSupport::frameCaptureAvailable(harness)) { return frames; }
        ScopedValidationErrorCounter validation_errors;
        EXPECT_EQ(harness.renderer->addModel(second, behind), std::optional<uint32_t>(1U)) << second;
        harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, 6.0F));
        harness.camera->set_orientation(-90.0F, -8.0F);
        // The load fitted them to where the first file's cube starts, which is not where its posed twin has it.
        harness.camera->set_near_plane(0.1F);
        harness.camera->set_far_plane(100.0F);
        for (const NamedMode &drawn : drawable_modes(harness)) {
            frames.push_back(capture_at(harness, drawn.mode, kPosed));
        }
        EXPECT_FALSE(harness.renderer->hasDeviceLost());
        EXPECT_EQ(validation_errors.errorCount(), 0) << "posing two models logged a validation error";
        return frames;
    };
    const std::vector<std::vector<float>> posed = capture_both(sliding, moving_parts());
    if (posed.empty()) { GTEST_SKIP() << "Surface does not support eTransferSrc; frame capture unavailable."; }
    const std::vector<std::vector<float>> control = capture_both(slid->string(), stored->string());
    ASSERT_EQ(posed.size(), control.size());
    for (std::size_t i = 0; i < posed.size(); ++i) {
        const double off = differing_share(posed[i], control[i]);
        GTEST_LOG_(INFO) << "mode " << i << ": " << off << " of the pixels differ from the two stored poses";
        EXPECT_LT(off, 0.004) << "in mode " << i << " a model takes another's matrices, weights or meshes";
    }
}

// Raster frames leave the posed meshes' structure alone; the next traced one updates it in place, no build, no wait.
TEST(GoldenRender, OnlyATracedFrameUpdatesThePosedMeshsBlas)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride scene(moving_parts().c_str());
    EngineHarness harness;
    if (!harness.renderer->supportsHardwareRaytracing()) { GTEST_SKIP() << "Hardware raytracing unsupported."; }
    auto &structures = harness.renderer->accelerationStructures();
    const auto draw_at = [&harness](DrawnMode mode, float time) {
        draw_in(harness, mode);
        harness.settings.scene.animation = AnimationClock{ .playing = false, .timeS = time };
        harness.render_frame();
    };
    draw_at(DrawnMode::Forward, 0.0F);
    ASSERT_EQ(harness.renderer->bottomLevelHandles().size(), 2U) << "one BLAS for the still meshes, one for the posed";
    const std::uint64_t builds = harness.renderer->bottomLevelBuildCount();
    const std::uint64_t top_builds = harness.renderer->topLevelBuildCount();
    const std::uint64_t updates = structures.getBlasUpdateCount();
    const std::uint64_t top_updates = structures.getTlasUpdateCount();
    // A compaction may land in any of these frames, and points the instances at its copies.
    const std::uint64_t rewrites = structures.getInstanceRewriteCount() - structures.getBlasCompactionCount();
    const std::uint64_t drains = harness.renderer->deviceIdleWaitCount();
    ScopedValidationErrorCounter validation_errors;

    for (const float time : { 0.1F, 0.2F, 0.3F }) { draw_at(DrawnMode::Forward, time); }
    EXPECT_EQ(structures.getBlasUpdateCount(), updates) << "a raster frame updated a BLAS nothing traced";
    EXPECT_EQ(harness.renderer->deviceIdleWaitCount(), drains) << "a raster frame's pose drained the device";
    draw_at(DrawnMode::RayTraced, 0.3F);
    EXPECT_EQ(structures.getBlasUpdateCount(), updates + 1U) << "the first traced frame kept the BLAS of an older pose";
    EXPECT_EQ(harness.renderer->deviceIdleWaitCount(), drains) << "the switch to ray tracing drained the device";
    draw_at(DrawnMode::RayTraced, 0.3F);
    EXPECT_EQ(structures.getBlasUpdateCount(), updates + 1U) << "a held pose updated the BLAS again";
    draw_at(DrawnMode::RayTraced, 0.4F);
    EXPECT_EQ(structures.getBlasUpdateCount(), updates + 2U) << "a new pose left the BLAS behind";

    EXPECT_EQ(harness.renderer->bottomLevelBuildCount(), builds) << "a pose built a BLAS instead of updating it";
    EXPECT_EQ(harness.renderer->topLevelBuildCount(), top_builds) << "a pose built the TLAS anew";
    EXPECT_EQ(harness.renderer->deviceIdleWaitCount(), drains) << "a traced frame's pose drained the device";
    // F5's kernel may write other vertices, so it poses what stands still too.
    harness.settings.renderer.shader_hot_reload_triggered = true;
    draw_at(DrawnMode::RayTraced, 0.4F);
    EXPECT_EQ(structures.getBlasUpdateCount(), updates + 3U) << "a held pose kept what the old kernel wrote";
    EXPECT_EQ(structures.getTlasUpdateCount(), top_updates + 3U) << "a pose left the TLAS's boxes behind";
    EXPECT_EQ(structures.getInstanceRewriteCount() - structures.getBlasCompactionCount(), rewrites)
      << "a pose, which moves no place, wrote the instances";
    // A deferred frame's rays to the sun and the sky meet the posed meshes too.
    draw_at(DrawnMode::Deferred, 0.5F);
    EXPECT_EQ(structures.getBlasUpdateCount(), updates + 3U) << "a frame that traces nothing updated the BLAS";
    harness.settings.renderer.traced_shadows = true;
    draw_at(DrawnMode::Deferred, 0.5F);
    EXPECT_EQ(structures.getBlasUpdateCount(), updates + 4U) << "traced shadows fall from an older pose";
    draw_at(DrawnMode::Deferred, 0.6F);
    EXPECT_EQ(structures.getBlasUpdateCount(), updates + 5U) << "traced shadows fall from an older pose";
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation_errors.errorCount(), 0) << "updating the posed BLAS logged a validation error";
}

// Samples of an older pose must not stay in the mean, and a held pose must not throw its own away.
TEST(GoldenRender, APoseRestartsThePathTracedMeanAndAHeldOneConverges)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride scene(moving_parts().c_str());
    EngineHarness harness;
    if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "Hardware raytracing unsupported."; }
    draw_in(harness, DrawnMode::PathTraced);
    harness.settings.renderer.pathTracingSamplesPerPixel = 1;
    harness.settings.scene.animation = AnimationClock{ .playing = false, .timeS = 0.5F };
    harness.render_frame();
    EXPECT_EQ(harness.feedback.pathTracingAccumulatedSamples, 1U);
    harness.render_frames(SETTLE_FRAMES);
    EXPECT_EQ(harness.feedback.pathTracingAccumulatedSamples, 1U + static_cast<std::uint64_t>(SETTLE_FRAMES))
      << "a held pose keeps restarting the mean";
    harness.settings.scene.animation.timeS = 0.6F;
    harness.render_frame();
    EXPECT_EQ(harness.feedback.pathTracingAccumulatedSamples, 1U) << "the mean kept samples of the older pose";
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// The library marks what the startup load opened; it once marked the default scene whatever the override said.
TEST(GoldenRender, EditorMarksTheModelTheSceneLoaded)
{
    SKIP_WITHOUT_GPU();

    {
        ScopedModelOverride rig(SHADOW_RIG_MODEL);
        EngineHarness harness;
        // Visible, so the editor runs the code that marks the loaded row.
        harness.gui->setOverlayVisible(true);
        harness.render_frames(SETTLE_FRAMES);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());

        const int rig_row = sceneConfig::modelIndexOf(sceneConfig::getAvailableModelPaths(), SHADOW_RIG_MODEL);
        ASSERT_GE(rig_row, 0) << SHADOW_RIG_MODEL << " is not in the model library";
        EXPECT_EQ(harness.settings.scene.selected_model_index, rig_row)
          << "KATAGLYPHIS_MODEL_OVERRIDE loaded the shadow rig, but the library marks another row";
        EXPECT_EQ(harness.gui->loadedModelName(), std::string_view("ShadowTest/shadow_rig"))
          << "the folder and the stem of its file";
    }
    {
        // A failed load leaves the scene empty, so no row may claim to be loaded.
        ScopedModelOverride missing("Models/ShadowTest/no_such_model.obj");
        EngineHarness harness;
        harness.gui->setOverlayVisible(true);
        harness.render_frames(SETTLE_FRAMES);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());

        EXPECT_EQ(harness.scene->getModelCount(), 0U);
        EXPECT_EQ(harness.settings.scene.selected_model_index, -1)
          << "nothing loaded, yet the library marks a row as loaded";
        EXPECT_TRUE(harness.gui->loadedModelName().empty()) << "nothing loaded, yet the editor names a model";
    }
}

// An absolute override loads a model the library lists under no row; the inspector once disabled its transform.
TEST(GoldenRender, EditorTransformsAModelTheLibraryDoesNotList)
{
    SKIP_WITHOUT_GPU();

    std::error_code absolute_error;
    const std::string unlisted =
      std::filesystem::absolute(sceneConfig::resolveModelPath(SHADOW_RIG_MODEL), absolute_error).string();
    ASSERT_FALSE(absolute_error) << "could not make the shadow rig's path absolute";
    ScopedModelOverride rig(unlisted.c_str());
    EngineHarness harness;
    harness.gui->setOverlayVisible(true);
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    ASSERT_EQ(harness.scene->getModelCount(), 1U) << "the absolute override " << unlisted << " did not load";

    auto &scene_vars = harness.settings.scene;
    EXPECT_EQ(scene_vars.selected_model_index, -1) << "no library row holds an absolute path";
    // The inspector enables Position, Rotation and Reset exactly when the editor names a model.
    EXPECT_EQ(harness.gui->loadedModelName(), std::string_view("ShadowTest/shadow_rig"))
      << "the editor names no model for the scene's unlisted one, so its transform controls stay disabled";

    // What those controls write; the renderer must move the unlisted model with it.
    const std::array<float, 3> position = { 1.0F, 2.0F, 3.0F };
    std::copy(position.begin(), position.end(), std::begin(scene_vars.model_position));
    scene_vars.model_transform_changed = true;
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(harness.scene->getModelMatrix(0),
      Kataglyphis::makeGuiModelTransform(
        std::span<const float, 3>(scene_vars.model_position), std::span<const float, 3>(scene_vars.model_rotation)))
      << "the transform did not reach the model the library does not list";
}

// A load places the model at the identity, so the inspector must too; it once kept the previous model's transform.
TEST(GoldenRender, ReloadResetsTheInspectorTransform)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    harness.render_frames(WARMUP_FRAMES);

    const std::array<float, 3> position = { 1.0F, 2.0F, 3.0F };
    const std::array<float, 3> rotation = { 10.0F, 20.0F, 30.0F };
    std::copy(position.begin(), position.end(), std::begin(scene_vars.model_position));
    std::copy(rotation.begin(), rotation.end(), std::begin(scene_vars.model_rotation));
    scene_vars.model_transform_changed = true;
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_NE(harness.scene->getModelMatrix(0), glm::mat4(1.0F)) << "the transform never reached the model";

    const int reload_row = sceneConfig::modelIndexOf(sceneConfig::getAvailableModelPaths(), UV_TRANSFORM_MODEL);
    ASSERT_GE(reload_row, 0) << UV_TRANSFORM_MODEL << " is not in the model library";
    scene_vars.selected_model_index = reload_row;
    scene_vars.model_reload_requested = true;
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    ASSERT_EQ(harness.scene->getModelCount(), 1U) << "the reload failed";

    const glm::mat4 shown = Kataglyphis::makeGuiModelTransform(
      std::span<const float, 3>(scene_vars.model_position), std::span<const float, 3>(scene_vars.model_rotation));
    EXPECT_EQ(shown, harness.scene->getModelMatrix(0))
      << "the inspector shows position (" << scene_vars.model_position[0] << ", " << scene_vars.model_position[1]
      << ", " << scene_vars.model_position[2] << ") for a model the reload placed elsewhere";
    EXPECT_EQ(scene_vars.selected_model_index, reload_row) << "the library does not mark the reloaded model";
}

namespace {

// Fixed-seed PRNG so a failing sweep iteration can be re-hit exactly.
struct SweepRng
{
    uint64_t state;
    uint32_t next()
    {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<uint32_t>(state >> 32U);
    }
    float uf(float lo, float hi) { return lo + (hi - lo) * (static_cast<float>(next()) / 4294967296.0F); }
    int ui(int lo, int hi) { return lo + static_cast<int>(next() % static_cast<uint32_t>(hi - lo + 1)); }
    bool ub() { return (next() & 1U) != 0U; }
};

}// namespace

// Random combinations within GUI.cpp's slider limits; no pixels asserted, since every state differs.
TEST(GoldenRender, GuiInputSweepNeverCrashesOrLosesTheDevice)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    const bool rt_supported = harness.renderer->tracesRays();

    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    auto &s = harness.settings.scene;
    auto &r = harness.settings.renderer;

    // Random sampling almost never hits the all-maximum corner, the state most likely to exhaust the GPU.
    if (rt_supported) {
        r.pathTracing = true;
        r.raytracing = false;
    }
    r.rasterizationMode = RasterizationMode::Deferred;
    r.pathTracingSamplesPerPixel = 64;
    r.pathTracingMaxBounces = 16;
    r.frustum_culling_enabled = false;
    r.occlusion_culling_enabled = true;
    r.lod_enabled = true;
    r.fxaaMode = FxaaMode::Always;
    s.skybox_enabled = true;
    s.atmosphere_enabled = true;
    s.atmosphere_haze = 10.0F;
    s.atmosphere_distance = 50.0F;
    s.fog_enabled = true;
    s.fog_density = 0.95F;
    s.fog_height = 2.0F;
    s.fog_glow = 0.9F;
    s.directional_light_radiance = 50.0F;
    s.directional_light_angular_size = 10.0F;
    s.shadows_enabled = true;
    s.num_shadow_cascades = 8;
    s.shadow_map_res_index = 3;// 4096
    s.pcf_radius = MAX_PCF_RADIUS;
    s.soft_shadow_edges = true;
    s.cascaded_shadow_intensity = 1.0F;
    s.shadow_distance = 200.0F;
    s.shadow_resolution_changed = true;
    s.clouds_enabled = true;
    s.cloud_num_march_steps = 128;
    s.cloud_num_march_steps_to_light = 128;
    s.cloud_density_multiplier = 1.0F;
    s.cloud_coverage_threshold = 1.0F;
    s.cloud_pillowness = 1.0F;
    s.cloud_cirrus_effect = 1.0F;
    s.cloud_powder_effect = true;
    s.cloud_shadows = true;
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost on the all-maximum GUI state";
    {
        uint32_t bw = 0;
        uint32_t bh = 0;
        const std::vector<uint8_t> heavy_frame = harness.capture_frame(bw, bh);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost capturing the all-maximum GUI state";
        ASSERT_FALSE(heavy_frame.empty()) << "Empty frame on the all-maximum GUI state";
    }

    SweepRng rng{ 0x9E3779B97F4A7C15ULL };// fixed seed -> deterministic sweep

    constexpr int SWEEP_ITERATIONS = 16;
    for (int iter = 0; iter < SWEEP_ITERATIONS; ++iter) {
        // Modes are mutually exclusive, as the engine drives them.
        const int mode = rng.ui(0, rt_supported ? 3 : 1);
        r.raytracing = (mode == 2);
        r.pathTracing = (mode == 3);
        r.rasterizationMode = (mode == 1) ? RasterizationMode::Deferred : RasterizationMode::Forward;
        r.frustum_culling_enabled = rng.ub();
        r.pathTracingSamplesPerPixel = rng.ui(1, 64);
        r.pathTracingMaxBounces = rng.ui(1, 16);
        r.pathTracingTargetSamples = rng.ui(0, 32);
        r.pathTracingClampSample = rng.uf(0.0F, 100.0F);
        r.pathTracingLensRadius = rng.uf(0.0F, 1.0F);
        r.pathTracingFocusDistance = rng.uf(0.1F, 100.0F);
        r.pathTracingDenoise = rng.ub();
        r.pathTracingSampleSky = rng.ub();
        r.fxaaMode = static_cast<FxaaMode>(rng.ui(0, 2));
        r.temporal_aa = rng.ub();
        r.traced_shadows = rng.ub();
        r.traced_ao = rng.ub();
        r.traced_rays_per_pixel = rng.ui(1, 8);
        r.ssao_strength = rng.uf(0.0F, 1.0F);
        r.bent_normals = rng.ub();
        r.reflections = rng.ub();
        r.reflection_roughness = rng.uf(0.0F, 1.0F);
        auto &particles = harness.settings.particles;
        particles.count = static_cast<std::uint32_t>(rng.ui(0, static_cast<int>(particles.emitters.size())));
        particles.seconds += static_cast<double>(rng.uf(0.0F, 0.5F));
        for (auto &emitter : particles.emitters) {
            emitter.rate = rng.uf(-10.0F, 1e5F);
            emitter.budget = static_cast<std::uint32_t>(rng.ui(0, 1 << 14));
            emitter.lit = rng.ub();
            emitter.additive = rng.ub();
        }
        r.occlusion_culling_enabled = rng.ub();
        r.lod_enabled = !r.lod_enabled;
        r.msaaMode = rng.ub() ? MsaaMode::Four : MsaaMode::Off;

        s.skybox_enabled = rng.ub();
        s.atmosphere_enabled = rng.ub();
        s.atmosphere_haze = rng.uf(0.0F, 10.0F);
        s.atmosphere_distance = rng.ub() ? rng.uf(0.0F, 50.0F) : 0.0F;
        s.fog_enabled = rng.ub();
        s.fog_density = rng.uf(0.0F, 0.95F);
        s.fog_height = rng.uf(0.02F, 2.0F);
        s.fog_glow = rng.uf(0.0F, 0.9F);
        s.directional_light_radiance = rng.uf(0.0F, 50.0F);
        for (float &c : s.directional_light_color) { c = rng.uf(0.0F, 1.0F); }
        for (float &d : s.directional_light_direction) { d = rng.uf(-1.0F, 1.0F); }
        s.directional_light_angular_size = rng.uf(0.0F, 10.0F);

        s.shadows_enabled = rng.ub();
        s.num_shadow_cascades = rng.ui(1, 8);// slider allows 1..8 (clamped to CASCADE_COUNT in use)
        s.shadow_map_res_index = rng.ui(0, 3);// combo: 512 / 1024 / 2048 / 4096
        s.pcf_radius = rng.ui(1, MAX_PCF_RADIUS);
        s.soft_shadow_edges = rng.ub();
        s.cascaded_shadow_intensity = rng.uf(0.0F, 1.0F);
        s.shadow_distance = rng.uf(1.0F, 200.0F);
        // Force the shadow map to honour the new cascade count / resolution.
        s.shadow_resolution_changed = true;

        s.clouds_enabled = rng.ub();
        s.cloud_num_march_steps = rng.ui(1, 128);
        s.cloud_num_march_steps_to_light = rng.ui(1, 128);
        s.cloud_density_multiplier = rng.uf(0.0F, 1.0F);
        s.cloud_coverage_threshold = rng.uf(0.0F, 1.0F);
        s.cloud_pillowness = rng.uf(0.0F, 1.0F);
        s.cloud_cirrus_effect = rng.uf(0.0F, 1.0F);
        s.cloud_powder_effect = rng.ub();
        s.cloud_half_resolution = rng.ub();
        s.cloud_shadows = rng.ub();

        const std::string desc = "iter " + std::to_string(iter) + ": mode=" + std::to_string(mode)
                                 + " shadows=" + std::to_string(static_cast<int>(s.shadows_enabled))
                                 + " cascades=" + std::to_string(s.num_shadow_cascades)
                                 + " res=" + std::to_string(s.shadow_map_res_index)
                                 + " clouds=" + std::to_string(static_cast<int>(s.clouds_enabled))
                                 + " atmosphere=" + std::to_string(static_cast<int>(s.atmosphere_enabled))
                                 + " fog=" + std::to_string(static_cast<int>(s.fog_enabled))
                                 + " radiance=" + std::to_string(s.directional_light_radiance);

        // A few frames let a shadow-map re-init settle.
        harness.render_frames(SETTLE_FRAMES);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while rendering " << desc;

        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<uint8_t> frame = harness.capture_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while capturing " << desc;
        ASSERT_FALSE(frame.empty()) << "Empty frame for " << desc;
    }
}
