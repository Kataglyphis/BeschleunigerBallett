// Goldens: the compute BVH and the device's acceleration structures trace the same hits, so they draw the same frames.

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "GoldenRenderHarness.hpp"

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.renderer;

using namespace Kataglyphis::TestSupport::GoldenRender;

namespace {

// Taken from the device: its header beside the imported engine makes GCC 16.2 see the standard operators twice.
using RayTraversal = decltype(std::declval<const Kataglyphis::VulkanDevice &>().rayTraversal());

constexpr const char *kForceComputeBvh = "KATAGLYPHIS_FORCE_COMPUTE_BVH";

// One frame of each traced mode, linear radiance, and what traced them.
struct TracedFrames
{
    RayTraversal traversal = RayTraversal::None;
    std::vector<float> ray_traced;
    std::vector<float> path_traced;
    std::size_t structures = 0;
    int errors = 0;
};

// Both modes over `model` as `arrange` leaves the scene; the path tracer starts over, so equal rays give equal pixels.
TracedFrames trace_scene(const std::string &model, const std::function<void(EngineHarness &)> &arrange, bool compute)
{
    // Empty removes the variable, so a run that forces the compute pass everywhere still compares two traversals.
    const ScopedEnvVar traversal(kForceComputeBvh, compute ? "1" : "");
    const ScopedModelOverride scene(model.c_str());
    ScopedValidationErrorCounter validation_errors;
    EngineHarness harness;
    TracedFrames frames;
    frames.traversal = harness.renderer->sharedDevice()->rayTraversal();
    if (!Kataglyphis::TestSupport::frameCaptureAvailable(harness) || !harness.renderer->tracesRays()) { return frames; }

    auto &vars = harness.useForwardRaster();
    vars.pathTracingSamplesPerPixel = 4;
    vars.pathTracingMaxBounces = 3;
    vars.raytracing = true;
    harness.render_frames(WARMUP_FRAMES);
    arrange(harness);
    harness.render_frames(SETTLE_FRAMES);
    EXPECT_TRUE(harness.feedback.tracingReady) << "the scene cannot be traced, so raster frames would be compared";
    uint32_t width = 0;
    uint32_t height = 0;
    frames.ray_traced = harness.capture_hdr_frame(width, height);

    vars.raytracing = false;
    vars.pathTracing = true;
    harness.render_frames(SETTLE_FRAMES);
    vars.pathTracingRestartRequested = true;
    frames.path_traced = harness.capture_hdr_frame(width, height);
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    frames.structures = harness.renderer->bottomLevelHandles().size();
    frames.errors = validation_errors.errorCount();
    return frames;
}

// The share of pixels with a channel more than 1 % apart, which a ray through a triangle's very edge may be.
double share_apart(const std::vector<float> &a, const std::vector<float> &b)
{
    if (a.empty() || a.size() != b.size()) { return 1.0; }
    std::size_t apart = 0;
    for (std::size_t i = 0; i + 3U < a.size(); i += 4U) {
        bool differs = false;
        for (std::size_t c = 0; c < 3U; ++c) {
            const float x = a[i + c];
            const float y = b[i + c];
            differs = differs || !(std::abs(x - y) <= 0.01F * std::max({ std::abs(x), std::abs(y), 0.01F }));
        }
        apart += differs ? 1U : 0U;
    }
    return static_cast<double>(apart) / static_cast<double>(a.size() / 4U);
}

// `scene` through both traversals: the same picture but for grazed edges, which more rays a pixel graze more often.
void expect_the_same_frames(const char *scene,
  const std::string &model,
  const std::function<void(EngineHarness &)> &arrange)
{
    SCOPED_TRACE(scene);
    const TracedFrames hardware = trace_scene(model, arrange, false);
    if (hardware.traversal != RayTraversal::Hardware) {
        GTEST_SKIP() << "Hardware raytracing unsupported; the compute BVH has nothing to be compared with.";
    }
    if (hardware.ray_traced.empty()) { GTEST_SKIP() << "Frame capture unsupported."; }
    const TracedFrames compute = trace_scene(model, arrange, true);
    ASSERT_EQ(compute.traversal, RayTraversal::ComputeBvh) << kForceComputeBvh << " did not force the compute pass";
    EXPECT_GT(hardware.structures, 0U);
    EXPECT_EQ(compute.structures, 0U) << "the compute pass's engine still built an acceleration structure";
    EXPECT_EQ(compute.errors, 0) << "the compute pass logged a validation error";

    const double ray_traced = share_apart(hardware.ray_traced, compute.ray_traced);
    const double path_traced = share_apart(hardware.path_traced, compute.path_traced);
    GTEST_LOG_(INFO) << scene << ": pixels apart, ray traced " << ray_traced << ", path traced " << path_traced;
    EXPECT_LE(ray_traced, 1.0e-3) << "the ray-traced mode hits something else through the compute BVH";
    EXPECT_LE(path_traced, 5.0e-3) << "the path tracer hits something else through the compute BVH";
    // Two modes that drew the same picture were one raster frame twice.
    EXPECT_GT(share_apart(compute.ray_traced, compute.path_traced), 0.05) << "the two modes drew one picture";
}

}// namespace

