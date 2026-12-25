// Goldens: the path tracer draws from glowing surfaces with the mean the bounces find and less noise, either traversal.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Last: it imports the engine.
#include "PathTracedPictures.hpp"

import kataglyphis.vulkan.renderer;

using namespace Kataglyphis::TestSupport::GoldenRender;

namespace {

using Kataglyphis::TestSupport::GltfVariant;

// Beside the camera's view of the wall at the origin and a unit before it.
constexpr glm::vec3 kAside(1.5F, 0.1F, 1.0F);
constexpr float kGlow = 12.0F;

nlohmann::json white(float roughness, float metallic)
{
    nlohmann::json material;
    material["pbrMetallicRoughness"] = {
        { "baseColorFactor", { 0.9, 0.9, 0.9, 1.0 } }, { "metallicFactor", metallic }, { "roughnessFactor", roughness }
    };
    return material;
}

// `material` sending out `strength` of a warm light.
nlohmann::json glowing(nlohmann::json material, float strength)
{
    material["emissiveFactor"] = { 1.0, 0.5, 0.25 };
    material["extensions"]["KHR_materials_emissive_strength"]["emissiveStrength"] = strength;
    return material;
}

using Nodes = std::vector<std::pair<std::size_t, nlohmann::json>>;

// A wall of `wall` that faces +z at the origin, and before it nodes of the materials that follow.
std::optional<GltfVariant> write_wall_and_lamps(const char *fixture,
  const nlohmann::json &wall,
  const std::function<std::vector<nlohmann::json>(const nlohmann::json &)> &lampMaterials,
  Nodes lamps)
{
    return write_gltf_variant(fixture, "kataglyphis_lamps.gltf", [&](auto &gltf) {
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_emissive_strength" });
        std::vector<nlohmann::json> materials{ wall };
        for (nlohmann::json &lamp : lampMaterials(gltf["materials"][0])) { materials.push_back(std::move(lamp)); }
        lamps.emplace_back(0U, card_node(glm::vec3(0.0F), glm::vec3(6.0F, 0.0F, 0.0F), glm::vec3(0.0F, 6.0F, 0.0F)));
        make_card_scene(gltf, materials, lamps);
    });
}

// A lamp that looks at the wall, `size` across and high.
nlohmann::json lamp_node(const glm::vec3 &centre, const glm::vec2 &size)
{ return card_node(centre, glm::vec3(-size.x, 0.0F, 0.0F), glm::vec3(0.0F, size.y, 0.0F)); }

// The same card behind its own mirror, so its world winding is turned.
nlohmann::json mirrored_lamp_node(const glm::vec3 &centre, const glm::vec2 &size)
{
    nlohmann::json node = lamp_node(centre, size);
    node["matrix"][0] = size.x;
    return node;
}

// Path traces the scene small, by the light of its lamps alone, from a unit before the wall.
void path_trace_the_lamps_light(EngineHarness &harness)
{
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.pathTracing = true;
    renderer_vars.pathTracingSamplesPerPixel = 16;
    renderer_vars.pathTracingMaxBounces = 2;
    renderer_vars.render_scale = 0.25F;
    harness.settings.scene.directional_light_radiance = 0.0F;
    harness.settings.scene.directional_light_ambient = 0.0F;
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, 1.0F));
    harness.camera->set_orientation(-90.0F, 0.0F);
}

PicturePair with_and_without_draws(EngineHarness &harness, int frames)
{ return with_and_without(harness, harness.settings.renderer.pathTracingSampleEmitters, frames); }

}// namespace

