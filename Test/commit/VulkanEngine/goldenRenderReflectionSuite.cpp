// Goldens: the deferred path's smooth surfaces mirror the picture where geometry puts it, and only when asked.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "GoldenRenderHarness.hpp"

import kataglyphis.vulkan.renderer;

using namespace Kataglyphis::TestSupport::GoldenRender;
using Kataglyphis::Test::GoldenMetrics::post_display_level;
using Kataglyphis::Test::GoldenMetrics::post_linear_level;

namespace {

// screen_reflection.slang's SSR_EDGE and SSR_FACING.
constexpr float kEdge = 0.1F;
constexpr float kFacing = 0.2F;
constexpr float kHalfFloor = 4.0F;

struct Entry
{
    glm::vec3 point;
    glm::vec3 normal;
};

struct Block
{
    glm::vec3 low;
    glm::vec3 high;

    // Its sides as cards that face outwards.
    [[nodiscard]] std::vector<nlohmann::json> sides() const
    {
        const glm::vec3 centre = 0.5F * (low + high);
        const glm::vec3 size = high - low;
        std::vector<nlohmann::json> cards;
        for (int axis = 0; axis < 3; ++axis) {
            glm::vec3 out(0.0F);
            glm::vec3 u(0.0F);
            glm::vec3 v(0.0F);
            out[axis] = 0.5F * size[axis];
            u[(axis + 1) % 3] = size[(axis + 1) % 3];
            v[(axis + 2) % 3] = size[(axis + 2) % 3];
            cards.push_back(card_node(centre + out, u, v));
            cards.push_back(card_node(centre - out, v, u));
        }
        return cards;
    }

    // Where the ray from `origin` along `way` enters it.
    [[nodiscard]] std::optional<Entry> entered(const glm::vec3 &origin, const glm::vec3 &way) const
    {
        const glm::vec3 a = (low - origin) / way;
        const glm::vec3 b = (high - origin) / way;
        const glm::vec3 enters = glm::min(a, b);
        const glm::vec3 leaves = glm::max(a, b);
        const float t = std::max({ enters.x, enters.y, enters.z });
        if (t < 0.0F || t > std::min({ leaves.x, leaves.y, leaves.z })) { return std::nullopt; }
        const int axis = t == enters.x ? 0 : (t == enters.y ? 1 : 2);
        glm::vec3 normal(0.0F);
        normal[axis] = way[axis] > 0.0F ? -1.0F : 1.0F;
        return Entry{ origin + way * t, normal };
    }
};

constexpr Block kStanding{ glm::vec3(-0.6F, 0.0F, -0.4F), glm::vec3(0.5F, 0.9F, 0.4F) };
constexpr Block kFloating{ glm::vec3(-0.6F, 0.5F, -0.4F), glm::vec3(0.5F, 1.1F, 0.4F) };

nlohmann::json steel(float roughness)
{
    nlohmann::json material;
    material["pbrMetallicRoughness"] = {
        { "baseColorFactor", { 1.0, 1.0, 1.0, 1.0 } }, { "metallicFactor", 1.0 }, { "roughnessFactor", roughness }
    };
    return material;
}

nlohmann::json coated(nlohmann::json material)
{
    material["extensions"]["KHR_materials_clearcoat"]["clearcoatFactor"] = 1.0;
    return material;
}

// A floor about the origin and one block over it.
std::optional<GltfVariant>
  write_block_over_floor(const nlohmann::json &floor, const Block &block, const nlohmann::json &skin)
{
    return write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_mirror_floor.gltf", [&](auto &gltf) {
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit", "KHR_materials_clearcoat" });
        const float side = 2.0F * kHalfFloor;
        std::vector<std::pair<std::size_t, nlohmann::json>> nodes;
        nodes.emplace_back(0U, card_node(glm::vec3(0.0F), glm::vec3(side, 0.0F, 0.0F), glm::vec3(0.0F, 0.0F, -side)));
        for (const nlohmann::json &card : block.sides()) { nodes.emplace_back(1U, card); }
        make_card_scene(gltf, { floor, skin }, nodes);
    });
}