// Many triangles in one hierarchy, and the sky above them that every ray missing the scene shows.
TEST(GoldenRender, BothTraversalsTraceTheDefaultScene)
{
    SKIP_WITHOUT_GPU();

    expect_the_same_frames("default scene", GOLDEN_SCENE_MODEL, [](EngineHarness &) {});
}

// Cut-outs seen and shadowing through a sun with a disk, on instances that are turned, mirrored, stretched and moved.
TEST(GoldenRender, BothTraversalsTraceCutOutsOnMovedInstances)
{
    SKIP_WITHOUT_GPU();

    expect_the_same_frames("cut-out cards", SHADOW_RIG_MODEL, [](EngineHarness &harness) {
        harness.settings.scene.directional_light_angular_size = 2.0F;
        const glm::mat4 lying = glm::rotate(glm::translate(glm::mat4(1.0F), glm::vec3(-3.0F, 3.0F, 10.0F)),
          glm::radians(-80.0F),
          glm::vec3(1.0F, 0.2F, 0.0F));
        const glm::mat4 mirrored = glm::scale(lying, glm::vec3(-3.0F, 5.0F, 1.0F));
        for (const glm::mat4 &placement : { panel_free_card_placement(), mirrored }) {
            ASSERT_TRUE(harness.renderer->addModel(MASK_CARD_MODEL, placement).has_value()) << "adding a card failed";
        }
        harness.render_frames(SETTLE_FRAMES);
        harness.settings.scene.selected_model_index = 0;
        harness.settings.scene.model_position[1] += 1.5F;
        harness.settings.scene.model_transform_changed = true;
    });
}

// Lit panes one behind the other: a path meets the same ones by chance, in whatever order a traversal finds them.
TEST(GoldenRender, BothTraversalsTraceGlassOnMovedInstances)
{
    SKIP_WITHOUT_GPU();

    const auto panes = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_traced_glass.gltf", [](auto &gltf) {
        const auto glass = [](const std::array<double, 4> &color, bool double_sided) {
            nlohmann::json material;
            material["pbrMetallicRoughness"] = { { "baseColorFactor", color }, { "metallicFactor", 0.0 } };
            material["alphaMode"] = "BLEND";
            material["doubleSided"] = double_sided;
            return material;
        };
        const glm::vec3 across(1.0F, 0.0F, 0.0F);
        const glm::vec3 up(0.0F, 1.0F, 0.0F);
        // A mesh each: only the hardware shares one mesh's places, whose chances the compute pass draws otherwise.
        make_card_scene(gltf,
          { glass({ 0.9, 0.3, 0.2, 0.4 }, true),
            glass({ 0.2, 0.8, 0.3, 0.6 }, false),
            glass({ 0.2, 0.3, 0.9, 0.5 }, false) },
          { { 0U, card_node(glm::vec3(0.0F), across, up) },
            { 1U, card_node(glm::vec3(0.2F, 0.1F, -0.3F), across, up) },
            { 2U, card_node(glm::vec3(-0.2F, 0.1F, -0.6F), -across, up) } });
    });
    ASSERT_TRUE(panes.has_value()) << "could not write the panes";
    const std::string panes_path = panes->string();
    expect_the_same_frames("glass", SHADOW_RIG_MODEL, [&panes_path](EngineHarness &harness) {
        const glm::mat4 lying = glm::rotate(glm::translate(glm::mat4(1.0F), glm::vec3(-3.0F, 3.0F, 10.0F)),
          glm::radians(-40.0F),
          glm::vec3(1.0F, 0.2F, 0.0F));
        const glm::mat4 mirrored = glm::scale(lying, glm::vec3(-3.0F, 5.0F, 1.0F));
        for (const glm::mat4 &placement : { panel_free_card_placement(), mirrored }) {
            ASSERT_TRUE(harness.renderer->addModel(panes_path, placement).has_value()) << "adding the panes failed";
        }
        harness.render_frames(SETTLE_FRAMES);
        harness.settings.scene.selected_model_index = 0;
        harness.settings.scene.model_position[1] += 1.5F;
        harness.settings.scene.model_transform_changed = true;
    });
}

