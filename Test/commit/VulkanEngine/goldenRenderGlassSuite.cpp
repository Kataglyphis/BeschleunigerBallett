// Goldens: glTF BLEND in the traced modes, which show what lies behind it as raster does, whatever traversal finds it.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "GoldenRenderHarness.hpp"

import kataglyphis.vulkan.renderer;

using namespace Kataglyphis::TestSupport::GoldenRender;

namespace {

// What stands behind the panes, and the panes' own colours with their alphas.
constexpr glm::dvec4 WALL(0.1, 0.25, 0.5, 1.0);
constexpr glm::dvec4 NEAR_PANE(0.9, 0.45, 0.2, 0.3);
constexpr glm::dvec4 FAR_PANE(0.2, 0.8, 0.3, 0.6);
constexpr double RASTER_ROOM = 0.003;
constexpr double PATH_ROOM = 0.006;
// The G-buffer keeps an opaque colour in eight bits of sRGB, whose steps are this wide at the wall's 0.5.
constexpr double DEFERRED_ROOM = 0.006;

using Nodes = std::vector<std::pair<std::size_t, nlohmann::json>>;
// The means of a picture's quarters: upper left, upper right, lower left, lower right.
using Quarters = std::array<glm::dvec3, 4>;

// A square `side` wide around `centre` that faces the camera, or one that shows it its back.
nlohmann::json pane(const glm::vec3 &centre, float side, bool faces_away = false)
{ return card_node(centre, glm::vec3(faces_away ? -side : side, 0.0F, 0.0F), glm::vec3(0.0F, side, 0.0F)); }

// The near pane, material 0, over the picture's left half, and the far one, material 1, over its lower half.
Nodes two_panes()
{ return { { 0U, pane({ -20.0F, 0.0F, 0.5F }, 40.0F) }, { 1U, pane({ 0.0F, -20.0F, -0.5F }, 40.0F) } }; }

std::optional<GltfVariant>
  write_panes(const char *file_name, const std::vector<nlohmann::json> &materials, const Nodes &nodes)
{
    return write_gltf_variant(EMISSIVE_CARD_MODEL, file_name, [&](nlohmann::json &gltf) {
        make_card_scene(gltf, materials, nodes);
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit" });
    });
}

// `glass` over what lies behind it.
glm::dvec3 over(const glm::dvec4 &glass, const glm::dvec3 &behind)
{ return glm::mix(behind, glm::dvec3(glass), glass.a); }

double room_of(const SkyLitMode &mode)
{
    if (mode.pathTracing) { return PATH_ROOM; }
    return !mode.raytracing && mode.raster == RasterizationMode::Deferred ? DEFERRED_ROOM : RASTER_ROOM;
}

// Runs `check` on `model` seen from +z, once with the device's own traversal and once with the compute BVH.
void with_both_traversals(const GltfVariant &model, const std::function<void(EngineHarness &)> &check)
{
    const std::string path = model.string();
    const ScopedModelOverride scene(path.c_str());
    for (const bool compute : { false, true }) {
        SCOPED_TRACE(compute ? "the compute BVH" : "the device's own traversal");
        const ScopedEnvVar traversal("KATAGLYPHIS_FORCE_COMPUTE_BVH", compute ? "1" : "");
        ScopedValidationErrorCounter validation_errors;
        EngineHarness harness;
        SKIP_WITHOUT_FRAME_CAPTURE(harness);
        if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "The device traces no rays."; }
        harness.resize_window(WINDOW_WIDTH / 4, WINDOW_HEIGHT / 4);
        harness.settings.renderer.pathTracingSamplesPerPixel = 4;
        harness.settings.renderer.pathTracingMaxBounces = 3;
        harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, 5.0F));
        harness.camera->set_orientation(-90.0F, 0.0F);
        // The load fits the planes to its scene, and traced rays start and end on them.
        harness.camera->set_near_plane(0.1F);
        harness.camera->set_far_plane(100.0F);
        harness.render_frames(WARMUP_FRAMES);
        check(harness);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        EXPECT_EQ(validation_errors.errorCount(), 0);
        if (::testing::Test::HasFatalFailure()) { return; }
    }
}

struct Picture
{
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<float> rgba;
};

// What `mode` shows once it has settled; the path tracer's mean starts over and takes `frames` frames.
Picture show(EngineHarness &harness, const SkyLitMode &mode, int frames)
{
    std::ignore = choose_mode(harness, mode);
    harness.render_frames(SETTLE_FRAMES);
    EXPECT_TRUE(!(mode.raytracing || mode.pathTracing) || harness.feedback.tracingReady) << "a raster frame was drawn";
    harness.settings.renderer.pathTracingRestartRequested = true;
    if (mode.pathTracing) { harness.render_frames(frames - 1); }
    Picture picture;
    picture.rgba = harness.capture_hdr_frame(picture.width, picture.height);
    return picture;
}