// The draws find a lamp a tenth across in every sample, a bounce in few; a wide one tells whether the means agree.
TEST(GoldenRender, DrawingASmallLampQuietsAWallAndKeepsItsMean)
{
    SKIP_WITHOUT_GPU();

    for (const auto &[name, wall] :
      { std::pair{ "plastic", white(0.5F, 0.0F) }, std::pair{ "metal", white(0.4F, 1.0F) } }) {
        for (const bool small : { true, false }) {
            SCOPED_TRACE(std::string(small ? "a small lamp before " : "a wide lamp before ") + name);
            const float width = small ? 0.1F : 0.8F;
            const auto room = write_wall_and_lamps(EMISSIVE_CARD_MODEL,
              wall,
              [small](const nlohmann::json &) {
                  return std::vector{ glowing(white(0.5F, 0.0F), small ? 25.0F * kGlow : kGlow) };
              },
              { { 1U, lamp_node(kAside, glm::vec2(width)) } });
            ASSERT_TRUE(room.has_value()) << "could not write the lamp";
            const std::string room_path = room->string();
            const ScopedModelOverride use_room(room_path.c_str());
            EngineHarness harness;
            SKIP_WITHOUT_FRAME_CAPTURE(harness);
            if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "no ray tracing on this device"; }
            ScopedValidationErrorCounter errors;
            path_trace_the_lamps_light(harness);
            harness.render_frames(WARMUP_FRAMES);
            ASSERT_TRUE(harness.feedback.tracingReady) << "nothing was path traced";
            const PicturePair pictures = with_and_without_draws(harness, small ? 4 : 12);
            ASSERT_FALSE(harness.renderer->hasDeviceLost());
            EXPECT_EQ(errors.errorCount(), 0);
            if (small) {
                expect_less_noise(pictures, 5.0);
            } else {
                expect_one_mean(pictures, 0.03);
            }
        }
    }
}

// Cut-outs, glass and the places of one mesh, turned, mirrored and stretched: each sends what a bounce finds on it.
TEST(GoldenRender, ALampOfAnyMaterialAndPlaceSendsWhatABounceFinds)
{
    SKIP_WITHOUT_GPU();

    struct Room
    {
        const char *name;
        const char *fixture;
        std::function<std::vector<nlohmann::json>(const nlohmann::json &)> materials;
        Nodes lamps;
        int bounces;
    };
    const glm::vec3 left(-kAside.x, kAside.y, kAside.z);
    const auto of_glass = [](const nlohmann::json &) {
        nlohmann::json glass = glowing(white(0.5F, 0.0F), kGlow);
        glass["pbrMetallicRoughness"]["baseColorFactor"][3] = 0.4;
        glass["alphaMode"] = "BLEND";
        nlohmann::json pane = white(0.5F, 0.0F);
        pane["pbrMetallicRoughness"]["baseColorFactor"][3] = 0.5;
        pane["alphaMode"] = "BLEND";
        pane["doubleSided"] = true;
        return std::vector{ glass, pane };
    };
    const std::vector<Room> rooms = {
        // The holes glow in the material too, and let the second lamp's light through.
        Room{ "a cut-out lamp before another",
          MASK_CARD_MODEL,
          [](const nlohmann::json &cutout) {
              return std::vector{ glowing(cutout, kGlow), glowing(white(0.5F, 0.0F), kGlow) };
          },
          { { 1U, lamp_node(kAside, glm::vec2(1.2F)) },
            { 2U, lamp_node(kAside + glm::vec3(0.3F, 0.0F, 0.4F), glm::vec2(0.5F)) } },
          2 },
        Room{ "lamps of glass behind a pane",
          EMISSIVE_CARD_MODEL,
          of_glass,
          { { 1U, lamp_node(kAside, glm::vec2(1.0F)) },
            { 1U, mirrored_lamp_node(left, glm::vec2(1.0F)) },
            { 2U, card_node(glm::vec3(0.0F, 0.0F, 0.5F), glm::vec3(5.0F, 0.0F, 0.0F), glm::vec3(0.0F, 5.0F, 0.0F)) } },
          3 },
        Room{ "three places of one lamp",
          EMISSIVE_CARD_MODEL,
          [](const nlohmann::json &) { return std::vector{ glowing(white(0.5F, 0.0F), kGlow) }; },
          { { 1U, card_node(kAside, glm::vec3(-0.5F, 0.0F, 0.3F), glm::vec3(0.0F, 0.6F, 0.0F)) },
            { 1U, mirrored_lamp_node(left, glm::vec2(0.9F, 0.3F)) },
            { 1U, lamp_node(glm::vec3(0.0F, 1.4F, 0.9F), glm::vec2(0.2F, 0.5F)) } },
          4 },
    };
    for (const Room &from : rooms) {
        SCOPED_TRACE(from.name);
        const auto room = write_wall_and_lamps(from.fixture, white(0.5F, 0.0F), from.materials, from.lamps);
        ASSERT_TRUE(room.has_value()) << "could not write the room";
        const std::string room_path = room->string();
        const ScopedModelOverride use_room(room_path.c_str());
        EngineHarness harness;
        SKIP_WITHOUT_FRAME_CAPTURE(harness);
        if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "no ray tracing on this device"; }
        path_trace_the_lamps_light(harness);
        harness.settings.renderer.pathTracingMaxBounces = from.bounces;
        harness.render_frames(WARMUP_FRAMES);
        ASSERT_TRUE(harness.feedback.tracingReady) << "nothing was path traced";
        const PicturePair pictures = with_and_without_draws(harness, 16);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        expect_one_mean(pictures, 0.03);
    }
}