// Clear, frosted and thick glass between a sun with a disk and what it lights: one share of each colour, whoever walks the rays.
TEST(GoldenRender, BothTraversalsTraceTheShadowsOfGlass)
{
    SKIP_WITHOUT_GPU();

    const auto panes = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_traced_glass_shadows.gltf", [](auto &gltf) {
        const auto pane = [](const std::array<double, 4> &color, double roughness, double thickness) {
            nlohmann::json material;
            material["pbrMetallicRoughness"] = {
                { "baseColorFactor", color }, { "metallicFactor", 0.0 }, { "roughnessFactor", roughness }
            };
            material["extensions"]["KHR_materials_transmission"]["transmissionFactor"] = 1.0;
            if (thickness > 0.0) {
                material["extensions"]["KHR_materials_volume"] = { { "thicknessFactor", thickness },
                    { "attenuationDistance", 0.5 },
                    { "attenuationColor", { 0.9, 0.6, 0.3 } } };
            }
            return material;
        };
        const glm::vec3 across(1.0F, 0.0F, 0.0F);
        const glm::vec3 up(0.0F, 1.0F, 0.0F);
        make_card_scene(gltf,
          { pane({ 0.9, 0.3, 0.2, 1.0 }, 0.0, 0.0),
            pane({ 0.2, 0.8, 0.3, 1.0 }, 0.5, 0.0),
            pane({ 1.0, 1.0, 1.0, 1.0 }, 0.0, 0.3),
            pane({ 1.0, 1.0, 1.0, 1.0 }, 0.0, 0.3) },
          { { 0U, card_node(glm::vec3(0.0F), across, up) },
            { 1U, card_node(glm::vec3(0.6F, 0.1F, -0.3F), across, up) },
            { 2U, card_node(glm::vec3(-0.6F, 0.1F, -0.6F), across, up) },
            { 3U, card_node(glm::vec3(-0.6F, 0.1F, -0.9F), -across, up) } });
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_transmission", "KHR_materials_volume" });
    });
    ASSERT_TRUE(panes.has_value()) << "could not write the panes";
    const std::string panes_path = panes->string();
    expect_the_same_frames("shadows of glass", SHADOW_RIG_MODEL, [&panes_path](EngineHarness &harness) {
        harness.settings.scene.directional_light_angular_size = 2.0F;
        const glm::mat4 lying = glm::rotate(glm::translate(glm::mat4(1.0F), glm::vec3(-3.0F, 3.0F, 10.0F)),
          glm::radians(-80.0F),
          glm::vec3(1.0F, 0.2F, 0.0F));
        const glm::mat4 mirrored = glm::scale(lying, glm::vec3(-3.0F, 5.0F, 1.0F));
        for (const glm::mat4 &placement : { panel_free_card_placement(), mirrored }) {
            ASSERT_TRUE(harness.renderer->addModel(panes_path, placement).has_value()) << "adding the panes failed";
        }
        harness.render_frames(SETTLE_FRAMES);
    });
}

// Lamps drawn by the scene's cells: the same places in the same order, or the two ways would draw other numbers.
TEST(GoldenRender, BothTraversalsDrawTheSameLamps)
{
    SKIP_WITHOUT_GPU();

    const auto lamps = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_traced_lamps.gltf", [](auto &gltf) {
        const auto lamp = [](const std::array<double, 3> &color) {
            nlohmann::json material;
            material["emissiveFactor"] = color;
            material["doubleSided"] = true;
            return material;
        };
        const glm::vec3 up(0.0F, 1.0F, 0.0F);
        // A mesh each: the compute pass's parse bakes a shared mesh's places, whose corners it may turn.
        make_card_scene(gltf,
          { lamp({ 1.0, 0.4, 0.2 }), lamp({ 0.2, 0.6, 1.0 }) },
          { { 0U, card_node(glm::vec3(0.0F), glm::vec3(1.0F, 0.0F, 0.0F), up) },
            { 1U, card_node(glm::vec3(2.0F, 0.5F, 0.0F), glm::vec3(0.5F, 0.0F, 0.5F), 2.0F * up) } });
    });
    ASSERT_TRUE(lamps.has_value()) << "could not write the lamps";
    const std::string lamps_path = lamps->string();
    expect_the_same_frames("lamps", SHADOW_RIG_MODEL, [&lamps_path](EngineHarness &harness) {
        const glm::mat4 raised = glm::translate(glm::mat4(1.0F), glm::vec3(-3.0F, 3.0F, 10.0F));
        for (const glm::mat4 &placement : { panel_free_card_placement(), glm::scale(raised, glm::vec3(3.0F)) }) {
            ASSERT_TRUE(harness.renderer->addModel(lamps_path, placement).has_value()) << "adding the lamps failed";
        }
        harness.render_frames(SETTLE_FRAMES);
        harness.settings.scene.selected_model_index = 0;
        harness.settings.scene.model_position[1] += 1.5F;
        harness.settings.scene.model_transform_changed = true;
    });
}

// A clip's skinned, morphed and mirrored meshes, which the compute pass poses on the CPU, lit by the clip's own lamp.
TEST(GoldenRender, BothTraversalsTraceAPosedModel)
{
    SKIP_WITHOUT_GPU();

    const std::string moving_parts = Kataglyphis::TestSupport::oxidantGltfFixture("moving_parts.gltf");
    const std::array<Kataglyphis::AnimationClock, 2> clocks{
        Kataglyphis::AnimationClock{ .clip = 0, .playing = false, .speed = 1.0F, .timeS = 1.0F },
        Kataglyphis::AnimationClock{ .clip = 1, .playing = false, .speed = 1.0F, .timeS = 0.75F }
    };
    for (const Kataglyphis::AnimationClock &clock : clocks) {
        // Traced at another pose first, so a hierarchy that is not refit shows it.
        expect_the_same_frames(clock.clip == 0 ? "first clip" : "mirroring clip",
          moving_parts,
          [&clock](EngineHarness &harness) { harness.settings.scene.animation = clock; });
        if (IsSkipped() || HasFatalFailure()) { return; }
    }
}
