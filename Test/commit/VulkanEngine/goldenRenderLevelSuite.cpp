// Goldens: a far mesh is drawn with fewer triangles, and no pixel tells by more than its neighbour.

#include "renderer/CullUniforms.hpp"
#include "renderer/DebugView.hpp"
#include "renderer/LevelOfDetail.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "GoldenRenderHarness.hpp"

import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.mesh_draw_recorder;
import kataglyphis.vulkan.renderer;

using namespace Kataglyphis::TestSupport::GoldenRender;
using Kataglyphis::Mesh;
using Kataglyphis::VulkanRendererInternals::DebugView;
using Kataglyphis::VulkanRendererInternals::LodView;
using Kataglyphis::VulkanRendererInternals::levelOf;

namespace {

constexpr std::uint32_t SLICES = 48;
constexpr std::uint32_t STACKS = 24;
constexpr std::size_t BALL_TRIANGLES = std::size_t{ 2 } * SLICES * (STACKS - 1);

// A ball of radius 1 whose triangles share their corners: a pole, the rings from it to the other, the other pole.
void put_ball_in_mesh(nlohmann::json &gltf, std::size_t mesh)
{
    std::vector<float> corners;
    const auto add = [&corners](float x, float y, float z) {
        // A corner of the unit ball is its normal too.
        for (int twice = 0; twice < 2; ++twice) { corners.insert(corners.end(), { x, y, z }); }
    };
    add(0.0F, 1.0F, 0.0F);
    for (std::uint32_t stack = 1; stack < STACKS; ++stack) {
        const float down = std::numbers::pi_v<float> * static_cast<float>(stack) / static_cast<float>(STACKS);
        for (std::uint32_t slice = 0; slice < SLICES; ++slice) {
            const float turn =
              2.0F * std::numbers::pi_v<float> * static_cast<float>(slice) / static_cast<float>(SLICES);
            add(std::sin(down) * std::cos(turn), std::cos(down), std::sin(down) * std::sin(turn));
        }
    }
    add(0.0F, -1.0F, 0.0F);
    std::vector<std::uint32_t> indices;
    const auto ring = [](std::uint32_t stack, std::uint32_t slice) { return 1U + stack * SLICES + slice % SLICES; };
    const std::uint32_t last = 1U + (STACKS - 1U) * SLICES;
    for (std::uint32_t slice = 0; slice < SLICES; ++slice) {
        indices.insert(indices.end(), { 0U, ring(0, slice + 1U), ring(0, slice) });
        for (std::uint32_t stack = 0; stack + 2U < STACKS; ++stack) {
            const std::uint32_t next = slice + 1U;
            indices.insert(indices.end(), { ring(stack, slice), ring(stack, next), ring(stack + 1U, next) });
            indices.insert(indices.end(), { ring(stack, slice), ring(stack + 1U, next), ring(stack + 1U, slice) });
        }
        indices.insert(indices.end(), { ring(STACKS - 2U, slice), ring(STACKS - 2U, slice + 1U), last });
    }

    const auto add_view = [&gltf](std::span<const std::byte> bytes) {
        gltf["buffers"].push_back(
          { { "byteLength", bytes.size() }, { "uri", "data:application/octet-stream;base64," + base64(bytes) } });
        gltf["bufferViews"].push_back({ { "buffer", gltf["buffers"].size() - 1U }, { "byteLength", bytes.size() } });
        return gltf["bufferViews"].size() - 1U;
    };
    const std::size_t corner_view = add_view(std::as_bytes(std::span(corners)));
    gltf["bufferViews"][corner_view]["byteStride"] = 6U * sizeof(float);
    const std::size_t index_view = add_view(std::as_bytes(std::span(indices)));
    const std::size_t first = gltf["accessors"].size();
    for (const std::size_t offset : { std::size_t{ 0 }, 3U * sizeof(float) }) {
        gltf["accessors"].push_back({ { "bufferView", corner_view },
          { "byteOffset", offset },
          { "componentType", 5126 },
          { "count", corners.size() / 6U },
          { "type", "VEC3" },
          { "min", { -1.0, -1.0, -1.0 } },
          { "max", { 1.0, 1.0, 1.0 } } });
    }
    gltf["accessors"].push_back(
      { { "bufferView", index_view }, { "componentType", 5125 }, { "count", indices.size() }, { "type", "SCALAR" } });
    nlohmann::json &primitive = gltf["meshes"][mesh]["primitives"][0];
    primitive["attributes"] = { { "POSITION", first }, { "NORMAL", first + 1U } };
    primitive["indices"] = first + 2U;
}

nlohmann::json placed_ball(const glm::vec3 &centre, const glm::vec3 &scale)
{ return { { "translation", { centre.x, centre.y, centre.z } }, { "scale", { scale.x, scale.y, scale.z } } }; }

// One ball at each of the places, white whatever lights it unless `material` says otherwise.
std::optional<GltfVariant> write_balls(const char *file_name,
  const std::vector<nlohmann::json> &places,
  const nlohmann::json &material = unlit_material(glm::dvec4(1.0)))
{
    return write_gltf_variant(EMISSIVE_CARD_MODEL, file_name, [&](auto &gltf) {
        gltf["extensionsUsed"] = nlohmann::json::array();
        for (const auto &[name, unused] : material["extensions"].items()) { gltf["extensionsUsed"].push_back(name); }
        std::vector<std::pair<std::size_t, nlohmann::json>> nodes;
        for (const nlohmann::json &place : places) { nodes.emplace_back(0U, place); }
        make_card_scene(gltf, { material }, nodes);
        put_ball_in_mesh(gltf, 0U);
    });
}

// Loads `path` in place of the scene, with levels of detail; the caller places the camera, which a load moves.
void load_with_levels(EngineHarness &harness, const std::string &path)
{
    harness.settings.renderer.lod_enabled = true;
    harness.settings.scene.skybox_enabled = false;
    harness.render_frame();
    harness.scene->beginModelReplaceAsync(path);
    harness.render_frames(SETTLE_FRAMES);
}

// At `eye`, looking down -z; what the renderer picks the levels by there.
LodView look_ahead_from(EngineHarness &harness, const glm::vec3 &eye)
{
    harness.camera->set_camera_position(eye);
    harness.camera->set_orientation(-90.0F, 0.0F);
    const auto height = static_cast<float>(harness.renderer->sceneExtent().height);
    return LodView{ .eye = eye, .focalPx = 0.5F * height / std::tan(glm::radians(45.0F) * 0.5F) };
}

std::vector<uint8_t> frame_with(EngineHarness &harness, bool levels)
{
    harness.settings.renderer.lod_enabled = levels;
    harness.render_frames(SETTLE_FRAMES);
    return frame_of(harness);
}

// The pixels of `drawn` that show nothing `whole` has at them or beside them, or between two of these.
std::size_t pixels_moved_far(const std::vector<uint8_t> &whole, const std::vector<uint8_t> &drawn)
{
    if (whole.empty() || whole.size() != drawn.size()) { return std::max<std::size_t>(whole.size(), 1U); }
    const auto width = static_cast<std::size_t>(WINDOW_WIDTH);
    const std::size_t height = whole.size() / 4U / width;
    std::size_t far = 0;
    for (std::size_t y = 1; y + 1U < height; ++y) {
        for (std::size_t x = 1; x + 1U < width; ++x) {
            if (channel_delta(whole, drawn, y * width + x) == 0) { continue; }
            bool within = true;
            for (std::size_t channel = 0; channel < 3U; ++channel) {
                int least = 255;
                int most = 0;
                for (std::size_t near = 0; near < 9U; ++near) {
                    const std::size_t pixel = (y + near / 3U - 1U) * width + x + near % 3U - 1U;
                    const int value = whole[pixel * 4U + channel];
                    least = std::min(least, value);
                    most = std::max(most, value);
                }
                const int shown = drawn[(y * width + x) * 4U + channel];
                within = within && shown >= least - 2 && shown <= most + 2;
            }
            if (!within) { ++far; }
        }
    }
    return far;
}

std::size_t white_pixels(const std::vector<uint8_t> &frame)
{
    std::size_t white = 0;
    for (std::size_t pixel = 0; pixel < frame.size() / 4U; ++pixel) { white += frame[pixel * 4U] > 128U ? 1U : 0U; }
    return white;
}

}// namespace