// A photo's level is display light: this one the sky draws at a radiance within a sixtieth of 1.
const auto kFull = static_cast<unsigned char>(std::lround(post_display_level(1.0)));

TempSkybox sky_of(const SkyColour &colour)
{
    return TempSkybox(1, [colour](const glm::vec3 &) { return colour; });
}

// The deferred path under the sky alone, half as large, which keeps a software renderer quick.
GUIRendererSharedVars &use_mirrors_under_the_sky(EngineHarness &harness)
{
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.rasterizationMode = RasterizationMode::Deferred;
    renderer_vars.render_scale = 0.5F;
    renderer_vars.reflections = true;
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = false;
    scene_vars.directional_light_radiance = 0.0F;
    scene_vars.directional_light_ambient = 1.0F;
    return renderer_vars;
}

// Stands `yaw` degrees around the origin and looks down at it.
void stand_around(EngineHarness &harness, float yaw)
{
    constexpr float kPitch = 25.0F;
    constexpr float kRadius = 3.5F;
    const float turn = glm::radians(yaw);
    const float down = glm::radians(kPitch);
    const glm::vec3 aside(std::cos(turn) * std::cos(down), std::sin(down), std::sin(turn) * std::cos(down));
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.3F, 0.0F) + kRadius * aside);
    harness.camera->set_orientation(yaw + 180.0F, -kPitch);
}

struct Picture
{
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<float> rgba;
};

Picture settled_picture(EngineHarness &harness)
{
    Picture picture;
    harness.render_frames(SETTLE_FRAMES);
    picture.rgba = harness.capture_hdr_frame(picture.width, picture.height);
    return picture;
}

// The block's share in what the floor mirrors at each pixel, by geometry; none where the pixel shows no floor.
std::vector<std::optional<float>> mirrored_shares(EngineHarness &harness, const Block &block, const Picture &picture)
{
    const glm::mat4 to_clip = harness_view_projection(harness, picture.width, picture.height);
    const glm::mat4 to_world = glm::inverse(to_clip);
    const glm::vec3 eye = harness.camera->get_camera_position();
    const auto share_at = [&](const glm::vec2 &uv) -> std::optional<float> {
        const glm::vec4 through = to_world * glm::vec4(uv * 2.0F - 1.0F, 0.5F, 1.0F);
        const glm::vec3 way = glm::normalize(glm::vec3(through) / through.w - eye);
        if (way.y >= 0.0F) { return std::nullopt; }
        const glm::vec3 floor = eye - way * (eye.y / way.y);
        if (std::max(std::abs(floor.x), std::abs(floor.z)) > kHalfFloor || block.entered(eye, way)) {
            return std::nullopt;
        }
        const glm::vec3 aside(way.x, -way.y, way.z);
        const std::optional<Entry> met = block.entered(floor, aside);
        if (!met) { return 0.0F; }
        const glm::vec4 seen = to_clip * glm::vec4(met->point, 1.0F);
        const glm::vec2 at = glm::vec2(seen) / seen.w * 0.5F + 0.5F;
        const glm::vec2 inside = glm::clamp(glm::min(at, 1.0F - at) / kEdge, 0.0F, 1.0F);
        // The picture shows no side that looks away from the eye.
        if (glm::dot(met->normal, eye - met->point) <= 0.0F) { return 0.0F; }
        return inside.x * inside.y * std::clamp(glm::dot(met->normal, -aside) / kFacing, 0.0F, 1.0F);
    };
    std::vector<std::optional<float>> shares;
    shares.reserve(static_cast<std::size_t>(picture.width) * picture.height);
    for (uint32_t y = 0; y < picture.height; ++y) {
        for (uint32_t x = 0; x < picture.width; ++x) {
            shares.push_back(share_at(glm::vec2((static_cast<float>(x) + 0.5F) / static_cast<float>(picture.width),
              (static_cast<float>(y) + 0.5F) / static_cast<float>(picture.height))));
        }
    }
    return shares;
}