Quarters show_quarters(EngineHarness &harness, const SkyLitMode &mode)
{
    const Picture picture = show(harness, mode, mode.pathTracing ? path_traced_history(4, 2) : 1);
    Quarters means{};
    if (picture.rgba.size() != static_cast<std::size_t>(picture.width) * picture.height * 4U) {
        ADD_FAILURE() << "no frame was captured";
        return means;
    }
    const uint32_t half_width = picture.width / 2U;
    const uint32_t half_height = picture.height / 2U;
    // The panes' edges, which no mode samples alike, stay out.
    constexpr uint32_t RIM = 8;
    for (std::size_t quarter = 0; quarter < means.size(); ++quarter) {
        const uint32_t left = quarter % 2U == 0U ? 0U : half_width;
        const uint32_t top = quarter < 2U ? 0U : half_height;
        std::size_t pixels = 0;
        for (uint32_t y = top + RIM; y < top + half_height - RIM; ++y) {
            for (uint32_t x = left + RIM; x < left + half_width - RIM; ++x) {
                const float *texel = &picture.rgba[(static_cast<std::size_t>(y) * picture.width + x) * 4U];
                means[quarter] += glm::dvec3(texel[0], texel[1], texel[2]);
                ++pixels;
            }
        }
        means[quarter] /= static_cast<double>(std::max<std::size_t>(pixels, 1U));
    }
    return means;
}

void expect_quarters(const char *mode, const Quarters &seen, const Quarters &expected, double room)
{
    constexpr std::array<const char *, 4> NAMES = { "upper left", "upper right", "lower left", "lower right" };
    for (std::size_t quarter = 0; quarter < seen.size(); ++quarter) {
        const glm::dvec3 &shade = seen[quarter];
        const glm::dvec3 &wanted = expected[quarter];
        GTEST_LOG_(INFO) << mode << ", " << NAMES[quarter] << ": (" << shade.r << ", " << shade.g << ", " << shade.b
                         << ") for (" << wanted.r << ", " << wanted.g << ", " << wanted.b << ")";
        for (int channel = 0; channel < 3; ++channel) {
            EXPECT_NEAR(shade[channel], wanted[channel], room)
              << mode << ", " << NAMES[quarter] << ", channel " << channel;
        }
    }
}

}// namespace

// Each quarter of the wall shows through no pane, one or both, as alpha blending has it.
TEST(GoldenRender, GlassShowsWhatLiesBehindItInEveryMode)
{
    SKIP_WITHOUT_GPU();
    Nodes nodes = two_panes();
    nodes.emplace_back(2U, pane({ 0.0F, 0.0F, -2.0F }, 80.0F));
    const auto model = write_panes("kataglyphis_glass_before_a_wall.gltf",
      { unlit_material(NEAR_PANE), unlit_material(FAR_PANE), unlit_material(WALL) },
      nodes);
    ASSERT_TRUE(model.has_value()) << "could not write the panes";
    const glm::dvec3 wall(WALL);
    const Quarters expected = {
        over(NEAR_PANE, wall), wall, over(NEAR_PANE, over(FAR_PANE, wall)), over(FAR_PANE, wall)
    };
    with_both_traversals(*model, [&expected](EngineHarness &harness) {
        for (const SkyLitMode &mode : every_mode(harness)) {
            expect_quarters(mode.name, show_quarters(harness, mode), expected, room_of(mode));
        }
    });
}

// Before the sky a pane shows the sky that the sky pass draws, through the fog as it does.
TEST(GoldenRender, GlassBeforeTheSkyShowsTheDrawnSkyInEveryMode)
{
    SKIP_WITHOUT_GPU();
    const TempSkybox flat_sky(1, [](const glm::vec3 &) { return SkyColour{ 64, 128, 188 }; });
    ASSERT_TRUE(flat_sky.written()) << "could not write the flat skybox";
    const std::string sky_folder = flat_sky.string();
    const ScopedEnvVar use_flat_sky("KATAGLYPHIS_SKYBOX_DIR", sky_folder.c_str());
    const auto model = write_panes(
      "kataglyphis_glass_before_the_sky.gltf", { unlit_material(NEAR_PANE), unlit_material(FAR_PANE) }, two_panes());
    ASSERT_TRUE(model.has_value()) << "could not write the panes";
    with_both_traversals(*model, [](EngineHarness &harness) {
        ASSERT_FALSE(harness.renderer->skyIsAnalytic()) << "the flat faces did not load";
        auto &scene_vars = harness.settings.scene;
        scene_vars.shadows_enabled = false;
        const std::vector<SkyLitMode> modes = every_mode(harness);
        for (const float density : { 0.0F, 0.6F }) {
            SCOPED_TRACE("fog of density " + std::to_string(density));
            scene_vars.fog_enabled = density > 0.0F;
            scene_vars.fog_density = density;
            const Quarters raster = show_quarters(harness, modes[0]);
            ASSERT_GT(glm::length(raster[0] - raster[1]), 0.05) << "the near pane does not show";
            for (std::size_t mode = 1; mode < modes.size(); ++mode) {
                expect_quarters(modes[mode].name,
                  show_quarters(harness, modes[mode]),
                  raster,
                  modes[mode].pathTracing ? PATH_ROOM : 0.005);
            }
        }
    });
}