// Lamps in models of their own: added, then moved. Stale places would light the wall from where no lamp is.
TEST(GoldenRender, LampsAreDrawnWhereTheirModelsStand)
{
    SKIP_WITHOUT_GPU();

    const auto bare = write_wall_and_lamps(
      EMISSIVE_CARD_MODEL, white(0.5F, 0.0F), [](const nlohmann::json &) { return std::vector<nlohmann::json>{}; }, {});
    const auto lamp = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_lamp.gltf", [](auto &gltf) {
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_emissive_strength" });
        make_card_scene(
          gltf, { glowing(white(0.5F, 0.0F), kGlow) }, { { 0U, lamp_node(glm::vec3(0.0F), glm::vec2(0.6F)) } });
    });
    ASSERT_TRUE(bare.has_value() && lamp.has_value()) << "could not write the scene";
    const std::string bare_path = bare->string();
    const ScopedModelOverride use_bare(bare_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "no ray tracing on this device"; }
    ScopedValidationErrorCounter errors;
    path_trace_the_lamps_light(harness);
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_TRUE(harness.feedback.tracingReady) << "nothing was path traced";

    const glm::mat4 right = glm::translate(glm::mat4(1.0F), kAside);
    const glm::mat4 left =
      glm::scale(glm::translate(glm::mat4(1.0F), glm::vec3(-kAside.x, 0.0F, 1.2F)), glm::vec3(-1.5F, 1.0F, 1.0F));
    double last = 0.0;
    for (const glm::mat4 &placement : { right, left }) {
        ASSERT_TRUE(harness.renderer->addModel(lamp->string(), placement).has_value()) << "adding a lamp failed";
        harness.render_frames(SETTLE_FRAMES);
        const PicturePair pictures = with_and_without_draws(harness, 12);
        expect_one_mean(pictures, 0.03);
        expect_less_noise(pictures, 1.5);
        const double level = channel_mean(pictures.without, 0U);
        EXPECT_GT(level, 1.1 * last) << "the added lamp lights nothing";
        last = level;
    }

    // The wall steps back from both lamps, and its model is the one whose objects lie before theirs.
    harness.settings.scene.selected_model_index = 0;
    harness.settings.scene.model_position[2] -= 1.0F;
    harness.settings.scene.model_transform_changed = true;
    harness.render_frames(SETTLE_FRAMES);
    expect_one_mean(with_and_without_draws(harness, 12), 0.03);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(errors.errorCount(), 0);
}