// A pixel whose neighbours all show the floor and mirror alike, so no edge of the block runs near it.
bool stands_clear(const std::vector<std::optional<float>> &shares, uint32_t width, uint32_t x, uint32_t y)
{
    const std::optional<float> own = shares[static_cast<std::size_t>(y) * width + x];
    for (uint32_t row = y - 1U; own && row <= y + 1U; ++row) {
        for (uint32_t column = x - 1U; column <= x + 1U; ++column) {
            const std::optional<float> beside = shares[static_cast<std::size_t>(row) * width + column];
            if (!beside || std::abs(*beside - *own) > 0.3F) { return false; }
        }
    }
    return own.has_value();
}

struct MirrorCount
{
    std::size_t block = 0;
    std::size_t sky = 0;
    std::size_t wrong = 0;
};

// Counts the floor's pixels that show a red block or a blue sky, and those further than `tolerance` from geometry's.
MirrorCount count_mirrored(const Picture &picture, const std::vector<std::optional<float>> &shares, float tolerance)
{
    MirrorCount count;
    for (uint32_t y = 1; y + 1U < picture.height; ++y) {
        for (uint32_t x = 1; x + 1U < picture.width; ++x) {
            if (!stands_clear(shares, picture.width, x, y)) { continue; }
            const std::size_t pixel = static_cast<std::size_t>(y) * picture.width + x;
            const float expected = shares[pixel].value_or(0.0F);
            const float red = picture.rgba[pixel * 4U];
            const float blue = picture.rgba[pixel * 4U + 2U];
            if (expected > 0.5F) { ++count.block; }
            if (expected == 0.0F) { ++count.sky; }
            if (std::max(std::abs(red - expected), std::abs(blue - (1.0F - expected))) > tolerance) { ++count.wrong; }
        }
    }
    return count;
}

}// namespace

// A red block over steel under a blue sky: the floor is red where a mirrored ray meets a side the picture shows.
TEST(GoldenRender, AMirrorFloorShowsABlockWhereGeometryPutsIt)
{
    SKIP_WITHOUT_GPU();

    const TempSkybox blue = sky_of({ 0, 0, kFull });
    ASSERT_TRUE(blue.written()) << "could not write the blue skybox";
    const ScopedEnvVar use_blue("KATAGLYPHIS_SKYBOX_DIR", blue.string().c_str());
    nlohmann::json glow = steel(1.0F);
    glow["pbrMetallicRoughness"]["baseColorFactor"] = { 0.0, 0.0, 0.0, 1.0 };
    glow["emissiveFactor"] = { 1.0, 0.0, 0.0 };
    const nlohmann::json red = unlit_material(glm::dvec4(1.0, 0.0, 0.0, 1.0));
    struct Rig
    {
        const char *name;
        Block block;
        nlohmann::json skin;
        // A coat takes some of the glow and mirrors some of the sky itself.
        float tolerance;
    };
    const std::vector<Rig> rigs = { Rig{ "standing", kStanding, red, 0.1F },
        Rig{ "floating", kFloating, red, 0.1F },
        Rig{ "standing under a coat, a layered mesh", kStanding, coated(glow), 0.35F } };
    for (const Rig &rig : rigs) {
        const auto scene = write_block_over_floor(steel(0.0F), rig.block, rig.skin);
        ASSERT_TRUE(scene.has_value()) << "could not write the mirror floor";
        const std::string scene_path = scene->string();
        const ScopedModelOverride use_scene(scene_path.c_str());
        EngineHarness harness;
        SKIP_WITHOUT_FRAME_CAPTURE(harness);
        ASSERT_FALSE(harness.renderer->skyIsAnalytic()) << "the blue faces did not load";
        use_mirrors_under_the_sky(harness);
        const ScopedValidationErrorCounter validation_errors;
        harness.render_frames(WARMUP_FRAMES);
        if (!harness.feedback.offersReflections) { GTEST_SKIP() << "the device binds too few textures a stage"; }
        for (const float yaw : { 0.0F, 35.0F, 200.0F }) {
            stand_around(harness, yaw);
            const Picture picture = settled_picture(harness);
            ASSERT_EQ(picture.rgba.size(), static_cast<std::size_t>(picture.width) * picture.height * 4U);
            const MirrorCount found =
              count_mirrored(picture, mirrored_shares(harness, rig.block, picture), rig.tolerance);
            GTEST_LOG_(INFO) << rig.name << " from " << yaw << ": " << found.block << " pixels mirror the block, "
                             << found.sky << " the sky, " << found.wrong << " are off";
            EXPECT_GT(found.block, 1000U) << rig.name << " from " << yaw;
            EXPECT_GT(found.sky, 5000U) << rig.name << " from " << yaw;
            EXPECT_LT(found.wrong * 200U, found.block + found.sky) << rig.name << " from " << yaw;
        }
        EXPECT_FALSE(harness.renderer->hasDeviceLost());
        EXPECT_EQ(validation_errors.errorCount(), 0) << rig.name;
    }
}