// Raster culls the back of glass that has one side, so a closed one covers once; a second side makes it cover again.
TEST(GoldenRender, TheBackOfOneSidedGlassCoversNothingInEveryMode)
{
    SKIP_WITHOUT_GPU();
    for (const bool double_sided : { false, true }) {
        SCOPED_TRACE(double_sided ? "two sides" : "one side");
        nlohmann::json glass = unlit_material(FAR_PANE);
        glass["doubleSided"] = double_sided;
        // Two places of one mesh, each of which a path meets by a chance of its own.
        const auto model = write_panes("kataglyphis_closed_glass.gltf",
          { glass, unlit_material(WALL) },
          { { 0U, pane({ 0.0F, 0.0F, 0.5F }, 40.0F) },
            { 0U, pane({ 0.0F, 0.0F, -0.5F }, 40.0F, true) },
            { 1U, pane({ 0.0F, 0.0F, -2.0F }, 80.0F) } });
        ASSERT_TRUE(model.has_value()) << "could not write the closed glass";
        const glm::dvec3 once = over(FAR_PANE, glm::dvec3(WALL));
        Quarters expected{};
        expected.fill(double_sided ? over(FAR_PANE, once) : once);
        with_both_traversals(*model, [&expected](EngineHarness &harness) {
            for (const SkyLitMode &mode : every_mode(harness)) {
                expect_quarters(mode.name, show_quarters(harness, mode), expected, room_of(mode));
            }
        });
        if (IsSkipped() || HasFatalFailure()) { return; }
    }
}

// Glass that covers nothing hides neither the camera's view nor the sky's light, drawn from the table or bounced.
TEST(GoldenRender, GlassThatCoversNothingChangesNoLightButTheSuns)
{
    SKIP_WITHOUT_GPU();
    const TempSkybox half_bright(8, [](const glm::vec3 &direction) {
        return direction.x + direction.y + direction.z > 0.0F ? SkyColour{ 250, 250, 250 } : SkyColour{ 4, 4, 4 };
    });
    ASSERT_TRUE(half_bright.written()) << "could not write the half-bright skybox";
    const std::string sky_folder = half_bright.string();
    const ScopedEnvVar use_sky("KATAGLYPHIS_SKYBOX_DIR", sky_folder.c_str());

    nlohmann::json white;
    white["pbrMetallicRoughness"] = { { "metallicFactor", 0.0 } };
    const nlohmann::json clear = unlit_material(glm::dvec4(glm::dvec3(NEAR_PANE), 0.0));
    const Nodes wall = { { 0U, pane({ 0.0F, 0.0F, -1.0F }, 4.0F) } };
    Nodes glazed = wall;
    glazed.emplace_back(1U, pane({ 0.0F, 0.0F, -0.5F }, 60.0F));
    // Both files hold both materials, so they differ in the glass alone.
    const std::array<std::optional<GltfVariant>, 2> models = { write_panes(
                                                                 "kataglyphis_bare_wall.gltf", { white, clear }, wall),
        write_panes("kataglyphis_glazed_wall.gltf", { white, clear }, glazed) };

    // The ray and path traced picture of each traversal, without the glass and with it.
    std::array<std::vector<Picture>, 2> pictures;
    for (std::size_t scene = 0; scene < models.size(); ++scene) {
        ASSERT_TRUE(models[scene].has_value()) << "could not write the wall";
        with_both_traversals(*models[scene], [&](EngineHarness &harness) {
            // The sun's shadow rays stop at every blended surface, in the traced modes as in raster.
            harness.settings.scene.directional_light_radiance = 0.0F;
            for (const SkyLitMode &mode : every_mode(harness)) {
                if (!mode.raytracing && !mode.pathTracing) { continue; }
                pictures[scene].push_back(show(harness, mode, 2));
            }
        });
        if (IsSkipped() || HasFatalFailure()) { return; }
    }

    ASSERT_EQ(pictures[0].size(), 4U);
    ASSERT_EQ(pictures[1].size(), pictures[0].size());
    for (std::size_t i = 0; i < pictures[0].size(); ++i) {
        const std::vector<float> &bare = pictures[0][i].rgba;
        const std::vector<float> &behind_glass = pictures[1][i].rgba;
        ASSERT_FALSE(bare.empty()) << "no frame was captured";
        ASSERT_EQ(behind_glass.size(), bare.size());
        const Picture &frame = pictures[0][i];
        const std::size_t middle = (static_cast<std::size_t>(frame.height / 2U) * frame.width + frame.width / 2U) * 4U;
        EXPECT_GT(bare[middle], 0.1F) << "nothing lights the wall, picture " << i;
        float off = 0.0F;
        for (std::size_t value = 0; value < bare.size(); ++value) {
            // The alpha is no light.
            if (value % 4U != 3U) { off = std::max(off, std::abs(bare[value] - behind_glass[value])); }
        }
        GTEST_LOG_(INFO) << "picture " << i << ": the wall " << bare[middle] << ", off by at most " << off;
        EXPECT_LT(off, 1.0e-3F) << "the clear glass changed picture " << i;
    }
}