// A clip bends one lamp, grows another and moves a third: draws at the pose of the file would miss them.
TEST(GoldenRender, APosedLampIsDrawnWhereItsClipPutsIt)
{
    SKIP_WITHOUT_GPU();

    const auto moving = GltfVariant::create(Kataglyphis::TestSupport::oxidantGltfFixture("moving_parts.gltf"),
      "kataglyphis_moving_lamps.gltf",
      [](auto &gltf) {
          gltf["extensionsUsed"].push_back("KHR_materials_emissive_strength");
          gltf["extensions"]["KHR_lights_punctual"]["lights"][0]["intensity"] = 0.0;
          for (std::size_t part = 1; part < 4U; ++part) {
              gltf["materials"][part] = glowing(gltf["materials"][part], 4.0F);
          }
      });
    ASSERT_TRUE(moving.has_value()) << "could not write the moving lamps";
    const std::string moving_path = moving->string();
    const ScopedModelOverride use_moving(moving_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "no ray tracing on this device"; }
    ScopedValidationErrorCounter errors;
    path_trace_the_lamps_light(harness);
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.3F, 5.5F));
    const std::array<Kataglyphis::AnimationClock, 2> clocks{
        Kataglyphis::AnimationClock{ .clip = 0, .playing = false, .speed = 1.0F, .timeS = 1.0F },
        Kataglyphis::AnimationClock{ .clip = 1, .playing = false, .speed = 1.0F, .timeS = 0.75F }
    };
    for (const Kataglyphis::AnimationClock &clock : clocks) {
        SCOPED_TRACE(clock.clip == 0 ? "the first clip" : "the mirroring clip");
        harness.settings.scene.animation = clock;
        harness.render_frames(WARMUP_FRAMES);
        ASSERT_TRUE(harness.feedback.tracingReady) << "nothing was path traced";
        expect_one_mean(with_and_without_draws(harness, 16), 0.03);
    }
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(errors.errorCount(), 0);
}

// One segment has no bounce to share a lamp with, the furnace no lamps, and a dark scene keeps its old numbers.
TEST(GoldenRender, NothingChangesWhereTheLampDrawsHaveNoPart)
{
    SKIP_WITHOUT_GPU();

    const auto expect_unmoved = [](EngineHarness &harness, const char *name) {
        const PicturePair pictures = with_and_without_draws(harness, 2);
        EXPECT_GT(channel_mean(pictures.with, 0U), 0.01) << name << ": black";
        EXPECT_TRUE(pictures.with == pictures.without) << name << ": the draws change the picture";
    };
    for (const bool lit : { true, false }) {
        const auto room = write_wall_and_lamps(EMISSIVE_CARD_MODEL,
          white(0.5F, 0.0F),
          [lit](const nlohmann::json &) {
              return std::vector{ lit ? glowing(white(0.5F, 0.0F), kGlow) : white(0.5F, 0.0F) };
          },
          { { 1U, lamp_node(kAside, glm::vec2(0.8F)) } });
        ASSERT_TRUE(room.has_value()) << "could not write the room";
        const std::string room_path = room->string();
        const ScopedModelOverride use_room(room_path.c_str());
        EngineHarness harness;
        SKIP_WITHOUT_FRAME_CAPTURE(harness);
        if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "no ray tracing on this device"; }
        path_trace_the_lamps_light(harness);
        // The sun lights the wall where the lamp has no part.
        auto &scene_vars = harness.settings.scene;
        scene_vars.directional_light_radiance = 2.0F;
        const glm::vec3 towards_sun(0.2F, 0.4F, 0.9F);
        for (int axis = 0; axis < 3; ++axis) { scene_vars.directional_light_direction[axis] = towards_sun[axis]; }
        harness.render_frames(WARMUP_FRAMES);
        ASSERT_TRUE(harness.feedback.tracingReady) << "nothing was path traced";
        if (!lit) {
            expect_unmoved(harness, "nothing glows");
            continue;
        }
        const PicturePair drawn = with_and_without_draws(harness, 2);
        EXPECT_TRUE(drawn.with != drawn.without) << "the draws change nothing at all";
        harness.settings.renderer.pathTracingMaxBounces = 1;
        expect_unmoved(harness, "one segment");
        harness.settings.renderer.pathTracingMaxBounces = 3;
        harness.settings.renderer.pathTracingFurnace = true;
        expect_unmoved(harness, "the furnace");
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
    }
}