// Where all shines alike a mirror cannot tell the block from the sky: what the picture gives, the sky no longer does.
TEST(GoldenRender, AFurnaceShowsNoReflectedLightCountedTwice)
{
    SKIP_WITHOUT_GPU();

    constexpr unsigned char LEVEL = 182;
    const TempSkybox grey = sky_of({ LEVEL, LEVEL, LEVEL });
    ASSERT_TRUE(grey.written()) << "could not write the grey skybox";
    const ScopedEnvVar use_grey("KATAGLYPHIS_SKYBOX_DIR", grey.string().c_str());
    const nlohmann::json as_bright = unlit_material(glm::dvec4(glm::dvec3(post_linear_level(LEVEL)), 1.0));
    for (const float roughness : { 0.05F, 0.35F }) {
        const auto scene = write_block_over_floor(steel(roughness), kStanding, as_bright);
        ASSERT_TRUE(scene.has_value()) << "could not write the furnace";
        const std::string scene_path = scene->string();
        const ScopedModelOverride use_scene(scene_path.c_str());
        EngineHarness harness;
        SKIP_WITHOUT_FRAME_CAPTURE(harness);
        auto &renderer_vars = use_mirrors_under_the_sky(harness);
        stand_around(harness, 35.0F);
        harness.render_frames(WARMUP_FRAMES);
        const Picture with = settled_picture(harness);
        renderer_vars.reflections = false;
        const Picture without = settled_picture(harness);
        ASSERT_FALSE(with.rgba.empty());
        ASSERT_EQ(with.rgba.size(), without.rgba.size());
        float largest = 0.0F;
        for (std::size_t i = 0; i < with.rgba.size(); ++i) {
            largest = std::max(largest, std::abs(with.rgba[i] - without.rgba[i]));
        }
        GTEST_LOG_(INFO) << "roughness " << roughness << ": the largest difference is " << largest;
        EXPECT_LT(largest, 0.01F) << "roughness " << roughness;
        EXPECT_FALSE(harness.renderer->hasDeviceLost());
    }
}