// At each distance where a coarser level sets in, the picture is the whole mesh's to a pixel; nearer, the last level's.
TEST(GoldenRender, AFarMeshIsDrawnWithFewerTrianglesAndMovesNoEdgeByAPixel)
{
    SKIP_WITHOUT_GPU();

    const auto ball = write_balls("kataglyphis_lod_ball.gltf", { placed_ball(glm::vec3(0.0F), glm::vec3(1.0F)) });
    ASSERT_TRUE(ball.has_value()) << "could not write the ball";
    const std::string ball_path = ball->string();
    const ScopedModelOverride model_override(ball_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    const ScopedValidationErrorCounter validation;
    harness.useForwardRaster();
    const auto &triangles = harness.feedback.visibility.mesh_triangles;

    look_ahead_from(harness, glm::vec3(0.0F, 0.0F, 60.0F));
    std::ignore = frame_with(harness, true);
    ASSERT_NE(harness.scene->findMesh(0, 0), nullptr);
    EXPECT_TRUE(harness.scene->findMesh(0, 0)->getLevelErrors().empty()) << "levels for a scene loaded without them";
    EXPECT_EQ(triangles, BALL_TRIANGLES) << "the switch alone changed a scene that has no levels";

    load_with_levels(harness, ball_path);
    const Mesh &mesh = *harness.scene->findMesh(0, 0);
    const std::span<const float> errors = mesh.getLevelErrors();
    ASSERT_EQ(errors.size(), 4U);
    for (const RasterPath &path : RASTER_PATHS) {
        SCOPED_TRACE(path.name);
        draw_by(harness, path);
        for (std::uint32_t level = 1; level <= errors.size(); ++level) {
            const float focal = look_ahead_from(harness, glm::vec3(0.0F)).focalPx;
            // From the front of the ball's box.
            const float limit = errors[level - 1U] * focal;
            const auto stand = [&](
                                 float distance) { look_ahead_from(harness, glm::vec3(0.0F, 0.0F, 1.0F + distance)); };
            stand(0.99F * limit);
            std::ignore = frame_with(harness, true);
            EXPECT_EQ(triangles, mesh.getSlice(level - 1U).indexCount / 3U) << "before level " << level;

            stand(1.01F * limit);
            const std::vector<uint8_t> drawn = frame_with(harness, true);
            EXPECT_EQ(triangles, mesh.getSlice(level).indexCount / 3U) << "from level " << level << " on";
            const std::vector<uint8_t> whole = frame_with(harness, false);
            EXPECT_EQ(triangles, BALL_TRIANGLES) << "the switch is off";
            EXPECT_GT(white_pixels(whole), 20U) << "level " << level << ": nothing to compare";
            EXPECT_EQ(pixels_moved_far(whole, drawn), 0U) << "level " << level << " pops";
            GTEST_LOG_(INFO) << path.name << ", level " << level << " from " << limit
                             << " on: " << mesh.getSlice(level).indexCount / 3U << " triangles, "
                             << pixels_apart(whole, drawn) << " of " << white_pixels(whole) << " pixels differ";
        }
        EXPECT_LT(mesh.getSlice(4).indexCount / 3U, BALL_TRIANGLES / 10U);

        const float half_way = 0.5F * errors[0] * look_ahead_from(harness, glm::vec3(0.0F)).focalPx;
        look_ahead_from(harness, glm::vec3(0.0F, 0.0F, 1.0F + half_way));
        const std::vector<uint8_t> near_drawn = frame_with(harness, true);
        EXPECT_EQ(triangles, BALL_TRIANGLES) << "a near mesh lost triangles";
        EXPECT_EQ(pixels_apart(frame_with(harness, false), near_drawn), 0U) << "the near picture changed";
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation.errorCount(), 0);
}

// One mesh near, far, enlarged and mirrored: every place has a level of its own, on the CPU's path and the culler's.
TEST(GoldenRender, EveryPlaceOfASharedMeshIsDrawnAtItsOwnLevelWithAndWithoutOcclusionCulling)
{
    SKIP_WITHOUT_GPU();

    const glm::vec3 one(1.0F);
    const std::vector<nlohmann::json> places = { placed_ball(glm::vec3(0.0F, -1.2F, 0.0F), one),
        placed_ball(glm::vec3(-3.0F, 1.0F, -6.0F), one),
        placed_ball(glm::vec3(4.0F, 2.0F, -14.0F), one),
        placed_ball(glm::vec3(-24.0F, 2.0F, -45.0F), one),
        placed_ball(glm::vec3(-7.0F, 14.0F, -45.0F), one),
        placed_ball(glm::vec3(18.0F, 12.0F, -45.0F), glm::vec3(5.0F)),
        placed_ball(glm::vec3(4.0F, 14.0F, -45.0F), glm::vec3(-1.0F, 1.0F, 1.0F)) };
    const auto balls = write_balls("kataglyphis_lod_places.gltf", places);
    ASSERT_TRUE(balls.has_value()) << "could not write the balls";
    const std::string path_of_balls = balls->string();
    const ScopedModelOverride model_override(path_of_balls.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    ASSERT_TRUE(harness.feedback.offersOcclusionCulling) << "llvmpipe draws indirectly; the feature choice broke";
    load_with_levels(harness, path_of_balls);
    const ScopedValidationErrorCounter validation;
    ASSERT_EQ(harness.scene->getMeshCount(0), 1U) << "the balls do not share their mesh";
    const Mesh &mesh = *harness.scene->findMesh(0, 0);
    ASSERT_EQ(mesh.getInstances().places.size(), places.size());
    const LodView view = look_ahead_from(harness, glm::vec3(0.0F, 0.0F, 3.5F));

    std::uint64_t expected = 0;
    std::set<std::uint32_t> levels;
    for (const glm::mat4 &place : mesh.getInstances().places) {
        const std::uint32_t level = levelOf(view, mesh, place, Kataglyphis::transformAABB(place, mesh.getOwnBounds()));
        levels.insert(level);
        expected += mesh.getSlice(level).indexCount / 3U;
    }
    ASSERT_GE(levels.size(), 3U) << "the places do not tell the levels apart";
    ASSERT_LT(expected, places.size() * BALL_TRIANGLES / 2U);

    const auto &visibility = harness.feedback.visibility;
    for (const RasterPath &path : RASTER_PATHS) {
        SCOPED_TRACE(path.name);
        draw_by(harness, path);
        harness.settings.renderer.occlusion_culling_enabled = false;
        const std::vector<uint8_t> whole = frame_with(harness, false);
        EXPECT_EQ(visibility.mesh_triangles, places.size() * BALL_TRIANGLES);
        const std::vector<uint8_t> drawn = frame_with(harness, true);
        EXPECT_EQ(visibility.mesh_triangles, expected);
        EXPECT_EQ(visibility.meshes_drawn, places.size());
        EXPECT_GT(white_pixels(whole), 1000U) << "nothing to compare";
        EXPECT_EQ(pixels_moved_far(whole, drawn), 0U) << "a place pops";

        harness.settings.renderer.occlusion_culling_enabled = true;
        harness.render_frames(COUNTED_FRAMES);
        EXPECT_EQ(pixels_apart(frame_of(harness), drawn), 0U) << "the culler drew other triangles";
        EXPECT_EQ(visibility.occlusion_considered, places.size());
        EXPECT_EQ(visibility.mesh_triangles, expected) << "the culler's draws are not of the places' levels";

        // The records follow the camera, not only a moved model.
        look_ahead_from(harness, glm::vec3(0.0F, 0.0F, 90.0F));
        harness.render_frames(COUNTED_FRAMES);
        EXPECT_LT(visibility.mesh_triangles, expected) << "a step back changed no level";
        const std::vector<uint8_t> back = frame_of(harness);
        harness.settings.renderer.occlusion_culling_enabled = false;
        harness.render_frames(SETTLE_FRAMES);
        EXPECT_EQ(pixels_apart(frame_of(harness), back), 0U) << "after the step back";
        look_ahead_from(harness, view.eye);
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation.errorCount(), 0);
}

// The edges are those of the triangles drawn, so a coarse ball shows more of its faces between them.
TEST(GoldenRender, TheWireframeShowsTheEdgesOfTheLevelDrawn)
{
    SKIP_WITHOUT_GPU();

    const auto ball = write_balls("kataglyphis_lod_wire.gltf", { placed_ball(glm::vec3(0.0F), glm::vec3(1.0F)) });
    ASSERT_TRUE(ball.has_value()) << "could not write the ball";
    const std::string ball_path = ball->string();
    const ScopedModelOverride model_override(ball_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    load_with_levels(harness, ball_path);
    const ScopedValidationErrorCounter validation;
    const Mesh &mesh = *harness.scene->findMesh(0, 0);
    ASSERT_EQ(mesh.getLevelErrors().size(), 4U);
    harness.settings.renderer.debug_view = DebugView::Wireframe;
    const float focal = look_ahead_from(harness, glm::vec3(0.0F)).focalPx;
    look_ahead_from(harness, glm::vec3(0.0F, 0.0F, 1.0F + 1.01F * mesh.getLevelErrors()[3] * focal));

    for (const RasterPath &path : RASTER_PATHS) {
        SCOPED_TRACE(path.name);
        draw_by(harness, path);
        const std::vector<uint8_t> drawn = frame_with(harness, true);
        const std::vector<uint8_t> whole = frame_with(harness, false);
        const auto brightness = [](const std::vector<uint8_t> &frame) {
            std::uint64_t sum = 0;
            for (std::size_t pixel = 0; pixel < frame.size() / 4U; ++pixel) { sum += frame[pixel * 4U + 1U]; }
            return sum;
        };
        GTEST_LOG_(INFO) << path.name << ": green sums to " << brightness(drawn) << " at the level and to "
                         << brightness(whole) << " whole";
        EXPECT_GT(brightness(drawn), 0U) << "no ball in sight";
        EXPECT_LT(static_cast<double>(brightness(drawn)), 0.9 * static_cast<double>(brightness(whole)))
          << "the level's faces carry the whole mesh's edges";
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation.errorCount(), 0);
}

// The G-buffer holds no sheen, so deferred draws such a mesh again, against the depth of the level it drew before.
TEST(GoldenRender, DeferredDrawsAFarMeshsSheenOverTheSameLevel)
{
    SKIP_WITHOUT_GPU();

    // Black but for the sheen, so a pixel that loses it is black.
    nlohmann::json cloth;
    cloth["pbrMetallicRoughness"] = { { "baseColorFactor", { 0.0, 0.0, 0.0, 1.0 } }, { "metallicFactor", 0.0 } };
    cloth["extensions"]["KHR_materials_specular"] = { { "specularFactor", 0.0 } };
    cloth["extensions"]["KHR_materials_sheen"] = { { "sheenColorFactor", { 1.0, 1.0, 1.0 } },
        { "sheenRoughnessFactor", 0.8 } };
    const auto ball =
      write_balls("kataglyphis_lod_sheen.gltf", { placed_ball(glm::vec3(0.0F), glm::vec3(1.0F)) }, cloth);
    ASSERT_TRUE(ball.has_value()) << "could not write the ball";
    const std::string ball_path = ball->string();
    const ScopedModelOverride model_override(ball_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    load_with_levels(harness, ball_path);
    const ScopedValidationErrorCounter validation;
    set_sun(harness.settings.scene, glm::normalize(glm::vec3(0.4F, 0.5F, 0.8F)));
    const Mesh &mesh = *harness.scene->findMesh(0, 0);
    ASSERT_FALSE(mesh.getLevelErrors().empty());
    const float focal = look_ahead_from(harness, glm::vec3(0.0F)).focalPx;
    look_ahead_from(harness, glm::vec3(0.0F, 0.0F, 1.0F + 1.01F * mesh.getLevelErrors()[0] * focal));

    const auto drawn_by = [&harness, &mesh](const RasterPath &path) {
        draw_by(harness, path);
        std::vector<uint8_t> frame = frame_with(harness, true);
        EXPECT_EQ(harness.feedback.visibility.mesh_triangles, mesh.getSlice(1).indexCount / 3U) << path.name;
        return frame;
    };
    const std::vector<uint8_t> forward = drawn_by(RASTER_PATHS.front());
    const std::vector<uint8_t> deferred = drawn_by(RASTER_PATHS.back());
    ASSERT_EQ(forward.size(), deferred.size());
    std::size_t shown = 0;
    std::size_t apart = 0;
    for (std::size_t pixel = 0; pixel < forward.size() / 4U; ++pixel) {
        shown += forward[pixel * 4U] > 20U ? 1U : 0U;
        apart += channel_delta(forward, deferred, pixel) > 2 ? 1U : 0U;
    }
    GTEST_LOG_(INFO) << apart << " of " << shown << " pixels with a sheen differ";
    EXPECT_GT(shown, 500U) << "no sheen to compare";
    EXPECT_LT(apart, shown / 100U) << "the sheen is another level's than the depth below it";
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation.errorCount(), 0);
}

// The shadow falls before the camera of a ball so far above it that its own level would leave corners in the edge.
TEST(GoldenRender, AShadowIsTheWholeMeshsWhateverLevelTheMeshIsDrawnAt)
{
    SKIP_WITHOUT_GPU();

    constexpr std::array<float, 3> TOWARDS_SUN = { 0.2F, 1.0F, 0.1F };
    const glm::vec3 ground(0.0F, -1.0F, -2.5F);
    const glm::vec3 centre = ground + 45.0F * glm::normalize(glm::vec3(TOWARDS_SUN[0], TOWARDS_SUN[1], TOWARDS_SUN[2]));
    const auto scene = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_lod_shadow.gltf", [&](auto &gltf) {
        nlohmann::json white;
        white["pbrMetallicRoughness"]["baseColorFactor"] = { 1.0, 1.0, 1.0, 1.0 };
        white["pbrMetallicRoughness"]["metallicFactor"] = 0.0;
        make_card_scene(gltf,
          { white, white },
          { { 0U, card_node(ground, glm::vec3(10.0F, 0.0F, 0.0F), glm::vec3(0.0F, 0.0F, -10.0F)) },
            { 1U, placed_ball(centre, glm::vec3(1.0F)) } });
        put_ball_in_mesh(gltf, 1U);
    });
    ASSERT_TRUE(scene.has_value()) << "could not write the ball above the ground";
    const std::string scene_path = scene->string();
    const ScopedModelOverride model_override(scene_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    load_with_levels(harness, scene_path);
    const ScopedValidationErrorCounter validation;
    auto &scene_vars = harness.settings.scene;
    std::copy(TOWARDS_SUN.begin(), TOWARDS_SUN.end(), std::begin(scene_vars.directional_light_direction));
    scene_vars.shadow_distance = 12.0F;
    const LodView view = look_ahead_from(harness, glm::vec3(0.0F, 0.0F, 1.0F));
    const Mesh &ball = *harness.scene->findMesh(0, 1);
    const glm::mat4 model = harness.scene->getModelMatrix(0);
    ASSERT_GE(levelOf(view, ball, model, Kataglyphis::transformAABB(model, ball.getBounds())), 2U)
      << "the ball is not far enough";

    for (const RasterPath &path : RASTER_PATHS) {
        SCOPED_TRACE(path.name);
        draw_by(harness, path);
        const std::vector<uint8_t> whole = frame_with(harness, false);
        const std::vector<uint8_t> levels = frame_with(harness, true);
        EXPECT_EQ(harness.feedback.visibility.meshes_drawn, 1U) << "the ball itself is in sight";
        EXPECT_EQ(harness.feedback.visibility.shadow_casters_drawn, 2U);
        EXPECT_EQ(pixels_apart(whole, levels), 0U) << "the shadow is a level's";
        scene_vars.shadows_enabled = false;
        EXPECT_GT(pixels_apart(frame_with(harness, true), levels), 5000U) << "no shadow to compare";
        scene_vars.shadows_enabled = true;
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation.errorCount(), 0);
}