// What the setting leaves alone, to the last bit: a floor past the limit or under a coat, the forward path, and off.
TEST(GoldenRender, ReflectionsLeaveRoughAndCoatedFloorsAndTheForwardPathAlone)
{
    SKIP_WITHOUT_GPU();

    const TempSkybox blue = sky_of({ 0, 0, kFull });
    ASSERT_TRUE(blue.written()) << "could not write the blue skybox";
    const ScopedEnvVar use_blue("KATAGLYPHIS_SKYBOX_DIR", blue.string().c_str());
    struct Floor
    {
        const char *name;
        nlohmann::json material;
        bool mirrors;
    };
    const std::vector<Floor> floors = { Floor{ "smooth", steel(0.05F), true },
        Floor{ "rough", steel(0.41F), false },
        Floor{ "coated", coated(steel(0.05F)), false } };
    for (const Floor &floor : floors) {
        SCOPED_TRACE(floor.name);
        const auto scene =
          write_block_over_floor(floor.material, kStanding, unlit_material(glm::dvec4(1.0, 0.0, 0.0, 1.0)));
        ASSERT_TRUE(scene.has_value()) << "could not write the floor";
        const std::string scene_path = scene->string();
        const ScopedModelOverride use_scene(scene_path.c_str());
        EngineHarness harness;
        SKIP_WITHOUT_FRAME_CAPTURE(harness);
        auto &renderer_vars = use_mirrors_under_the_sky(harness);
        stand_around(harness, 35.0F);
        harness.render_frames(WARMUP_FRAMES);
        const auto drawn = [&](bool reflections, RasterizationMode path) {
            renderer_vars.reflections = reflections;
            renderer_vars.rasterizationMode = path;
            return settled_picture(harness).rgba;
        };
        const std::vector<float> plain = drawn(false, RasterizationMode::Deferred);
        ASSERT_FALSE(plain.empty());
        EXPECT_EQ(harness.renderer->sceneTargetFootprint().reflectionBytes, 0U);
        const std::vector<float> mirrored = drawn(true, RasterizationMode::Deferred);
        EXPECT_EQ(mirrored != plain, floor.mirrors && harness.feedback.offersReflections);
        renderer_vars.reflection_roughness = 0.0F;
        EXPECT_TRUE(drawn(true, RasterizationMode::Deferred) == plain) << "roughness 0 still mirrors";
        renderer_vars.reflection_roughness = GUIRendererSharedVars{}.reflection_roughness;
        const std::vector<float> forward = drawn(false, RasterizationMode::Forward);
        EXPECT_TRUE(drawn(true, RasterizationMode::Forward) == forward) << "the forward path has no reflections";
        EXPECT_TRUE(drawn(false, RasterizationMode::Deferred) == plain) << "reflections left a trace";
        EXPECT_FALSE(harness.renderer->hasDeviceLost());
    }
}

// A black block shows black under SSAO and under rays: the sky leaves by the occlusion that the lighting used.
TEST(GoldenRender, AMirrorLosesTheWholeSkyUnderEitherOcclusion)
{
    SKIP_WITHOUT_GPU();

    const TempSkybox white = sky_of({ 255, 255, 255 });
    ASSERT_TRUE(white.written()) << "could not write the white skybox";
    const ScopedEnvVar use_white("KATAGLYPHIS_SKYBOX_DIR", white.string().c_str());
    const auto scene = write_block_over_floor(steel(0.05F), kStanding, unlit_material(glm::dvec4(0.0, 0.0, 0.0, 1.0)));
    ASSERT_TRUE(scene.has_value()) << "could not write the black block";
    const std::string scene_path = scene->string();
    const ScopedModelOverride use_scene(scene_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = use_mirrors_under_the_sky(harness);
    renderer_vars.ssao_strength = 1.0F;
    stand_around(harness, 35.0F);
    harness.render_frames(WARMUP_FRAMES);
    if (!harness.feedback.offersReflections) { GTEST_SKIP() << "the device binds too few textures a stage"; }
    const auto black_pixels = [&](bool traced) {
        const auto drawn = [&](bool reflections) {
            // Without a pick the rays' samples are dropped, so both pictures start at the first one.
            renderer_vars.traced_ao = false;
            harness.render_frames(SETTLE_FRAMES);
            renderer_vars.traced_ao = traced;
            renderer_vars.reflections = reflections;
            return settled_picture(harness).rgba;
        };
        const std::vector<float> sky = drawn(false);
        const std::vector<float> shown = drawn(true);
        std::size_t black = 0;
        float least = 0.0F;
        for (std::size_t i = 0; i + 3U < std::min(sky.size(), shown.size()); i += 4U) {
            least = std::min(least, shown[i]);
            if (sky[i] > 0.1F && shown[i] < 0.02F * sky[i]) { ++black; }
        }
        EXPECT_GT(least, -0.001F) << "a pixel owes light";
        return black;
    };
    const std::size_t by_ssao = black_pixels(false);
    EXPECT_GT(by_ssao, 1000U) << "the floor mirrors no block";
    if (harness.renderer->supportsHardwareRaytracing()) {
        const std::size_t by_rays = black_pixels(true);
        GTEST_LOG_(INFO) << by_ssao << " pixels show the black block under SSAO, " << by_rays << " under rays";
        EXPECT_GT(by_rays * 10U, by_ssao * 9U);
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}
