// Goldens: the drawn sky, its ambient and IBL light, the HDR target, and post's encode and FXAA.

#include "ScopedTempDir.hpp"
#include "scene/sky_box/SkyBaker.hpp"

#include <glm/gtc/type_ptr.hpp>

// Last: it imports the engine.
#include "GoldenRenderHarness.hpp"

import kataglyphis.vulkan.renderer;

using namespace Kataglyphis::TestSupport::GoldenRender;

namespace {

using Kataglyphis::Test::GoldenMetrics::post_display_level;

// Every texel finite and at most hdr_safe.slang's HDR_MAX, and the largest one, from an RGBA float capture.
struct HdrRange
{
    size_t non_finite = 0;
    float largest = 0.0F;
};

HdrRange hdr_range(const std::vector<float> &rgba)
{
    HdrRange range;
    for (size_t i = 0; i < rgba.size(); ++i) {
        if (i % 4U == 3U) { continue; }
        if (!std::isfinite(rgba[i])) {
            ++range.non_finite;
            continue;
        }
        range.largest = std::max(range.largest, rgba[i]);
    }
    return range;
}

// The default photo sky's sun, measured from its faces: the centroid of the saturated texels around it.
glm::vec3 photo_sky_sun() { return glm::normalize(glm::vec3(0.6248F, 0.6769F, 0.3891F)); }

}// namespace

// Without OxidANT's analytic_ambient shadowed ground was black; linear HDR reads the term as the shaders wrote it.
TEST(GoldenRender, TheSkyLightsShadowedGroundInEveryRasterAndRayTracedFrame)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride use_shadow_rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = true;
    // The whole sun leaves the shadow, as the ray tracer's binary shadow ray takes it.
    scene_vars.cascaded_shadow_intensity = 1.0F;
    harness.camera->set_camera_position(glm::vec3(0.0F, 6.0F, 26.0F));
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    struct Mode
    {
        const char *name;
        RasterizationMode raster;
        bool raytracing;
    };
    std::vector<Mode> modes = { Mode{ "forward", RasterizationMode::Forward, false },
        Mode{ "deferred", RasterizationMode::Deferred, false } };
    if (harness.renderer->tracesRays()) { modes.push_back(Mode{ "ray traced", RasterizationMode::Forward, true }); }
    const float default_ambient = GUISceneSharedVars{}.directional_light_ambient;
    const std::array<float, 3> ambients{ 0.0F, default_ambient, kMaxAmbient };
    std::vector<glm::dvec3> at_default;
    for (const Mode &mode : modes) {
        SCOPED_TRACE(mode.name);
        renderer_vars.rasterizationMode = mode.raster;
        renderer_vars.raytracing = mode.raytracing;
        std::array<glm::dvec3, 3> means{};
        size_t core_pixels = 0;
        for (size_t i = 0; i < ambients.size(); ++i) {
            scene_vars.directional_light_ambient = ambients[i];
            harness.render_frames(SETTLE_FRAMES);
            uint32_t width = 0;
            uint32_t height = 0;
            const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
            ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
            ASSERT_EQ(radiance.size(), static_cast<size_t>(width) * height * 4U);
            const glm::vec3 travel = -glm::vec3(scene_vars.directional_light_direction[0],
              scene_vars.directional_light_direction[1],
              scene_vars.directional_light_direction[2]);
            const GroundShadowPrediction prediction =
              predict_ground_shadow(harness_inverse_view_projection(harness, width, height),
                width,
                height,
                SHADOW_RIG_GROUND,
                SHADOW_RIG_SLAB,
                travel);
            // Past the widest PCF footprint and a cascade texel either side of the analytic edge.
            constexpr uint32_t CORE_BAND_PX = 6U;
            const std::vector<bool> core = shadow_core(prediction.pixels, width, height, CORE_BAND_PX);
            glm::dvec3 sum(0.0);
            core_pixels = 0;
            for (size_t pixel = 0; pixel < core.size(); ++pixel) {
                if (!core[pixel]) { continue; }
                sum += glm::dvec3(radiance[pixel * 4U], radiance[pixel * 4U + 1U], radiance[pixel * 4U + 2U]);
                ++core_pixels;
            }
            ASSERT_GT(core_pixels, 2000U) << "Too little shadow in view; the test measures nothing.";
            means[i] = sum / static_cast<double>(core_pixels);
            GTEST_LOG_(INFO) << mode.name << ", ambient " << ambients[i] << ": " << core_pixels
                             << " shadowed ground px, mean radiance (" << means[i].r << ", " << means[i].g << ", "
                             << means[i].b << ")";
        }
        at_default.push_back(means[1]);

        // Without the sky the shadow holds no light at all: the sun is the only other light in the rig.
        EXPECT_LT(std::max({ means[0].r, means[0].g, means[0].b }), 1e-3) << "light in the shadow at ambient 0";
        // The irradiance of an upward face is the zenith's, blue (0.09, 0.16, 0.35): no grey constant passes.
        EXPECT_GT(means[1].b, 0.02) << "the default ambient leaves the shadow unlit";
        EXPECT_GT(means[1].b, 2.0 * means[1].r) << "the shadow's light is not the sky's blue";
        // The slider scales the term and nothing else: 2 / 0.35 in every channel, linear in the HDR target.
        const double expected_ratio = static_cast<double>(kMaxAmbient) / static_cast<double>(default_ambient);
        for (int c = 0; c < 3; ++c) {
            EXPECT_NEAR(means[2][c] / means[1][c], expected_ratio, 0.02 * expected_ratio)
              << "channel " << c << " does not scale with the Ambient slider";
        }
    }
    // One shared function: the three shaders put the same sky into the same shadow.
    for (size_t m = 1; m < at_default.size(); ++m) {
        for (int c = 0; c < 3; ++c) {
            EXPECT_NEAR(at_default[m][c], at_default[0][c], 0.05 * at_default[0][c])
              << modes[m].name << " lights the shadow unlike forward, channel " << c;
        }
    }
}

// brdf_direct's GGX lobe carries the sun, so a sun disk in the ambient kept a mirror's glint inside the sun's shadow.
TEST(GoldenRender, AMirrorInTheSunsShadowReflectsTheSkyAndNoSun)
{
    SKIP_WITHOUT_GPU();

    const auto mirror = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_mirror_card.gltf", [](auto &gltf) {
        auto &material = gltf["materials"][0];
        material["pbrMetallicRoughness"] = {
            { "baseColorFactor", { 0.9, 0.9, 0.9, 1.0 } }, { "metallicFactor", 1.0 }, { "roughnessFactor", 0.05 }
        };
        material["emissiveFactor"] = { 0.0, 0.0, 0.0 };
    });
    ASSERT_TRUE(mirror.has_value()) << "could not write the mirror card";
    // The analytic sky's bake: it has no sun disk, and its brightest radiance, the horizon's, bounds the reflection.
    const ScopedEnvVar analytic_sky("KATAGLYPHIS_SKYBOX_DIR", "Resources/Textures/Skybox/no-such-sky");

    const ScopedModelOverride use_shadow_rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = true;
    scene_vars.cascaded_shadow_intensity = 1.0F;
    harness.camera->set_camera_position(glm::vec3(0.0F, 6.0F, 26.0F));
    harness.render_frames(WARMUP_FRAMES);

    // Under the slab, which shadows it from the sun, turned so the eye sees the sun mirrored in its centre.
    const glm::vec3 centre(0.0F, 2.0F, -4.0F);
    const glm::vec3 to_sun = glm::normalize(glm::vec3(scene_vars.directional_light_direction[0],
      scene_vars.directional_light_direction[1],
      scene_vars.directional_light_direction[2]));
    const glm::vec3 mirror_normal =
      glm::normalize(to_sun + glm::normalize(harness.camera->get_camera_position() - centre));
    const glm::vec3 card_normal(0.0F, 0.0F, 1.0F);
    const glm::mat4 placement = glm::translate(glm::mat4(1.0F), centre)
                                * glm::rotate(glm::mat4(1.0F),
                                  std::acos(glm::dot(card_normal, mirror_normal)),
                                  glm::normalize(glm::cross(card_normal, mirror_normal)))
                                * glm::scale(glm::mat4(1.0F), glm::vec3(2.0F));
    ASSERT_TRUE(harness.renderer->addModel(mirror->string(), placement).has_value()) << "adding the mirror failed";
    harness.render_frames(SETTLE_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    struct Mode
    {
        const char *name;
        RasterizationMode raster;
        bool raytracing;
    };
    std::vector<Mode> modes = { Mode{ "forward", RasterizationMode::Forward, false },
        Mode{ "deferred", RasterizationMode::Deferred, false } };
    if (harness.renderer->tracesRays()) { modes.push_back(Mode{ "ray traced", RasterizationMode::Forward, true }); }
    const float brightest_sky = std::max(
      { Kataglyphis::kAnalyticSkyHorizon.r, Kataglyphis::kAnalyticSkyHorizon.g, Kataglyphis::kAnalyticSkyHorizon.b });
    for (const Mode &mode : modes) {
        SCOPED_TRACE(mode.name);
        renderer_vars.rasterizationMode = mode.raster;
        renderer_vars.raytracing = mode.raytracing;
        std::array<glm::dvec3, 2> means{};
        for (size_t i = 0; i < means.size(); ++i) {
            scene_vars.directional_light_ambient = i == 0U ? 0.0F : kMaxAmbient;
            harness.render_frames(SETTLE_FRAMES);
            uint32_t width = 0;
            uint32_t height = 0;
            const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
            ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
            ASSERT_EQ(radiance.size(), static_cast<size_t>(width) * height * 4U);
            const glm::vec4 clip =
              glm::inverse(harness_inverse_view_projection(harness, width, height)) * glm::vec4(centre, 1.0F);
            const auto px = static_cast<int>((clip.x / clip.w * 0.5F + 0.5F) * static_cast<float>(width));
            const auto py = static_cast<int>((clip.y / clip.w * 0.5F + 0.5F) * static_cast<float>(height));
            ASSERT_TRUE(px >= 3 && py >= 3 && px + 3 < static_cast<int>(width) && py + 3 < static_cast<int>(height))
              << "the mirror's centre projects to (" << px << ", " << py << "), outside the frame";
            glm::dvec3 sum(0.0);
            for (int y = py - 3; y <= py + 3; ++y) {
                for (int x = px - 3; x <= px + 3; ++x) {
                    const float *texel = &radiance[(static_cast<size_t>(y) * width + static_cast<size_t>(x)) * 4U];
                    sum += glm::dvec3(texel[0], texel[1], texel[2]);
                }
            }
            means[i] = sum / 49.0;
            GTEST_LOG_(INFO) << mode.name << ", ambient " << scene_vars.directional_light_ambient << ": mirror at ("
                             << px << ", " << py << "), mean radiance (" << means[i].r << ", " << means[i].g << ", "
                             << means[i].b << ")";
        }
        EXPECT_LT(std::max({ means[0].r, means[0].g, means[0].b }), 1e-3)
          << "the mirror is lit at ambient 0: the slab no longer shadows it, so the test measures nothing";
        // Per unit of Ambient a surface returns at most the sky it reflects: the brightest radiance is the horizon's.
        const glm::dvec3 gain = (means[1] - means[0]) / static_cast<double>(kMaxAmbient);
        for (int c = 0; c < 3; ++c) {
            EXPECT_LE(gain[c], 1.02 * static_cast<double>(brightest_sky))
              << "channel " << c << ": the ambient put the sun into its shadow";
        }
        EXPECT_GT(gain.b, 0.2) << "the mirror reflects no sky";
    }
}

// The direction a cube face's texel looks along, u and v from its top left; the faces lie in SKYBOX_FACES's order.
glm::vec3 face_direction(std::size_t face, float u, float v)
{
    const float a = 2.0F * u - 1.0F;
    const float b = 1.0F - 2.0F * v;
    const std::array<glm::vec3, 6> through = { glm::vec3(1.0F, b, -a),
        glm::vec3(-1.0F, b, a),
        glm::vec3(a, 1.0F, -b),
        glm::vec3(a, -1.0F, b),
        glm::vec3(a, b, 1.0F),
        glm::vec3(-a, b, -1.0F) };
    return glm::normalize(through[face]);
}

using SkyColour = std::array<unsigned char, 3>;

// A skybox in a temp folder for KATAGLYPHIS_SKYBOX_DIR, removed with the handle.
class TempSkybox
{
  public:
    // Six faces `size` texels wide, each texel in the colour of the direction it looks along.
    TempSkybox(int size, const std::function<SkyColour(const glm::vec3 &)> &colour)
    {
        constexpr std::array<const char *, 6> kFaces = { "RT.png", "LF.png", "UP.png", "DN.png", "FT.png", "BK.png" };
        for (std::size_t face = 0; face < kFaces.size(); ++face) {
            std::vector<unsigned char> texels;
            for (int row = 0; row < size; ++row) {
                for (int column = 0; column < size; ++column) {
                    const glm::vec2 at((static_cast<float>(column) + 0.5F) / static_cast<float>(size),
                      (static_cast<float>(row) + 0.5F) / static_cast<float>(size));
                    const SkyColour texel = colour(face_direction(face, at.x, at.y));
                    texels.insert(texels.end(), texel.begin(), texel.end());
                }
            }
            const std::string path = (dir_.path() / kFaces[face]).string();
            written_ = written_ && stbi_write_png(path.c_str(), size, size, 3, texels.data(), size * 3) != 0;
        }
    }

    [[nodiscard]] bool written() const { return written_; }
    [[nodiscard]] std::string string() const { return dir_.path().string(); }

  private:
    Kataglyphis::TestSupport::ScopedTempDir dir_{ "sky" };
    bool written_{ !dir_.path().empty() };
};

// One red all around, whose bake must light a card red.
TempSkybox red_skybox()
{
    return TempSkybox(1, [](const glm::vec3 &) { return SkyColour{ 200, 30, 30 }; });
}

// The mean HDR radiance of the 7x7 pixels around where world_point projects; nullopt when it falls off the frame.
std::optional<glm::dvec3> mean_radiance_at(EngineHarness &harness,
  const std::vector<float> &radiance,
  uint32_t width,
  uint32_t height,
  const glm::vec3 &world_point)
{
    const glm::vec4 clip =
      glm::inverse(harness_inverse_view_projection(harness, width, height)) * glm::vec4(world_point, 1.0F);
    const auto px = static_cast<int>((clip.x / clip.w * 0.5F + 0.5F) * static_cast<float>(width));
    const auto py = static_cast<int>((clip.y / clip.w * 0.5F + 0.5F) * static_cast<float>(height));
    if (px < 3 || py < 3 || px + 3 >= static_cast<int>(width) || py + 3 >= static_cast<int>(height)) {
        return std::nullopt;
    }
    glm::dvec3 sum(0.0);
    for (int y = py - 3; y <= py + 3; ++y) {
        for (int x = px - 3; x <= px + 3; ++x) {
            const float *texel = &radiance[(static_cast<size_t>(y) * width + static_cast<size_t>(x)) * 4U];
            sum += glm::dvec3(texel[0], texel[1], texel[2]);
        }
    }
    return sum / 49.0;
}

// A white, fully rough dielectric card: what reaches the eye from it is its irradiance, nothing glossy.
std::optional<Kataglyphis::TestSupport::GltfVariant> write_white_card(const char *file_name,
  const std::function<void(nlohmann::json &)> &extra = {})
{
    return write_gltf_variant(EMISSIVE_CARD_MODEL, file_name, [&extra](auto &gltf) {
        auto &material = gltf["materials"][0];
        material["pbrMetallicRoughness"] = {
            { "baseColorFactor", { 0.9, 0.9, 0.9, 1.0 } }, { "metallicFactor", 0.0 }, { "roughnessFactor", 1.0 }
        };
        material["emissiveFactor"] = { 0.0, 0.0, 0.0 };
        if (extra) { extra(gltf); }
    });
}

struct LitMode
{
    const char *name;
    RasterizationMode raster;
    bool raytracing;
};

std::vector<LitMode> raster_and_ray_traced_modes(EngineHarness &harness)
{
    std::vector<LitMode> modes = { LitMode{ "forward", RasterizationMode::Forward, false },
        LitMode{ "deferred", RasterizationMode::Deferred, false } };
    if (harness.renderer->tracesRays()) { modes.push_back(LitMode{ "ray traced", RasterizationMode::Forward, true }); }
    return modes;
}

// The skybox's bake lights the scene, as the Rust renderer's does: a red sky lights a white card red in every mode.
TEST(GoldenRender, TheDrawnSkyboxLightsACardThroughItsBakeInEveryMode)
{
    SKIP_WITHOUT_GPU();

    const TempSkybox red_sky = red_skybox();
    ASSERT_TRUE(red_sky.written()) << "could not write the red skybox";
    const ScopedEnvVar use_red_sky("KATAGLYPHIS_SKYBOX_DIR", red_sky.string().c_str());
    const auto card = write_white_card("kataglyphis_sky_lit_card.gltf");
    ASSERT_TRUE(card.has_value()) << "could not write the white card";

    const ScopedModelOverride use_shadow_rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    ASSERT_FALSE(harness.renderer->skyIsAnalytic()) << "the red faces did not load, so the test measures nothing";
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    // The sky alone: no sun, so the card shows what the ambient term gives it.
    scene_vars.directional_light_radiance = 0.0F;
    scene_vars.shadows_enabled = false;
    harness.camera->set_camera_position(glm::vec3(0.0F, 6.0F, 26.0F));
    const glm::vec3 centre(0.0F, 5.0F, 18.0F);
    const glm::mat4 placement = glm::translate(glm::mat4(1.0F), centre) * glm::scale(glm::mat4(1.0F), glm::vec3(3.0F));
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_TRUE(harness.renderer->addModel(card->string(), placement).has_value()) << "adding the card failed";

    const std::vector<LitMode> modes = raster_and_ray_traced_modes(harness);
    std::array<std::vector<glm::dvec3>, 2> lit{};
    for (size_t sky = 0; sky < 2; ++sky) {
        // Shown, the skybox's bake lights the scene; switched off, the analytic sky does.
        scene_vars.skybox_enabled = sky == 0U;
        for (const LitMode &mode : modes) {
            SCOPED_TRACE(mode.name);
            renderer_vars.rasterizationMode = mode.raster;
            renderer_vars.raytracing = mode.raytracing;
            harness.render_frames(SETTLE_FRAMES);
            uint32_t width = 0;
            uint32_t height = 0;
            const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
            ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
            ASSERT_EQ(radiance.size(), static_cast<size_t>(width) * height * 4U);
            const auto mean = mean_radiance_at(harness, radiance, width, height, centre);
            ASSERT_TRUE(mean.has_value()) << "the card's centre projects outside the frame";
            GTEST_LOG_(INFO) << mode.name << (sky == 0U ? ", red skybox" : ", skybox off") << ": card (" << mean->r
                             << ", " << mean->g << ", " << mean->b << ")";
            lit[sky].push_back(*mean);
        }
    }
    for (size_t m = 0; m < modes.size(); ++m) {
        SCOPED_TRACE(modes[m].name);
        const glm::dvec3 red = lit[0][m];
        EXPECT_GT(red.r, 0.05) << "the red sky leaves the card unlit";
        EXPECT_GT(red.r, 5.0 * red.g) << "the card's light is not the red sky's";
        EXPECT_GT(red.r, 5.0 * red.b) << "the card's light is not the red sky's";
        const glm::dvec3 analytic = lit[1][m];
        EXPECT_GT(analytic.b, analytic.r) << "with the skybox off the card should take the analytic sky's blue";
        // One bake, one shared function: every mode puts the same light on the card.
        for (int c = 0; c < 3; ++c) {
            EXPECT_NEAR(red[c], lit[0][0][c], 0.05 * lit[0][0][c] + 1e-4) << "channel " << c << " unlike forward";
        }
    }
}

// The bake leaves the photo's sun to the directional Sun: a mirror facing it reflects the sky around the disk.
TEST(GoldenRender, AMirrorFacingThePhotoSunReflectsTheSkyAroundIt)
{
    SKIP_WITHOUT_GPU();

    // The default light lies within a degree of the photo sun's azimuth, so the sky's turn leaves the sun here.
    const glm::vec3 PHOTO_SKY_SUN = photo_sky_sun();

    const auto mirror = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_photo_sun_mirror.gltf", [](auto &gltf) {
        auto &material = gltf["materials"][0];
        material["pbrMetallicRoughness"] = {
            { "baseColorFactor", { 0.9, 0.9, 0.9, 1.0 } }, { "metallicFactor", 1.0 }, { "roughnessFactor", 0.05 }
        };
        material["emissiveFactor"] = { 0.0, 0.0, 0.0 };
    });
    ASSERT_TRUE(mirror.has_value()) << "could not write the mirror card";

    const ScopedModelOverride use_shadow_rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    ASSERT_FALSE(harness.renderer->skyIsAnalytic())
      << "the photo sky did not load - not fetched, or not the repo root?";
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    // The sky alone lights the mirror: a sun spike in it can only come from the bake.
    scene_vars.directional_light_radiance = 0.0F;
    scene_vars.directional_light_ambient = 1.0F;
    scene_vars.shadows_enabled = false;
    const glm::vec3 eye(0.0F, 6.0F, 26.0F);
    harness.camera->set_camera_position(eye);
    const auto look_along = [&harness](const glm::vec3 &dir) {
        harness.camera->set_orientation(glm::degrees(std::atan2(dir.z, dir.x)), glm::degrees(std::asin(dir.y)));
    };
    look_along(PHOTO_SKY_SUN);
    harness.render_frames(WARMUP_FRAMES);

    // The sky pass still draws the sun's saturated disk; the ring at 11-14 degrees is the sky around it.
    uint32_t width = 0;
    uint32_t height = 0;
    const std::vector<float> sky = harness.capture_hdr_frame(width, height);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost drawing the sky.";
    ASSERT_EQ(sky.size(), static_cast<size_t>(width) * height * 4U);
    const glm::mat4 clip_to_world = harness_inverse_view_projection(harness, width, height);
    glm::dvec3 disk(0.0);
    glm::dvec3 ring(0.0);
    size_t disk_pixels = 0;
    size_t ring_pixels = 0;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const glm::vec2 ndc((static_cast<float>(x) + 0.5F) / static_cast<float>(width) * 2.0F - 1.0F,
              (static_cast<float>(y) + 0.5F) / static_cast<float>(height) * 2.0F - 1.0F);
            const glm::vec4 point = clip_to_world * glm::vec4(ndc, 0.5F, 1.0F);
            const float degrees = glm::degrees(std::acos(
              std::clamp(glm::dot(glm::normalize(glm::vec3(point) / point.w - eye), PHOTO_SKY_SUN), -1.0F, 1.0F)));
            const float *texel = &sky[(static_cast<size_t>(y) * width + x) * 4U];
            const glm::dvec3 rgb(texel[0], texel[1], texel[2]);
            if (degrees < 2.0F) {
                disk += rgb;
                ++disk_pixels;
            } else if (degrees >= 11.0F && degrees <= 14.0F) {
                ring += rgb;
                ++ring_pixels;
            }
        }
    }
    ASSERT_GT(disk_pixels, 10U) << "the sun's disk is off the frame";
    ASSERT_GT(ring_pixels, 100U) << "the ring around the sun is off the frame";
    disk /= static_cast<double>(disk_pixels);
    ring /= static_cast<double>(ring_pixels);
    const auto luminance = [](const glm::dvec3 &c) { return 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b; };
    GTEST_LOG_(INFO) << "drawn photo sun (" << disk.r << ", " << disk.g << ", " << disk.b << "), the ring around it ("
                     << ring.r << ", " << ring.g << ", " << ring.b << ") luminance " << luminance(ring);
    EXPECT_GT(std::min({ disk.r, disk.g, disk.b }), 5.0)
      << "the sky pass no longer draws a saturated sun at PHOTO_SKY_SUN: the faces changed, or the mask reached it";

    // Turned so the eye sees the sun mirrored in its centre.
    const glm::vec3 centre(0.0F, 5.0F, 18.0F);
    const glm::vec3 mirror_normal = glm::normalize(PHOTO_SKY_SUN + glm::normalize(eye - centre));
    const glm::vec3 card_normal(0.0F, 0.0F, 1.0F);
    const glm::mat4 placement = glm::translate(glm::mat4(1.0F), centre)
                                * glm::rotate(glm::mat4(1.0F),
                                  std::acos(glm::dot(card_normal, mirror_normal)),
                                  glm::normalize(glm::cross(card_normal, mirror_normal)))
                                * glm::scale(glm::mat4(1.0F), glm::vec3(2.0F));
    ASSERT_TRUE(harness.renderer->addModel(mirror->string(), placement).has_value()) << "adding the mirror failed";
    look_along(glm::normalize(centre - eye));

    std::vector<LitMode> modes = raster_and_ray_traced_modes(harness);
    if (harness.renderer->tracesRays()) {
        modes.push_back(LitMode{ "path traced", RasterizationMode::Forward, false });
    }
    for (const LitMode &mode : modes) {
        SCOPED_TRACE(mode.name);
        const bool traced = std::string_view(mode.name) == "path traced";
        renderer_vars.rasterizationMode = mode.raster;
        renderer_vars.raytracing = mode.raytracing;
        renderer_vars.pathTracing = traced;
        renderer_vars.pathTracingSamplesPerPixel = 1;
        renderer_vars.pathTracingMaxBounces = 2;
        // The mirror's GGX lobe is narrow, so four one-sample frames settle its mean.
        harness.render_frames(traced ? 4 : SETTLE_FRAMES);
        const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
        ASSERT_EQ(radiance.size(), static_cast<size_t>(width) * height * 4U);
        const auto mean = mean_radiance_at(harness, radiance, width, height, centre);
        ASSERT_TRUE(mean.has_value()) << "the mirror's centre projects outside the frame";
        GTEST_LOG_(INFO) << mode.name << ": the mirror facing the photo sun (" << mean->r << ", " << mean->g << ", "
                         << mean->b << ") luminance " << luminance(*mean) << ", " << luminance(*mean) / luminance(ring)
                         << " times the ring's";
        // Its saturated disk mirrored is about 5 times the ring: the bake would light the scene with the sun twice.
        EXPECT_LT(luminance(*mean), 2.0 * luminance(ring)) << "the mirror shows the photo's sun: the bake kept it";
        EXPECT_GT(luminance(*mean), 0.3 * luminance(ring)) << "the mirror reflects no sky";
    }
}

// The photo sky turns about up so its sun is drawn under the light, rasterized and as the path tracer's camera miss.
TEST(GoldenRender, ThePhotoSunIsDrawnWhereTheLightIs)
{
    SKIP_WITHOUT_GPU();

    const glm::vec3 photo_sun = photo_sky_sun();
    // A quarter turn from the photo's sun and lower: the sky takes the light's azimuth, never its elevation.
    const glm::vec3 towards_light = glm::normalize(glm::vec3(-photo_sun.z, 0.45F, photo_sun.x));
    const glm::vec2 planar =
      glm::normalize(glm::vec2(towards_light.x, towards_light.z)) * glm::length(glm::vec2(photo_sun.x, photo_sun.z));
    const glm::vec3 under_light = glm::normalize(glm::vec3(planar.x, photo_sun.y, planar.y));

    const ScopedModelOverride use_shadow_rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    ASSERT_FALSE(harness.renderer->skyIsAnalytic())
      << "the photo sky did not load - not fetched, or not the repo root?";
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.directional_light_direction[0] = towards_light.x;
    scene_vars.directional_light_direction[1] = towards_light.y;
    scene_vars.directional_light_direction[2] = towards_light.z;
    // Above the rig's 10-unit top, so every ray the frame looks along meets only sky.
    const glm::vec3 eye(0.0F, 12.0F, 0.0F);
    harness.camera->set_camera_position(eye);

    // The mean radiance within 2 degrees of dir, looking along it.
    const auto disk_along = [&harness, &eye](const glm::vec3 &dir, int frames) -> std::optional<glm::dvec3> {
        harness.camera->set_orientation(glm::degrees(std::atan2(dir.z, dir.x)), glm::degrees(std::asin(dir.y)));
        harness.render_frames(frames);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<float> sky = harness.capture_hdr_frame(width, height);
        if (harness.renderer->hasDeviceLost() || sky.size() != static_cast<size_t>(width) * height * 4U) {
            return std::nullopt;
        }
        const glm::mat4 clip_to_world = harness_inverse_view_projection(harness, width, height);
        glm::dvec3 sum(0.0);
        size_t pixels = 0;
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                const glm::vec2 ndc((static_cast<float>(x) + 0.5F) / static_cast<float>(width) * 2.0F - 1.0F,
                  (static_cast<float>(y) + 0.5F) / static_cast<float>(height) * 2.0F - 1.0F);
                const glm::vec4 point = clip_to_world * glm::vec4(ndc, 0.5F, 1.0F);
                const glm::vec3 ray = glm::normalize(glm::vec3(point) / point.w - eye);
                if (glm::degrees(std::acos(std::clamp(glm::dot(ray, dir), -1.0F, 1.0F))) < 2.0F) {
                    const float *texel = &sky[(static_cast<size_t>(y) * width + x) * 4U];
                    sum += glm::dvec3(texel[0], texel[1], texel[2]);
                    ++pixels;
                }
            }
        }
        if (pixels < 10U) { return std::nullopt; }
        return sum / static_cast<double>(pixels);
    };
    const auto min_channel = [](const glm::dvec3 &c) { return std::min({ c.r, c.g, c.b }); };

    std::vector<LitMode> modes = { LitMode{ "forward", RasterizationMode::Forward, false } };
    if (harness.renderer->tracesRays()) {
        modes.push_back(LitMode{ "path traced", RasterizationMode::Forward, false });
    }
    for (const LitMode &mode : modes) {
        SCOPED_TRACE(mode.name);
        const bool traced = std::string_view(mode.name) == "path traced";
        renderer_vars.pathTracing = traced;
        renderer_vars.pathTracingSamplesPerPixel = 1;
        renderer_vars.pathTracingMaxBounces = 2;
        const int frames = traced ? 4 : WARMUP_FRAMES;
        const auto drawn = disk_along(under_light, frames);
        ASSERT_TRUE(drawn.has_value()) << "the sky under the light is off the frame or was not captured";
        const auto photo_place = disk_along(photo_sun, frames);
        ASSERT_TRUE(photo_place.has_value()) << "the photo's own sun place is off the frame or was not captured";
        GTEST_LOG_(INFO) << mode.name << ": under the light (" << drawn->r << ", " << drawn->g << ", " << drawn->b
                         << "), where the photo had its sun (" << photo_place->r << ", " << photo_place->g << ", "
                         << photo_place->b << ")";
        // The drawn disk is 7.24 in every channel, as AMirrorFacingThePhotoSunReflectsTheSkyAroundIt measures it.
        EXPECT_GT(min_channel(*drawn), 5.0) << "no sun where the light is: the sky did not turn under it";
        EXPECT_LT(min_channel(*photo_place), 5.0) << "the sun is still drawn where the photo had it";
    }
}

namespace {

// A direction `degrees` about up from +x towards +z, `height` over the horizontal unit.
glm::vec3 at_azimuth(float degrees, float height)
{ return { std::cos(glm::radians(degrees)), height, std::sin(glm::radians(degrees)) }; }

// A box of side 2 about the origin from the fixtures' card: white, or its side towards +x a mirror.
std::optional<Kataglyphis::TestSupport::GltfVariant> write_box(const char *file_name, bool mirrored_side = false)
{
    return write_white_card(file_name, [mirrored_side](auto &gltf) {
        const nlohmann::json white = gltf["materials"][0];
        nlohmann::json mirror = white;
        mirror["pbrMetallicRoughness"] = {
            { "baseColorFactor", { 1.0, 1.0, 1.0, 1.0 } }, { "metallicFactor", 1.0 }, { "roughnessFactor", 0.0 }
        };
        std::vector<std::pair<std::size_t, nlohmann::json>> sides;
        const glm::vec3 up(0.0F, 1.0F, 0.0F);
        for (const glm::vec3 &normal :
          { at_azimuth(0.0F, 0.0F), at_azimuth(90.0F, 0.0F), at_azimuth(180.0F, 0.0F), at_azimuth(270.0F, 0.0F) }) {
            const std::size_t material = mirrored_side && sides.empty() ? 1U : 0U;
            sides.emplace_back(material, card_node(normal, 2.0F * glm::cross(up, normal), 2.0F * up));
        }
        sides.emplace_back(0U, card_node(up, glm::vec3(2.0F, 0.0F, 0.0F), glm::vec3(0.0F, 0.0F, -2.0F)));
        sides.emplace_back(0U, card_node(-up, glm::vec3(2.0F, 0.0F, 0.0F), glm::vec3(0.0F, 0.0F, 2.0F)));
        make_card_scene(gltf, { white, mirror }, sides);
    });
}

struct SkyLitMode
{
    const char *name;
    RasterizationMode raster;
    bool raytracing;
    bool pathTracing;
};

std::vector<SkyLitMode> every_mode(EngineHarness &harness)
{
    std::vector<SkyLitMode> modes = { SkyLitMode{ "forward", RasterizationMode::Forward, false, false },
        SkyLitMode{ "deferred", RasterizationMode::Deferred, false, false } };
    if (harness.renderer->tracesRays()) {
        modes.push_back(SkyLitMode{ "ray traced", RasterizationMode::Forward, true, false });
        modes.push_back(SkyLitMode{ "path traced", RasterizationMode::Forward, false, true });
    }
    return modes;
}

// How many frames a mode takes until its image stands.
int choose_mode(EngineHarness &harness, const SkyLitMode &mode)
{
    harness.settings.renderer.rasterizationMode = mode.raster;
    harness.settings.renderer.raytracing = mode.raytracing;
    harness.settings.renderer.pathTracing = mode.pathTracing;
    return mode.pathTracing ? path_traced_history(8, 8) : SETTLE_FRAMES;
}

}// namespace

// The photo sky turns with the sun, and so must its light: a quarter turn of sun and camera leaves a box as it was.
TEST(GoldenRender, TheSkysLightTurnsWithTheSunInEveryMode)
{
    SKIP_WITHOUT_GPU();

    // Bright towards +x and dark towards -x, with a saturated sun 6 degrees wide, which the turn follows.
    const glm::vec3 photo_sun = glm::normalize(at_azimuth(10.0F, 0.6F));
    const TempSkybox sky(64, [&photo_sun](const glm::vec3 &direction) {
        const bool in_the_sun = glm::dot(direction, photo_sun) > std::cos(glm::radians(6.0F));
        const auto level = static_cast<unsigned char>(in_the_sun ? 255.0F : 110.0F + 90.0F * direction.x);
        return SkyColour{ level, level, level };
    });
    ASSERT_TRUE(sky.written()) << "could not write the skybox";
    const ScopedEnvVar use_sky("KATAGLYPHIS_SKYBOX_DIR", sky.string().c_str());
    const auto box = write_box("kataglyphis_sky_lit_box.gltf");
    ASSERT_TRUE(box.has_value()) << "could not write the box";
    const std::string box_path = box->string();
    const ScopedModelOverride use_box(box_path.c_str());

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    ASSERT_FALSE(harness.renderer->skyIsAnalytic()) << "the faces did not load, so the test measures nothing";
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    // The sky alone lights the box.
    scene_vars.directional_light_radiance = 0.0F;
    scene_vars.directional_light_ambient = 1.0F;
    scene_vars.shadows_enabled = false;
    renderer_vars.pathTracingSamplesPerPixel = 16;
    renderer_vars.pathTracingMaxBounces = 2;
    renderer_vars.render_scale = 0.25F;

    // The light on the two sides in view with the sun and the camera at these azimuths.
    const auto light = [&](float sun, float eye, int frames) -> std::optional<glm::dvec2> {
        const glm::vec3 to_sun = at_azimuth(sun, 0.6F);
        for (int axis = 0; axis < 3; ++axis) { scene_vars.directional_light_direction[axis] = to_sun[axis]; }
        harness.camera->set_camera_position(5.0F * at_azimuth(eye, 0.0F));
        harness.camera->set_orientation(eye + 180.0F, 0.0F);
        harness.render_frames(frames);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
        if (radiance.size() != static_cast<std::size_t>(width) * height * 4U) { return std::nullopt; }
        const auto left = mean_radiance_at(harness, radiance, width, height, at_azimuth(eye + 45.0F, 0.0F));
        const auto right = mean_radiance_at(harness, radiance, width, height, at_azimuth(eye - 45.0F, 0.0F));
        if (!left || !right) { return std::nullopt; }
        return glm::dvec2(left->g, right->g);
    };
    for (const SkyLitMode &mode : every_mode(harness)) {
        SCOPED_TRACE(mode.name);
        const int frames = choose_mode(harness, mode);
        const auto before = light(40.0F, 45.0F, frames);
        const auto turned = light(130.0F, 135.0F, frames);
        const auto camera_alone = light(40.0F, 135.0F, frames);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        ASSERT_TRUE(before && turned && camera_alone) << "a side of the box is off the frame";
        GTEST_LOG_(INFO) << mode.name << ": the box's sides (" << before->x << ", " << before->y << "), turned ("
                         << turned->x << ", " << turned->y << "), the camera alone (" << camera_alone->x << ", "
                         << camera_alone->y << ")";
        for (int side = 0; side < 2; ++side) {
            EXPECT_NEAR((*turned)[side], (*before)[side], 0.02 * (*before)[side]) << "the sky's light stayed behind";
            // The control: a light that stays behind is far outside that bound.
            EXPECT_GT(std::abs((*camera_alone)[side] - (*before)[side]), 0.1 * (*before)[side])
              << "every side takes the same light, so the test sees nothing";
        }
    }
}

namespace {

// A direction `height` degrees over the horizontal at `azimuth` degrees about up from +x towards +z.
glm::vec3 towards(float height, float azimuth)
{
    const float along = std::cos(glm::radians(height));
    const float up = std::sin(glm::radians(height));
    return { along * std::cos(glm::radians(azimuth)), up, along * std::sin(glm::radians(azimuth)) };
}

void set_sun(GUISceneSharedVars &scene_vars, const glm::vec3 &towards_sun)
{
    for (int axis = 0; axis < 3; ++axis) { scene_vars.directional_light_direction[axis] = towards_sun[axis]; }
}

glm::vec3 suns_light(const GUISceneSharedVars &scene_vars)
{
    return scene_vars.directional_light_radiance
           * glm::vec3(scene_vars.directional_light_color[0],
             scene_vars.directional_light_color[1],
             scene_vars.directional_light_color[2]);
}

// The computed sky the settings ask for, baked by OxidANT apart from the renderer.
Kataglyphis::SkyBaker computed_sky_of(const GUISceneSharedVars &scene_vars)
{
    Kataglyphis::SkyBaker sky;
    sky.follow({ .haze = scene_vars.atmosphere_haze,
      .towardsSun = { scene_vars.directional_light_direction[0],
        scene_vars.directional_light_direction[1],
        scene_vars.directional_light_direction[2] },
      .light = suns_light(scene_vars) });
    return sky;
}

// The direction each pixel's centre looks along, row by row.
std::vector<glm::vec3> pixel_directions(EngineHarness &harness, uint32_t width, uint32_t height)
{
    const glm::mat4 to_world = harness_inverse_view_projection(harness, width, height);
    const glm::vec3 eye = harness.camera->get_camera_position();
    const glm::vec2 size(width, height);
    std::vector<glm::vec3> directions;
    directions.reserve(static_cast<size_t>(width) * height);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const glm::vec2 ndc = (glm::vec2(x, y) + 0.5F) / size * 2.0F - 1.0F;
            const glm::vec4 point = to_world * glm::vec4(ndc, 0.5F, 1.0F);
            directions.push_back(glm::normalize(glm::vec3(point) / point.w - eye));
        }
    }
    return directions;
}

// How far `dir` looks over the computed sky's horizon, in radians; the dip is sky_view.slang's HORIZON_DIP.
float over_horizon(const glm::vec3 &dir) { return std::asin(dir.y) + 0.012538834F; }

// The largest relative difference of a channel.
float channels_off(const glm::vec3 &seen, const glm::vec3 &expected)
{
    const glm::vec3 off = glm::abs(seen - expected) / expected;
    return std::max({ off.r, off.g, off.b });
}

glm::vec3 texel_rgb(const std::vector<float> &rgba, size_t pixel)
{ return { rgba[pixel * 4U], rgba[pixel * 4U + 1U], rgba[pixel * 4U + 2U] }; }

// Where a ray from `eye` meets the inside of the box's side towards +x, a little away from its edges.
bool meets_mirrored_side(const glm::vec3 &eye, const glm::vec3 &dir)
{
    const float distance = (1.0F - eye.x) / dir.x;
    const glm::vec3 at = eye + distance * dir;
    return distance > 0.0F && std::abs(at.y) < 0.93F && std::abs(at.z) < 0.93F;
}

// The sky's mean over the half of the sphere about `axis`, weighed by the cosine: the light on a surface facing it.
glm::vec3 cosine_mean(const Kataglyphis::SkyBaker &sky, const glm::vec3 &towards_sun, const glm::vec3 &axis)
{
    constexpr int kRows = 90;
    glm::vec3 light(0.0F);
    float weight = 0.0F;
    for (int row = 0; row < kRows; ++row) {
        const float up = (static_cast<float>(row) + 0.5F) / static_cast<float>(kRows) * 2.0F - 1.0F;
        const float flat = std::sqrt(1.0F - up * up);
        for (int column = 0; column < 2 * kRows; ++column) {
            const float round = glm::radians((static_cast<float>(column) + 0.5F) * 180.0F / static_cast<float>(kRows));
            const glm::vec3 dir(flat * std::cos(round), up, flat * std::sin(round));
            const float cosine = std::max(glm::dot(dir, axis), 0.0F);
            light += sky.radiance(dir, towards_sun) * cosine;
            weight += cosine;
        }
    }
    return light / weight;
}

}// namespace

// The drawn sky against OxidANT's own: on the ground, over the horizon and in the sun, down to one the horizon cuts.
TEST(GoldenRender, EveryModeDrawsTheComputedSkyAndTheSunInIt)
{
    SKIP_WITHOUT_GPU();

    const auto box = write_box("kataglyphis_computed_sky_box.gltf");
    ASSERT_TRUE(box.has_value()) << "could not write the box";
    const std::string box_path = box->string();
    const ScopedModelOverride use_box(box_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    constexpr float kSunSize = 10.0F;
    // sky_view.slang's: the drawn disk over the light it gives.
    constexpr float kSunDiskGain = 10.0F;
    scene_vars.atmosphere_enabled = true;
    scene_vars.directional_light_angular_size = kSunSize;
    renderer_vars.pathTracingSamplesPerPixel = 16;
    renderer_vars.pathTracingMaxBounces = 1;
    renderer_vars.render_scale = 0.25F;

    for (const glm::vec2 &height_azimuth : { glm::vec2(20.0F, 30.0F), glm::vec2(3.0F, 200.0F) }) {
        SCOPED_TRACE(height_azimuth.x);
        const glm::vec3 sun = towards(height_azimuth.x, height_azimuth.y);
        set_sun(scene_vars, sun);
        // Its back to the box.
        const float azimuth = height_azimuth.y + 10.0F;
        harness.camera->set_camera_position(5.0F * towards(8.0F, azimuth));
        harness.camera->set_orientation(azimuth, 8.0F);
        const Kataglyphis::SkyBaker sky = computed_sky_of(scene_vars);
        for (const SkyLitMode &mode : every_mode(harness)) {
            SCOPED_TRACE(mode.name);
            harness.render_frames(choose_mode(harness, mode));
            uint32_t width = 0;
            uint32_t height = 0;
            const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
            ASSERT_FALSE(harness.renderer->hasDeviceLost());
            ASSERT_EQ(radiance.size(), static_cast<size_t>(width) * height * 4U);
            const std::vector<glm::vec3> looks = pixel_directions(harness, width, height);
            const float pixel_angle = glm::radians(harness.camera->get_fov()) / static_cast<float>(height);
            const float rim = glm::radians(0.5F * kSunSize);
            // Pixels on the ground, in the sky and in the sun, and the worst of each.
            std::array<size_t, 3> pixels{};
            std::array<float, 3> worst{};
            for (size_t pixel = 0; pixel < looks.size(); ++pixel) {
                const float over = over_horizon(looks[pixel]);
                const float from_sun = std::acos(std::min(glm::dot(looks[pixel], sun), 1.0F));
                // A pixel on an edge sees both of its sides, and the disk's own edge is soft.
                if (std::abs(over) < 1.5F * pixel_angle
                    || std::abs(from_sun - rim) < 1.5F * pixel_angle + 0.12F * rim) {
                    continue;
                }
                const bool in_the_sun = over > 0.0F && from_sun < rim;
                const glm::vec3 expected =
                  sky.radiance(looks[pixel], sun) + (in_the_sun ? kSunDiskGain * sky.sunlight() : glm::vec3(0.0F));
                const size_t part = in_the_sun ? 2U : (over > 0.0F ? 1U : 0U);
                ++pixels[part];
                worst[part] = std::max(worst[part], channels_off(texel_rgb(radiance, pixel), expected));
            }
            GTEST_LOG_(INFO) << mode.name << ", the sun at " << height_azimuth.x << ": off by " << worst[0] << " on "
                             << pixels[0] << " px of ground, " << worst[1] << " on " << pixels[1] << " of sky, "
                             << worst[2] << " on " << pixels[2] << " of the sun";
            // A path-traced pixel averages the sky over itself.
            const float most = mode.pathTracing ? 0.05F : 0.01F;
            constexpr std::array<size_t, 3> kLeast{ 10000U, 20000U, 500U };
            for (size_t part = 0; part < 3U; ++part) {
                EXPECT_GT(pixels[part], kLeast[part]) << "part " << part << ": too little to compare";
                EXPECT_LT(worst[part], most) << "part " << part << " is not the sky OxidANT computed";
            }
        }
    }
}

// Two sides of a box in the sun's shade: a mirror shows the sky that is there, and a white one takes its light.
TEST(GoldenRender, TheComputedSkyLightsAMirrorAndAWhiteSideInEveryMode)
{
    SKIP_WITHOUT_GPU();

    // The photo's maps would turn both sides red.
    const TempSkybox red_sky = red_skybox();
    ASSERT_TRUE(red_sky.written()) << "could not write the red skybox";
    const ScopedEnvVar use_red_sky("KATAGLYPHIS_SKYBOX_DIR", red_sky.string().c_str());
    const auto box = write_box("kataglyphis_mirrored_side_box.gltf", true);
    ASSERT_TRUE(box.has_value()) << "could not write the box";
    const std::string box_path = box->string();
    const ScopedModelOverride use_box(box_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.atmosphere_enabled = true;
    scene_vars.directional_light_ambient = 1.0F;
    scene_vars.shadows_enabled = false;
    renderer_vars.pathTracingSamplesPerPixel = 16;
    renderer_vars.pathTracingMaxBounces = 2;
    renderer_vars.render_scale = 0.25F;
    const glm::vec3 eye = 5.0F * at_azimuth(45.0F, 0.0F);
    harness.camera->set_camera_position(eye);
    harness.camera->set_orientation(225.0F, 0.0F);

    // Neither sun lights a side in view; where the sky would have stayed behind a quarter turn, the mirror sees the sun.
    for (const auto &[azimuth, behind] : { std::pair{ 205.0F, 295.0F }, std::pair{ 250.0F, 340.0F } }) {
        SCOPED_TRACE(azimuth);
        const glm::vec3 sun = towards(15.0F, azimuth);
        set_sun(scene_vars, sun);
        const Kataglyphis::SkyBaker sky = computed_sky_of(scene_vars);
        const glm::vec3 white = 0.9F * cosine_mean(sky, sun, at_azimuth(90.0F, 0.0F));
        for (const SkyLitMode &mode : every_mode(harness)) {
            SCOPED_TRACE(mode.name);
            harness.render_frames(choose_mode(harness, mode));
            uint32_t width = 0;
            uint32_t height = 0;
            const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
            ASSERT_FALSE(harness.renderer->hasDeviceLost());
            ASSERT_EQ(radiance.size(), static_cast<size_t>(width) * height * 4U);
            const std::vector<glm::vec3> looks = pixel_directions(harness, width, height);
            size_t mirrored = 0;
            double off = 0.0;
            double turned_off = 0.0;
            for (size_t pixel = 0; pixel < looks.size(); ++pixel) {
                const glm::vec3 &look = looks[pixel];
                const glm::vec3 reflected(-look.x, look.y, look.z);
                // A mirror's lobe still spreads a few degrees, which only the horizon shows.
                if (!meets_mirrored_side(eye, look) || std::abs(over_horizon(reflected)) < glm::radians(5.0F)) {
                    continue;
                }
                const glm::vec3 there = sky.radiance(reflected, sun);
                ++mirrored;
                off += static_cast<double>(channels_off(texel_rgb(radiance, pixel), there));
                turned_off += static_cast<double>(channels_off(sky.radiance(reflected, towards(15.0F, behind)), there));
            }
            ASSERT_GT(mirrored, 2000U) << "too little of the mirror in view";
            off /= static_cast<double>(mirrored);
            turned_off /= static_cast<double>(mirrored);
            const auto lit = mean_radiance_at(harness, radiance, width, height, at_azimuth(90.0F, 0.0F));
            ASSERT_TRUE(lit.has_value()) << "the white side is off the frame";
            const float white_off = channels_off(glm::vec3(*lit), white);
            GTEST_LOG_(INFO) << mode.name << ", the sun at " << azimuth << ": the mirror is " << off << " off over "
                             << mirrored << " px, a sky left behind " << turned_off << "; the white side (" << lit->r
                             << ", " << lit->g << ", " << lit->b << ") is " << white_off << " off";
            // Measured at most 0.033, 0.0084 for the white side, and at least 0.22 for a sky left behind.
            EXPECT_LT(off, 0.05) << "the mirror shows another sky";
            EXPECT_GT(turned_off, 0.15) << "a turned sky looks much the same, so the test sees nothing";
            EXPECT_LT(white_off, 0.02F) << "the white side takes another light than the sky's";
        }
    }
}

// The photo is black, so the light on a side turned from the sun and on the underside comes off the ground, albedo 0.3.
TEST(GoldenRender, APhotoSkyStandsOverASunlitGroundInEveryMode)
{
    SKIP_WITHOUT_GPU();

    const TempSkybox black_sky(64, [](const glm::vec3 &) { return SkyColour{ 0, 0, 0 }; });
    ASSERT_TRUE(black_sky.written()) << "could not write the black skybox";
    const ScopedEnvVar use_sky("KATAGLYPHIS_SKYBOX_DIR", black_sky.string().c_str());
    const auto box = write_box("kataglyphis_ground_lit_box.gltf");
    ASSERT_TRUE(box.has_value()) << "could not write the box";
    const std::string box_path = box->string();
    const ScopedModelOverride use_box(box_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    ASSERT_FALSE(harness.renderer->skyIsAnalytic()) << "the faces did not load, so the test measures nothing";
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    const glm::vec3 color(1.0F, 0.5F, 0.25F);
    for (int channel = 0; channel < 3; ++channel) { scene_vars.directional_light_color[channel] = color[channel]; }
    scene_vars.directional_light_radiance = 10.0F;
    scene_vars.directional_light_ambient = 0.5F;
    scene_vars.shadows_enabled = false;
    renderer_vars.pathTracingSamplesPerPixel = 16;
    renderer_vars.pathTracingMaxBounces = 2;
    renderer_vars.render_scale = 0.25F;
    // The box is 0.9 white, the Ambient 0.5, and a sun 30 degrees high puts half of its 10 on the ground.
    const glm::dvec3 ground(0.9F * 0.5F * (0.3F * 5.0F * std::numbers::inv_pi_v<float>)*color);

    // The mean light in the middle of the box's face towards `out`, which the camera looks at along this yaw and pitch.
    const auto light = [&](const glm::vec3 &sun, const glm::vec3 &out, float yaw, float pitch, int frames) {
        set_sun(scene_vars, sun);
        const float along = std::cos(glm::radians(pitch));
        const glm::vec3 look(
          along * std::cos(glm::radians(yaw)), std::sin(glm::radians(pitch)), along * std::sin(glm::radians(yaw)));
        harness.camera->set_camera_position(-5.0F * look);
        harness.camera->set_orientation(yaw, pitch);
        harness.render_frames(frames);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
        return radiance.size() == static_cast<size_t>(width) * height * 4U
                 ? mean_radiance_at(harness, radiance, width, height, out)
                 : std::nullopt;
    };
    const glm::vec3 side(1.0F, 0.0F, 0.0F);
    const glm::vec3 underside(0.0F, -1.0F, 0.0F);
    const glm::vec3 day = towards(30.0F, 180.0F);
    const glm::vec3 night = -towards(30.0F, 0.0F);
    for (const SkyLitMode &mode : every_mode(harness)) {
        SCOPED_TRACE(mode.name);
        const int frames = choose_mode(harness, mode);
        const auto on_side = light(day, side, 180.0F, 0.0F, frames);
        const auto below = light(day, underside, 180.0F, 80.0F, frames);
        const auto after_sunset = light(night, side, 180.0F, 0.0F, frames);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        ASSERT_TRUE(on_side && below && after_sunset) << "a face of the box is off the frame";
        GTEST_LOG_(INFO) << mode.name << ": the side (" << on_side->r << ", " << on_side->g << ", " << on_side->b
                         << "), the underside (" << below->r << ", " << below->g << ", " << below->b
                         << "), of a ground that sends (" << ground.r << ", " << ground.g << ", " << ground.b
                         << "); after sunset " << after_sunset->r;
        for (int channel = 0; channel < 3; ++channel) {
            EXPECT_NEAR((*below)[channel], ground[channel], 0.03 * ground[channel]) << "channel " << channel;
            EXPECT_NEAR((*on_side)[channel], 0.5 * ground[channel], 0.015 * ground[channel]) << "channel " << channel;
        }
        EXPECT_LT(after_sunset->r, 1e-4) << "a set sun lights the ground";
    }
}

// The box's sunlit sides under no sky light: their radiance is the sun's light times what they reflect of it.
TEST(GoldenRender, TheAirDimsAndReddensTheSunsLightInEveryMode)
{
    SKIP_WITHOUT_GPU();

    const auto box = write_box("kataglyphis_air_dimmed_box.gltf");
    ASSERT_TRUE(box.has_value()) << "could not write the box";
    const std::string box_path = box->string();
    const ScopedModelOverride use_box(box_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.directional_light_ambient = 0.0F;
    renderer_vars.pathTracingSamplesPerPixel = 4;
    renderer_vars.pathTracingMaxBounces = 1;
    renderer_vars.render_scale = 0.25F;
    harness.camera->set_camera_position(5.0F * at_azimuth(45.0F, 0.0F));
    harness.camera->set_orientation(225.0F, 0.0F);

    const auto sunlit = [&](bool atmosphere) -> std::optional<glm::dvec3> {
        scene_vars.atmosphere_enabled = atmosphere;
        harness.render_frames(SETTLE_FRAMES);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
        if (radiance.size() != static_cast<size_t>(width) * height * 4U) { return std::nullopt; }
        const auto left = mean_radiance_at(harness, radiance, width, height, at_azimuth(90.0F, 0.0F));
        const auto right = mean_radiance_at(harness, radiance, width, height, at_azimuth(0.0F, 0.0F));
        if (!left || !right) { return std::nullopt; }
        return *left + *right;
    };
    for (const float sun_height : { 25.0F, 3.0F, -3.0F }) {
        SCOPED_TRACE(sun_height);
        set_sun(scene_vars, towards(sun_height, 40.0F));
        const glm::dvec3 share = computed_sky_of(scene_vars).sunlight() / suns_light(scene_vars);
        for (const SkyLitMode &mode : every_mode(harness)) {
            SCOPED_TRACE(mode.name);
            (void)choose_mode(harness, mode);
            const auto over_the_air = sunlit(false);
            const auto through_it = sunlit(true);
            ASSERT_FALSE(harness.renderer->hasDeviceLost());
            ASSERT_TRUE(over_the_air && through_it) << "a side of the box is off the frame";
            const glm::dvec3 kept = *through_it / *over_the_air;
            GTEST_LOG_(INFO) << mode.name << ", the sun at " << sun_height << ": (" << kept.r << ", " << kept.g << ", "
                             << kept.b << ") of its light is left, of (" << share.r << ", " << share.g << ", "
                             << share.b << ")";
            for (int c = 0; c < 3; ++c) {
                EXPECT_GT((*over_the_air)[c], 0.1) << "channel " << c << ": the sun does not light the box";
                EXPECT_NEAR(kept[c], share[c], 0.005) << "channel " << c;
            }
        }
    }
}

namespace {

// A dark sky with a patch `radius` degrees around `middle`. The patch has no blue, so no search takes it for a sun.
TempSkybox patched_skybox(const glm::vec3 &middle, float radius)
{
    return TempSkybox(128, [&middle, radius](const glm::vec3 &direction) {
        const bool in_the_patch = glm::dot(direction, glm::normalize(middle)) > std::cos(glm::radians(radius));
        return in_the_patch ? SkyColour{ 255, 200, 0 } : SkyColour{ 20, 20, 20 };
    });
}

// How far before the origin the walls stand, each alone in the light of its half of the sky.
constexpr float kWallAt = 10.0F;

// A wall of white plastic towards +x and one of rough metal towards +z.
std::optional<Kataglyphis::TestSupport::GltfVariant> write_two_walls(const char *file_name)
{
    return write_white_card(file_name, [](auto &gltf) {
        nlohmann::json plastic = gltf["materials"][0];
        plastic["pbrMetallicRoughness"]["roughnessFactor"] = 0.5;
        nlohmann::json metal = plastic;
        metal["pbrMetallicRoughness"]["metallicFactor"] = 1.0;
        const glm::vec3 up(0.0F, 1.0F, 0.0F);
        std::vector<std::pair<std::size_t, nlohmann::json>> walls;
        for (const glm::vec3 &normal : { at_azimuth(0.0F, 0.0F), at_azimuth(90.0F, 0.0F) }) {
            walls.emplace_back(walls.size(), card_node(kWallAt * normal, 6.0F * glm::cross(up, normal), 6.0F * up));
        }
        make_card_scene(gltf, { plastic, metal }, walls);
    });
}

// So near the wall towards `azimuth` that nothing else is in the picture.
void face_wall(EngineHarness &harness, float azimuth)
{
    harness.camera->set_camera_position((kWallAt + 1.0F) * at_azimuth(azimuth, 0.0F));
    harness.camera->set_orientation(azimuth + 180.0F, 0.0F);
}

// Path traces the scene small and under the sky alone, which lights it in full.
void path_trace_the_skys_light(EngineHarness &harness)
{
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.pathTracing = true;
    renderer_vars.pathTracingSamplesPerPixel = 16;
    renderer_vars.pathTracingMaxBounces = 2;
    renderer_vars.render_scale = 0.25F;
    harness.settings.scene.directional_light_radiance = 0.0F;
    harness.settings.scene.directional_light_ambient = 1.0F;
}

// The mean of `frames` frames from its start.
std::vector<float> path_traced_from_the_start(EngineHarness &harness, int frames, uint32_t &width)
{
    auto &renderer_vars = harness.settings.renderer;
    renderer_vars.pathTracingRestartRequested = true;
    // The capture draws one frame more, which must not add to the mean.
    renderer_vars.pathTracingTargetSamples = frames * renderer_vars.pathTracingSamplesPerPixel;
    harness.render_frames(frames);
    uint32_t height = 0;
    return harness.capture_hdr_frame(width, height);
}

// The path-traced picture with the sky's table, then without it, of as many samples.
struct TablePictures
{
    std::vector<float> with;
    std::vector<float> without;
    uint32_t width = 0;
};

TablePictures with_and_without_the_table(EngineHarness &harness, int frames)
{
    TablePictures pictures;
    harness.settings.renderer.pathTracingSampleSky = true;
    pictures.with = path_traced_from_the_start(harness, frames, pictures.width);
    harness.settings.renderer.pathTracingSampleSky = false;
    pictures.without = path_traced_from_the_start(harness, frames, pictures.width);
    harness.settings.renderer.pathTracingSampleSky = true;
    return pictures;
}

double channel_mean(const std::vector<float> &rgba, std::size_t channel)
{
    double sum = 0.0;
    for (std::size_t i = channel; i < rgba.size(); i += 4U) { sum += double{ rgba[i] }; }
    return sum / static_cast<double>(std::max<std::size_t>(rgba.size() / 4U, 1U));
}

// Both pictures have one mean, to four standard errors by their pixels' own differences and a thousandth for the half
// floats; those errors stay below `most` of the picture, or the comparison says nothing.
void expect_one_mean(const TablePictures &pictures, double most)
{
    ASSERT_FALSE(pictures.with.empty());
    ASSERT_EQ(pictures.with.size(), pictures.without.size());
    ASSERT_NE(pictures.with, pictures.without) << "no table took part";
    const auto pixels = static_cast<double>(pictures.with.size() / 4U);
    for (std::size_t channel = 0; channel < 3U; ++channel) {
        const double level = channel_mean(pictures.without, channel);
        const double offset = channel_mean(pictures.with, channel) - level;
        double squares = 0.0;
        for (std::size_t i = channel; i < pictures.with.size(); i += 4U) {
            const double apart = double{ pictures.with[i] } - double{ pictures.without[i] } - offset;
            squares += apart * apart;
        }
        const double tolerance = 4.0 * std::sqrt(squares) / pixels + 1e-3 * level;
        GTEST_LOG_(INFO) << "channel " << channel << ": " << level << " without the table, " << offset
                         << " more with it, to " << tolerance;
        EXPECT_LT(tolerance, most * level) << "the noise hides a wrong mean";
        EXPECT_LT(std::abs(offset), tolerance) << "the table moves the mean of channel " << channel;
    }
}

// How far a pixel's red strays, from what its neighbour shows: all noise on a wall under a distant sky.
double wall_noise(const std::vector<float> &rgba, uint32_t width)
{
    double squares = 0.0;
    std::size_t pairs = 0;
    for (std::size_t pixel = 0; pixel + 1U < rgba.size() / 4U; ++pixel) {
        if (pixel % width + 1U == width) { continue; }
        const double step = double{ rgba[pixel * 4U] } - double{ rgba[(pixel + 1U) * 4U] };
        squares += step * step;
        ++pairs;
    }
    return std::sqrt(squares / (2.0 * static_cast<double>(std::max<std::size_t>(pairs, 1U))));
}

void expect_less_noise(const TablePictures &pictures, double gain)
{
    const double quiet = wall_noise(pictures.with, pictures.width);
    const double loud = wall_noise(pictures.without, pictures.width);
    GTEST_LOG_(INFO) << "a pixel strays " << quiet << " with the table, " << loud << " without";
    EXPECT_LT(quiet * gain, loud) << "the table does not find the sky's light";
}

}// namespace

// A patch of the sky as wide as a dozen suns lights a wall: the table finds it in every sample, a bounce in few.
TEST(GoldenRender, TheSkyTableQuietsASmallBrightPatchAndKeepsTheMean)
{
    SKIP_WITHOUT_GPU();

    const auto walls = write_two_walls("kataglyphis_sky_table_walls.gltf");
    ASSERT_TRUE(walls.has_value()) << "could not write the walls";
    const std::string walls_path = walls->string();
    const ScopedModelOverride use_walls(walls_path.c_str());
    // Before both walls. The small patch shows the noise, the wide one leaves the bounces little enough to compare means.
    for (const float radius : { 3.0F, 12.0F }) {
        SCOPED_TRACE("a patch of " + std::to_string(radius) + " degrees");
        const TempSkybox sky = patched_skybox(at_azimuth(45.0F, 0.4F), radius);
        ASSERT_TRUE(sky.written()) << "could not write the skybox";
        const ScopedEnvVar use_sky("KATAGLYPHIS_SKYBOX_DIR", sky.string().c_str());
        EngineHarness harness;
        SKIP_WITHOUT_FRAME_CAPTURE(harness);
        if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "no ray tracing on this device"; }
        ASSERT_FALSE(harness.renderer->skyIsAnalytic()) << "the faces did not load, so the test measures nothing";
        path_trace_the_skys_light(harness);
        harness.render_frames(WARMUP_FRAMES);
        ASSERT_TRUE(harness.feedback.tracingReady) << "nothing was path traced";
        for (const auto &[name, azimuth, gain] :
          { std::tuple{ "plastic", 0.0F, 10.0 }, std::tuple{ "metal", 90.0F, 4.0 } }) {
            SCOPED_TRACE(name);
            face_wall(harness, azimuth);
            const TablePictures pictures = with_and_without_the_table(harness, 8);
            ASSERT_FALSE(harness.renderer->hasDeviceLost());
            EXPECT_EQ(harness.feedback.pathTracingAccumulatedSamples, 128U) << "the means hold other sample counts";
            if (radius < 5.0F) {
                expect_less_noise(pictures, gain);
            } else {
                expect_one_mean(pictures, 0.03);
            }
        }
    }
}

// The photo's sun is a quarter turn from the light, so the sky turns: an unturned table would draw past the patch.
TEST(GoldenRender, TheSkyTableTurnsWithTheSky)
{
    SKIP_WITHOUT_GPU();

    const glm::vec3 photo_sun = glm::normalize(at_azimuth(180.0F, 0.6F));
    const glm::vec3 patch = glm::normalize(at_azimuth(-45.0F, 0.4F));
    const TempSkybox sky(128, [&](const glm::vec3 &direction) {
        if (glm::dot(direction, photo_sun) > std::cos(glm::radians(6.0F))) { return SkyColour{ 255, 255, 255 }; }
        const bool in_the_patch = glm::dot(direction, patch) > std::cos(glm::radians(3.0F));
        return in_the_patch ? SkyColour{ 255, 200, 0 } : SkyColour{ 20, 20, 20 };
    });
    ASSERT_TRUE(sky.written()) << "could not write the skybox";
    const ScopedEnvVar use_sky("KATAGLYPHIS_SKYBOX_DIR", sky.string().c_str());
    const auto walls = write_two_walls("kataglyphis_turned_table_walls.gltf");
    ASSERT_TRUE(walls.has_value()) << "could not write the walls";
    const std::string walls_path = walls->string();
    const ScopedModelOverride use_walls(walls_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "no ray tracing on this device"; }
    path_trace_the_skys_light(harness);
    // Brings the patch to 45 degrees, before the wall as in the other tests.
    const glm::vec3 light = at_azimuth(270.0F, 0.6F);
    for (int axis = 0; axis < 3; ++axis) { harness.settings.scene.directional_light_direction[axis] = light[axis]; }
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_TRUE(harness.feedback.tracingReady) << "nothing was path traced";
    face_wall(harness, 0.0F);
    const TablePictures pictures = with_and_without_the_table(harness, 8);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    expect_less_noise(pictures, 10.0);
    // Drawn elsewhere, the patch would be lost: a bounce that finds it leaves its light to the table.
    expect_one_mean(pictures, 0.1);
}

// Past shadows, over several bounces and a sunlit ground, where the table's rays meet geometry.
TEST(GoldenRender, TheSkyTableKeepsTheMeanOverSeveralBounces)
{
    SKIP_WITHOUT_GPU();

    const TempSkybox sky = patched_skybox(at_azimuth(60.0F, 0.7F), 12.0F);
    ASSERT_TRUE(sky.written()) << "could not write the skybox";
    const ScopedEnvVar use_sky("KATAGLYPHIS_SKYBOX_DIR", sky.string().c_str());
    const ScopedModelOverride use_shadow_rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "no ray tracing on this device"; }
    path_trace_the_skys_light(harness);
    harness.settings.renderer.pathTracingMaxBounces = 4;
    harness.settings.scene.directional_light_radiance = 1.0F;
    harness.camera->set_camera_position(glm::vec3(0.0F, 6.0F, 26.0F));
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_TRUE(harness.feedback.tracingReady) << "nothing was path traced";
    const TablePictures pictures = with_and_without_the_table(harness, 8);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    expect_one_mean(pictures, 0.05);
}

// One segment has no bounce to share the sky with, the furnace no sky, and without them nothing may move.
TEST(GoldenRender, NothingChangesWhereTheSkyTableHasNoPart)
{
    SKIP_WITHOUT_GPU();

    const TempSkybox sky = patched_skybox(at_azimuth(45.0F, 0.4F), 12.0F);
    ASSERT_TRUE(sky.written()) << "could not write the skybox";
    const ScopedEnvVar use_sky("KATAGLYPHIS_SKYBOX_DIR", sky.string().c_str());
    const auto walls = write_two_walls("kataglyphis_no_table_walls.gltf");
    ASSERT_TRUE(walls.has_value()) << "could not write the walls";
    const std::string walls_path = walls->string();
    const ScopedModelOverride use_walls(walls_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "no ray tracing on this device"; }
    path_trace_the_skys_light(harness);
    auto &renderer_vars = harness.settings.renderer;
    auto &scene_vars = harness.settings.scene;
    // The sun lights the wall where the sky does not.
    scene_vars.directional_light_radiance = 2.0F;
    const glm::vec3 light = at_azimuth(20.0F, 0.6F);
    for (int axis = 0; axis < 3; ++axis) { scene_vars.directional_light_direction[axis] = light[axis]; }
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_TRUE(harness.feedback.tracingReady) << "nothing was path traced";
    face_wall(harness, 0.0F);

    const auto expect_unmoved = [&harness](const char *name) {
        const TablePictures pictures = with_and_without_the_table(harness, 2);
        EXPECT_GT(channel_mean(pictures.with, 0U), 0.01) << name << ": black";
        EXPECT_TRUE(pictures.with == pictures.without) << name << ": the table changes the picture";
    };
    const TablePictures drawn = with_and_without_the_table(harness, 2);
    EXPECT_TRUE(drawn.with != drawn.without) << "the table changes nothing at all";
    renderer_vars.pathTracingMaxBounces = 1;
    expect_unmoved("one segment");
    renderer_vars.pathTracingMaxBounces = 3;
    renderer_vars.pathTracingFurnace = true;
    expect_unmoved("the furnace");
    renderer_vars.pathTracingFurnace = false;
    scene_vars.directional_light_ambient = 0.0F;
    expect_unmoved("no ambient light");
    scene_vars.directional_light_ambient = 1.0F;
    scene_vars.skybox_enabled = false;
    expect_unmoved("the gradient of a hidden skybox");
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
}

// The glow around a low sun has cells of its own, turned with that sun, and each sky's are there in its first frame.
TEST(GoldenRender, TheSkyTableFollowsTheSkyThatShows)
{
    SKIP_WITHOUT_GPU();

    const TempSkybox sky = patched_skybox(at_azimuth(45.0F, 0.4F), 12.0F);
    ASSERT_TRUE(sky.written()) << "could not write the skybox";
    const ScopedEnvVar use_sky("KATAGLYPHIS_SKYBOX_DIR", sky.string().c_str());
    const auto walls = write_two_walls("kataglyphis_low_sun_walls.gltf");
    ASSERT_TRUE(walls.has_value()) << "could not write the walls";
    const std::string walls_path = walls->string();
    const ScopedModelOverride use_walls(walls_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "no ray tracing on this device"; }
    path_trace_the_skys_light(harness);
    auto &scene_vars = harness.settings.scene;
    scene_vars.directional_light_radiance = 5.0F;
    set_sun(scene_vars, towards(5.0F, 50.0F));
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_TRUE(harness.feedback.tracingReady) << "nothing was path traced";
    face_wall(harness, 0.0F);

    ScopedValidationErrorCounter errors;
    const std::uint64_t drains = harness.renderer->deviceIdleWaitCount();
    const auto first_frame = [&](bool atmosphere) {
        scene_vars.atmosphere_enabled = atmosphere;
        harness.settings.renderer.pathTracingTargetSamples = 0;
        harness.settings.renderer.pathTracingRestartRequested = true;
        uint32_t width = 0;
        uint32_t height = 0;
        return harness.capture_hdr_frame(width, height);
    };
    const std::vector<float> photo = first_frame(false);
    const std::vector<float> computed = first_frame(true);
    ASSERT_FALSE(photo.empty());
    EXPECT_TRUE(computed != photo) << "both skies look alike, so the test sees nothing";
    harness.render_frames(SETTLE_FRAMES);
    EXPECT_TRUE(first_frame(true) == computed) << "the first frame did not have the computed sky's cells yet";
    EXPECT_TRUE(first_frame(false) == photo) << "the photo's cells are gone";
    EXPECT_TRUE(first_frame(true) == computed) << "the computed sky's cells are gone";
    EXPECT_EQ(harness.renderer->deviceIdleWaitCount(), drains) << "another sky's cells drained the device";

    const TablePictures pictures = with_and_without_the_table(harness, 8);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    // OxidANT measures a third of the noise there.
    expect_less_noise(pictures, 1.5);
    expect_one_mean(pictures, 0.03);
    EXPECT_EQ(errors.errorCount(), 0);
}

// Each sky keeps its own light maps: the first frame after a switch, or after a shader reload, already has its own.
TEST(GoldenRender, ThePhotosLightReturnsWhenTheComputedSkyGoes)
{
    SKIP_WITHOUT_GPU();

    const TempSkybox red_sky = red_skybox();
    ASSERT_TRUE(red_sky.written()) << "could not write the red skybox";
    const ScopedEnvVar use_red_sky("KATAGLYPHIS_SKYBOX_DIR", red_sky.string().c_str());
    const auto box = write_box("kataglyphis_two_skies_box.gltf");
    ASSERT_TRUE(box.has_value()) << "could not write the box";
    const std::string box_path = box->string();
    const ScopedModelOverride use_box(box_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    harness.camera->set_camera_position(5.0F * at_azimuth(45.0F, 0.2F));
    harness.camera->set_orientation(225.0F, -10.0F);
    harness.render_frames(WARMUP_FRAMES);

    ScopedValidationErrorCounter errors;
    const std::uint64_t drains = harness.renderer->deviceIdleWaitCount();
    const auto first_frame = [&](bool atmosphere) {
        scene_vars.atmosphere_enabled = atmosphere;
        uint32_t width = 0;
        uint32_t height = 0;
        return harness.capture_hdr_frame(width, height);
    };
    const std::vector<float> photo = first_frame(false);
    const std::vector<float> computed = first_frame(true);
    ASSERT_FALSE(photo.empty());
    ASSERT_EQ(computed.size(), photo.size());
    EXPECT_NE(computed, photo) << "both skies look alike, so the test sees nothing";
    harness.render_frames(SETTLE_FRAMES);
    EXPECT_EQ(first_frame(true), computed) << "the first frame did not have the computed sky's light yet";
    EXPECT_EQ(first_frame(false), photo) << "the photo's light is gone";
    EXPECT_EQ(first_frame(true), computed) << "the computed sky's light is gone";
    EXPECT_EQ(harness.renderer->deviceIdleWaitCount(), drains) << "a switch of the sky drained the device";

    renderer_vars.shader_hot_reload_triggered = true;
    EXPECT_EQ(first_frame(true), computed) << "the reload left the computed sky's maps empty";
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(errors.errorCount(), 0);
}

// A bake that bails, as after a failed skybox upload, leaves the maps sampleable and the scene on the analytic sky.
TEST(GoldenRender, AFailedAmbientBakeLeavesSampleableMapsAndTheAnalyticSky)
{
    SKIP_WITHOUT_GPU();

    const TempSkybox red_sky = red_skybox();
    ASSERT_TRUE(red_sky.written()) << "could not write the red skybox";
    const ScopedEnvVar use_red_sky("KATAGLYPHIS_SKYBOX_DIR", red_sky.string().c_str());
    const auto card = write_white_card("kataglyphis_unbaked_card.gltf");
    ASSERT_TRUE(card.has_value()) << "could not write the white card";

    const ScopedModelOverride use_shadow_rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    ASSERT_FALSE(harness.renderer->skyIsAnalytic()) << "the red faces did not load, so the test measures nothing";
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.directional_light_radiance = 0.0F;
    scene_vars.shadows_enabled = false;
    harness.camera->set_camera_position(glm::vec3(0.0F, 6.0F, 26.0F));
    const glm::vec3 centre(0.0F, 5.0F, 18.0F);
    const glm::mat4 placement = glm::translate(glm::mat4(1.0F), centre) * glm::scale(glm::mat4(1.0F), glm::vec3(3.0F));
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_TRUE(harness.renderer->addModel(card->string(), placement).has_value()) << "adding the card failed";

    // After the harness: the arm64 runner's PowerVR ICD logs loader errors while devices are enumerated.
    ScopedValidationErrorCounter validation_errors;
    harness.renderer->simulateFailedAmbientBakeForTesting();
    for (const LitMode &mode : raster_and_ray_traced_modes(harness)) {
        SCOPED_TRACE(mode.name);
        renderer_vars.rasterizationMode = mode.raster;
        renderer_vars.raytracing = mode.raytracing;
        harness.render_frames(SETTLE_FRAMES);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost drawing over unbaked maps.";
        ASSERT_EQ(radiance.size(), static_cast<size_t>(width) * height * 4U);
        const auto mean = mean_radiance_at(harness, radiance, width, height, centre);
        ASSERT_TRUE(mean.has_value()) << "the card's centre projects outside the frame";
        GTEST_LOG_(INFO) << mode.name << ", unbaked under the red skybox: card (" << mean->r << ", " << mean->g << ", "
                         << mean->b << ")";
        EXPECT_GT(mean->b, 0.05) << "the card is unlit: the zeroed maps lit it instead of the analytic sky";
        EXPECT_GT(mean->b, mean->r) << "the card takes the red sky: an unbaked map lit it";
    }

    EXPECT_EQ(validation_errors.errorCount(), 0)
      << "drawing over unbaked maps logged a validation error - VUID-vkCmdDraw-None-09600 if set 0 bound a map "
         "that nothing moved out of UNDEFINED (AmbientMaps.cpp)";
}

// glTF scopes occlusionTexture to indirect light: it darkens the sky's share of a card and leaves the sun's alone.
TEST(GoldenRender, TheOcclusionMapDarkensTheSkysLightAndNotTheSuns)
{
    SKIP_WITHOUT_GPU();

    const auto plain = write_white_card("kataglyphis_plain_card.gltf");
    // A black occlusion texel at strength 0.5: lerp(1, 0, 0.5) leaves half the sky.
    const auto occluded = write_white_card("kataglyphis_occluded_card.gltf", [](auto &gltf) {
        gltf["images"] = nlohmann::json::array({ { { "uri", ZERO_ROUGHNESS_PNG } } });
        gltf["textures"] = nlohmann::json::array({ { { "source", 0 } } });
        gltf["materials"][0]["occlusionTexture"] = { { "index", 0 }, { "strength", 0.5 } };
    });
    ASSERT_TRUE(plain.has_value() && occluded.has_value()) << "could not write the cards";

    const ScopedModelOverride use_shadow_rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = false;
    harness.camera->set_camera_position(glm::vec3(0.0F, 6.0F, 26.0F));
    const glm::vec3 left(-1.8F, 5.0F, 18.0F);
    const glm::vec3 right(1.8F, 5.0F, 18.0F);
    const auto place = [](const glm::vec3 &at) {
        return glm::translate(glm::mat4(1.0F), at) * glm::scale(glm::mat4(1.0F), glm::vec3(3.0F));
    };
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_TRUE(harness.renderer->addModel(plain->string(), place(left)).has_value()) << "adding the plain card failed";
    ASSERT_TRUE(harness.renderer->addModel(occluded->string(), place(right)).has_value())
      << "adding the occluded card failed";

    const float sun_radiance = GUISceneSharedVars{}.directional_light_radiance;
    for (const LitMode &mode : raster_and_ray_traced_modes(harness)) {
        SCOPED_TRACE(mode.name);
        renderer_vars.rasterizationMode = mode.raster;
        renderer_vars.raytracing = mode.raytracing;
        // 0: the sky alone; 1: the sun alone.
        std::array<std::array<glm::dvec3, 2>, 2> cards{};
        for (size_t light = 0; light < 2; ++light) {
            scene_vars.directional_light_radiance = light == 0U ? 0.0F : sun_radiance;
            scene_vars.directional_light_ambient = light == 0U ? kMaxAmbient : 0.0F;
            harness.render_frames(SETTLE_FRAMES);
            uint32_t width = 0;
            uint32_t height = 0;
            const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
            ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
            ASSERT_EQ(radiance.size(), static_cast<size_t>(width) * height * 4U);
            const auto plain_mean = mean_radiance_at(harness, radiance, width, height, left);
            const auto occluded_mean = mean_radiance_at(harness, radiance, width, height, right);
            ASSERT_TRUE(plain_mean.has_value() && occluded_mean.has_value()) << "a card projects outside the frame";
            cards[light] = { *plain_mean, *occluded_mean };
            GTEST_LOG_(INFO) << mode.name << (light == 0U ? ", sky only" : ", sun only") << ": plain (" << plain_mean->r
                             << ", " << plain_mean->g << ", " << plain_mean->b << "), occluded (" << occluded_mean->r
                             << ", " << occluded_mean->g << ", " << occluded_mean->b << ")";
        }
        for (int c = 0; c < 3; ++c) {
            ASSERT_GT(cards[0][0][c], 1e-3) << "the sky leaves the plain card unlit, so the test measures nothing";
            EXPECT_NEAR(cards[0][1][c] / cards[0][0][c], 0.5, 0.03) << "channel " << c << ": the sky's share";
            ASSERT_GT(cards[1][0][c], 1e-3) << "the sun leaves the plain card unlit, so the test measures nothing";
            EXPECT_NEAR(cards[1][1][c] / cards[1][0][c], 1.0, 0.01)
              << "channel " << c << ": the occlusion map darkened the sun";
        }
    }
}

// Post's whole chain against its formula, texel by texel of one frame: the HDR capture is exactly what post read.
TEST(GoldenRender, PostEncodesEachHdrTexelThroughAcesAndSrgb)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &scene_vars = harness.settings.scene;
    harness.useForwardRaster();
    scene_vars.shadows_enabled = true;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost while warming up.";

    // A dim and the default exposure of one view: the dim one fills the toe and the middle, the default the shoulder.
    const std::array<float, 2> radiances{ 0.1F * scene_vars.directional_light_radiance,
        scene_vars.directional_light_radiance };
    size_t dark = 0;
    size_t mid_grey = 0;
    size_t shoulder = 0;
    double mid_grey_level_sum = 0.0;
    double mid_grey_formula_sum = 0.0;
    for (const float radiance : radiances) {
        SCOPED_TRACE("directional radiance " + std::to_string(radiance));
        scene_vars.directional_light_radiance = radiance;
        harness.render_frames(SETTLE_FRAMES);

        harness.renderer->requestFrameCapture();
        harness.renderer->requestHdrCapture();
        harness.render_frame();
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t hdr_width = 0;
        uint32_t hdr_height = 0;
        const std::vector<uint8_t> display = harness.renderer->takeCapturedFrame(width, height);
        const std::vector<uint8_t> raw_hdr = harness.renderer->takeCapturedHdrFrame(hdr_width, hdr_height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << "Device lost during capture.";
        ASSERT_EQ(width, hdr_width);
        ASSERT_EQ(height, hdr_height);
        ASSERT_EQ(display.size(), static_cast<size_t>(width) * height * 4U);
        ASSERT_EQ(raw_hdr.size(), display.size() * 2U);

        // Every texel, the sky's included: it is radiance in the HDR target like the scene, at alpha 1.
        size_t opaque = 0;
        size_t matching = 0;
        int worst_delta = 0;
        for (size_t pixel = 0; pixel < display.size() / 4U; ++pixel) {
            const auto half_at = [&](size_t channel) {
                const size_t at = (pixel * 4U + channel) * 2U;
                return static_cast<double>(
                  glm::unpackHalf1x16(static_cast<uint16_t>(raw_hdr[at] | (raw_hdr[at + 1U] << 8U))));
            };
            if (half_at(3U) < 0.999) { continue; }
            ++opaque;
            int pixel_delta = 0;
            for (size_t channel = 0; channel < 3U; ++channel) {
                const double linear = half_at(channel);
                const double expected = post_display_level(linear);
                pixel_delta = std::max(pixel_delta,
                  static_cast<int>(
                    std::lround(std::abs(expected - static_cast<double>(display[pixel * 4U + channel])))));
                if (channel != 1U) { continue; }
                if (linear < 0.05) { ++dark; }
                if (linear > 1.0) { ++shoulder; }
                // Half a stop each side of 0.18, graded against the formula's mean over the same texels.
                if (linear > 0.18 / std::numbers::sqrt2 && linear < 0.18 * std::numbers::sqrt2) {
                    ++mid_grey;
                    mid_grey_level_sum += static_cast<double>(display[pixel * 4U + channel]);
                    mid_grey_formula_sum += expected;
                }
            }
            worst_delta = std::max(worst_delta, pixel_delta);
            // One level for the 8-bit rounding, one for the GPU's pow and division.
            if (pixel_delta <= 2) { ++matching; }
        }
        const double match_fraction = opaque > 0U ? static_cast<double>(matching) / static_cast<double>(opaque) : 0.0;
        GTEST_LOG_(INFO) << opaque << " opaque texels, " << match_fraction * 100.0 << " % within 2 levels (worst "
                         << worst_delta << ")";
        ASSERT_EQ(opaque, display.size() / 4U) << "Transparent HDR texels: the sky left part of the target unfilled.";
        EXPECT_GT(match_fraction, 0.999) << "Post's output is not ACES then sRGB of what it read.";
    }

    // Both frames together must exercise the toe, the middle and the shoulder, or a match proves one segment only.
    const double mid_grey_level = mid_grey > 0U ? mid_grey_level_sum / static_cast<double>(mid_grey) : 0.0;
    const double mid_grey_formula = mid_grey > 0U ? mid_grey_formula_sum / static_cast<double>(mid_grey) : 0.0;
    GTEST_LOG_(INFO) << "green texels: below 0.05 " << dark << ", within half a stop of 0.18 " << mid_grey
                     << " (mean level " << mid_grey_level << ", formula " << mid_grey_formula << "), above 1.0 "
                     << shoulder;
    EXPECT_GT(dark, 1000U) << "No dark texels: the toe goes unchecked.";
    EXPECT_GT(mid_grey, 1000U) << "No texels near 0.18: the middle goes unchecked.";
    EXPECT_GT(shoulder, 1000U) << "No texels above 1.0: the shoulder goes unchecked.";
    EXPECT_NEAR(mid_grey_level, mid_grey_formula, 2.0)
      << "Linear 0.18 should display at level 141: 46 is no tonemap and no encode, 68 no encode, 118 no tonemap.";
}

// FXAA after the tonemap: a slanted card's one-sample staircase gets blended steps, a flat region keeps its pixels.
TEST(GoldenRender, FxaaSmoothsTheRasterStaircaseAndLeavesFlatRegionsAlone)
{
    SKIP_WITHOUT_GPU();

    nlohmann::json white;
    white["pbrMetallicRoughness"] = { { "baseColorFactor", { 1.0, 1.0, 1.0, 1.0 } } };
    white["doubleSided"] = true;
    white["extensions"]["KHR_materials_unlit"] = nlohmann::json::object();
    // Turned 20 degrees about the view axis, so every edge is a staircase of one-pixel steps.
    const double half_turn = glm::radians(10.0);
    const auto scene = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_fxaa_card.gltf", [&](auto &gltf) {
        make_card_scene(
          gltf, { white }, { { 0, { { "rotation", { 0.0, 0.0, std::sin(half_turn), std::cos(half_turn) } } } } });
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit" });
    });
    ASSERT_TRUE(scene.has_value()) << "could not write the slanted card";

    ScopedModelOverride card(scene->string().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.shadows_enabled = false;
    // White on the flat navy: two colours, so every pixel between them is a blend FXAA made.
    scene_vars.skybox_enabled = false;
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, 1.8F));
    harness.camera->set_orientation(-90.0F, 0.0F);
    harness.render_frames(WARMUP_FRAMES);

    uint32_t width = 0;
    uint32_t height = 0;
    const auto capture = [&](FxaaMode mode) {
        renderer_vars.fxaaMode = mode;
        harness.render_frames(SETTLE_FRAMES);
        return harness.capture_frame(width, height);
    };
    const std::vector<uint8_t> off = capture(FxaaMode::Off);
    const std::vector<std::string> off_stages = harness.renderer->renderStageRegistry().lastRecorded();
    const std::vector<uint8_t> always = capture(FxaaMode::Always);
    const std::vector<std::string> always_stages = harness.renderer->renderStageRegistry().lastRecorded();
    const std::vector<uint8_t> raster = capture(FxaaMode::Raster);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    ASSERT_FALSE(off.empty());
    ASSERT_EQ(always.size(), off.size());
    EXPECT_EQ(std::count(off_stages.begin(), off_stages.end(), "fxaa"), 0) << "FXAA off still recorded its stage";
    ASSERT_GE(always_stages.size(), 2U);
    EXPECT_EQ(always_stages[always_stages.size() - 2U], "post");
    EXPECT_EQ(always_stages.back(), "fxaa") << "FXAA must be the last stage, after post";
    EXPECT_EQ(raster, always) << "Raster mode must filter a raster frame as Always does";

    // An edge pixel: a step of more than 4 levels to a 4-neighbour in the unfiltered frame.
    const auto level = [&](const std::vector<uint8_t> &frame, uint32_t x, uint32_t y) {
        return luminance_of(frame, static_cast<size_t>(y) * width + x);
    };
    std::vector<bool> edge(off.size() / 4U, false);
    for (uint32_t y = 1; y + 1U < height; ++y) {
        for (uint32_t x = 1; x + 1U < width; ++x) {
            const double centre = level(off, x, y);
            edge[static_cast<size_t>(y) * width + x] =
              std::abs(centre - level(off, x + 1U, y)) > 4.0 || std::abs(centre - level(off, x - 1U, y)) > 4.0
              || std::abs(centre - level(off, x, y + 1U)) > 4.0 || std::abs(centre - level(off, x, y - 1U)) > 4.0;
        }
    }
    // The card and the sky are the only two colours; a blended step lies between them.
    double card_level = 0.0;
    double sky_level = 255.0;
    for (size_t pixel = 0; pixel < edge.size(); ++pixel) {
        card_level = std::max(card_level, luminance_of(off, pixel));
        sky_level = std::min(sky_level, luminance_of(off, pixel));
    }
    const auto between = [&](const std::vector<uint8_t> &frame, size_t pixel) {
        const double value = luminance_of(frame, pixel);
        return value > sky_level + 10.0 && value < card_level - 10.0;
    };
    size_t edges = 0;
    size_t off_blended = 0;
    size_t fxaa_blended = 0;
    size_t flat = 0;
    size_t flat_moved = 0;
    for (uint32_t y = 3; y + 3U < height; ++y) {
        for (uint32_t x = 3; x + 3U < width; ++x) {
            const size_t pixel = static_cast<size_t>(y) * width + x;
            if (edge[pixel]) {
                ++edges;
                if (between(off, pixel)) { ++off_blended; }
                if (between(always, pixel)) { ++fxaa_blended; }
                continue;
            }
            bool near_edge = false;
            for (int dy = -2; dy <= 2 && !near_edge; ++dy) {
                for (int dx = -2; dx <= 2 && !near_edge; ++dx) {
                    near_edge = edge[static_cast<size_t>(static_cast<int>(y) + dy) * width
                                     + static_cast<size_t>(static_cast<int>(x) + dx)];
                }
            }
            if (near_edge) { continue; }
            ++flat;
            if (channel_delta(off, always, pixel) > 1) { ++flat_moved; }
        }
    }
    GTEST_LOG_(INFO) << "card " << card_level << ", sky " << sky_level << "; " << edges << " edge px: blended "
                     << off_blended << " without FXAA, " << fxaa_blended << " with; " << flat_moved << " of " << flat
                     << " flat px moved";
    ASSERT_GT(edges, 1000U) << "the card shows too little edge - check the placement";
    // The control: without FXAA the staircase has no step between card and sky to find.
    EXPECT_LT(static_cast<double>(off_blended), 0.01 * static_cast<double>(edges))
      << "the unfiltered frame already blends its edges, so the measure cannot see FXAA";
    EXPECT_GT(static_cast<double>(fxaa_blended), 0.3 * static_cast<double>(edges))
      << "FXAA did not soften the staircase";
    EXPECT_EQ(flat_moved, 0U) << "FXAA moved pixels away from every edge";

    if (harness.renderer->tracesRays()) {
        // A traced frame is no raster frame: Raster leaves it as Off does.
        renderer_vars.raytracing = true;
        const std::vector<uint8_t> traced_off = capture(FxaaMode::Off);
        const std::vector<uint8_t> traced_raster = capture(FxaaMode::Raster);
        const std::vector<uint8_t> traced_always = capture(FxaaMode::Always);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        EXPECT_EQ(traced_raster, traced_off) << "Raster mode filtered a ray-traced frame";
        EXPECT_NE(traced_always, traced_off) << "Always mode left a ray-traced frame's edges alone";
    }
}

// Without faces (FETCH_ASSETS=OFF, a failed fetch) the sky is OxidANT's gradient, not the black cube that stood in until 2026-11-18.
TEST(GoldenRender, WithoutSkyboxFacesTheSkyIsTheAnalyticGradient)
{
    SKIP_WITHOUT_GPU();

    const ScopedEnvVar no_faces("KATAGLYPHIS_SKYBOX_DIR", "Resources/Textures/Skybox/no-such-sky");
    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    ASSERT_TRUE(harness.renderer->skyIsAnalytic()) << "KATAGLYPHIS_SKYBOX_DIR named no faces, yet a cube map loaded";

    harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    scene_vars.clouds_enabled = false;
    harness.render_frames(WARMUP_FRAMES);

    uint32_t width = 0;
    uint32_t height = 0;
    const auto capture = [&](bool skybox) {
        scene_vars.skybox_enabled = skybox;
        harness.render_frames(SETTLE_FRAMES);
        return harness.capture_frame(width, height);
    };
    // The navy of the switched-off sky marks the sky pixels; the analytic sky then fills exactly those.
    const std::vector<uint8_t> navy = capture(false);
    const std::vector<uint8_t> sky = capture(true);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    ASSERT_FALSE(navy.empty());
    ASSERT_EQ(sky.size(), navy.size());
    dump_cloud_frame("analytic-sky-navy", navy, width, height);
    dump_cloud_frame("analytic-sky", sky, width, height);

    // Every gradient colour lies between its three anchors, channel by channel, as post shows them.
    std::array<int, 3> lowest{ 255, 255, 255 };
    std::array<int, 3> highest{ 0, 0, 0 };
    for (const glm::vec3 &anchor :
      { Kataglyphis::kAnalyticSkyZenith, Kataglyphis::kAnalyticSkyHorizon, Kataglyphis::kAnalyticSkyGround }) {
        for (size_t c = 0; c < 3U; ++c) {
            lowest[c] = std::min(lowest[c], displayed_byte(anchor[static_cast<int>(c)]));
            highest[c] = std::max(highest[c], displayed_byte(anchor[static_cast<int>(c)]));
        }
    }
    size_t sky_pixels = 0;
    size_t dark = 0;
    size_t outside = 0;
    double blue_minus_red = 0.0;
    for (size_t pixel = 0; pixel < navy.size() / 4U; ++pixel) {
        if (!is_disabled_sky(navy, pixel)) { continue; }
        ++sky_pixels;
        const size_t base = pixel * 4U;
        if (std::max({ sky[base], sky[base + 1U], sky[base + 2U] }) < 20U) { ++dark; }
        bool off = false;
        for (size_t c = 0; c < 3U; ++c) {
            off = off || sky[base + c] < lowest[c] - 3 || sky[base + c] > highest[c] + 3;
        }
        if (off) { ++outside; }
        blue_minus_red += static_cast<double>(sky[base + 2U]) - static_cast<double>(sky[base]);
    }
    ASSERT_GT(sky_pixels, 5000U) << "the rig shows too little sky - check the framing";
    blue_minus_red /= static_cast<double>(sky_pixels);
    GTEST_LOG_(INFO) << "analytic sky over " << sky_pixels << " px: " << dark << " dark, " << outside
                     << " outside the anchors (" << lowest[0] << ".." << highest[0] << ", " << lowest[1] << ".."
                     << highest[1] << ", " << lowest[2] << ".." << highest[2] << "), blue - red " << blue_minus_red;

    EXPECT_EQ(dark, 0U) << "a missing skybox still draws the black fallback cube";
    EXPECT_LT(static_cast<double>(outside), 0.01 * static_cast<double>(sky_pixels))
      << "the sky is not OxidANT's zenith-horizon-ground gradient";
    EXPECT_GT(blue_minus_red, 10.0) << "the analytic sky is not blue overhead";
}

// The sky is radiance in the HDR target in every mode: drawn by the sky pass, or the path tracer's camera miss.
TEST(GoldenRender, SkyFillsTheHdrTargetInEveryMode)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    auto &scene_vars = harness.settings.scene;
    // One known radiance: sky.slang untonemaps the navy, so post shows (0, 0, 0.5) again.
    scene_vars.skybox_enabled = false;
    scene_vars.clouds_enabled = false;
    renderer_vars.pathTracingSamplesPerPixel = 1;
    renderer_vars.pathTracingMaxBounces = 1;
    harness.render_frames(WARMUP_FRAMES);
    const float navy = Kataglyphis::cloudAmbientOfDisabledSky().top.z;

    struct Mode
    {
        const char *name;
        RasterizationMode raster;
        bool raytracing;
        bool pathTracing;
    };
    std::vector<Mode> modes = { Mode{ "forward", RasterizationMode::Forward, false, false },
        Mode{ "deferred", RasterizationMode::Deferred, false, false } };
    if (harness.renderer->tracesRays()) {
        modes.push_back(Mode{ "ray traced", RasterizationMode::Forward, true, false });
        modes.push_back(Mode{ "path traced", RasterizationMode::Forward, false, true });
    }
    for (const Mode &mode : modes) {
        renderer_vars.rasterizationMode = mode.raster;
        renderer_vars.raytracing = mode.raytracing;
        renderer_vars.pathTracing = mode.pathTracing;
        harness.render_frames(SETTLE_FRAMES);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
        const std::vector<uint8_t> frame = harness.capture_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << mode.name;
        ASSERT_EQ(radiance.size(), frame.size()) << mode.name;

        size_t transparent = 0;
        size_t sky_texels = 0;
        size_t sky_shown = 0;
        for (size_t pixel = 0; pixel < frame.size() / 4U; ++pixel) {
            const float *texel = &radiance[pixel * 4U];
            if (texel[3] < 0.999F) { ++transparent; }
            if (std::abs(texel[0]) > 0.01F || std::abs(texel[1]) > 0.01F || std::abs(texel[2] - navy) > 0.01F) {
                continue;
            }
            ++sky_texels;
            if (is_disabled_sky(frame, pixel)) { ++sky_shown; }
        }
        GTEST_LOG_(INFO) << mode.name << ": " << transparent << " transparent HDR texels, " << sky_texels
                         << " at the navy's radiance " << navy << ", " << sky_shown << " of them shown as the navy";
        // Before the sky drew into the HDR target, every sky texel here was alpha 0 and post blended over a sky pass.
        EXPECT_EQ(transparent, 0U) << mode.name << ": the sky left part of the HDR target unfilled";
        EXPECT_GT(sky_texels, 5000U) << mode.name << ": the HDR target holds no sky radiance - check the framing";
        EXPECT_GT(static_cast<double>(sky_shown), 0.99 * static_cast<double>(sky_texels))
          << mode.name << ": post does not show the sky's radiance as the navy";
    }
}

// Radiance past fp16's 65504 stores as +Inf (lavapipe: 65504), and the tonemap turns Inf into black NaN.
TEST(GoldenRender, HdrTargetStaysBelowTheHalfFloatMaximum)
{
    SKIP_WITHOUT_GPU();

    const auto lamp =
      write_gltf_variant(EMISSIVE_STRENGTH_CARD_MODEL, "kataglyphis_overbright_card.gltf", [](auto &gltf) {
          gltf["materials"][0]["extensions"]["KHR_materials_emissive_strength"]["emissiveStrength"] = 1.0e6;
      });
    ASSERT_TRUE(lamp.has_value()) << "could not write the overbright card";

    ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);

    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.pathTracingSamplesPerPixel = 1;
    renderer_vars.pathTracingMaxBounces = 2;
    harness.render_frames(WARMUP_FRAMES);
    ASSERT_TRUE(harness.renderer->addModel(lamp->string(), panel_free_card_placement()).has_value())
      << "adding the overbright card failed";

    struct Mode
    {
        const char *name;
        RasterizationMode raster;
        bool raytracing;
        bool pathTracing;
    };
    std::vector<Mode> modes = { Mode{ "forward", RasterizationMode::Forward, false, false },
        Mode{ "deferred", RasterizationMode::Deferred, false, false } };
    if (harness.renderer->tracesRays()) {
        modes.push_back(Mode{ "ray traced", RasterizationMode::Forward, true, false });
        modes.push_back(Mode{ "path traced", RasterizationMode::Forward, false, true });
    }
    // hdr_safe.slang's HDR_MAX, as fp16 rounds it; every pass that writes the HDR target clamps to it.
    constexpr float HDR_MAX = 65000.0F;
    for (const Mode &mode : modes) {
        renderer_vars.rasterizationMode = mode.raster;
        renderer_vars.raytracing = mode.raytracing;
        renderer_vars.pathTracing = mode.pathTracing;
        harness.render_frames(SETTLE_FRAMES);
        uint32_t width = 0;
        uint32_t height = 0;
        const std::vector<float> radiance = harness.capture_hdr_frame(width, height);
        const std::vector<uint8_t> frame = harness.capture_frame(width, height);
        ASSERT_FALSE(harness.renderer->hasDeviceLost()) << mode.name;
        ASSERT_FALSE(radiance.empty()) << mode.name;
        ASSERT_FALSE(frame.empty()) << mode.name;

        const HdrRange range = hdr_range(radiance);
        const double lamp_luma = mean_luminance_in_crop(frame, width, height, panel_free_card_box(width, height));
        GTEST_LOG_(INFO) << mode.name << ": " << range.non_finite << " non-finite HDR channels, largest "
                         << range.largest << ", lamp luma " << lamp_luma;

        EXPECT_EQ(range.non_finite, 0U) << mode.name << " wrote Inf or NaN to the HDR target";
        EXPECT_LE(range.largest, HDR_MAX) << mode.name << " wrote radiance past the fp16-safe maximum";
        EXPECT_GE(range.largest, 0.9F * HDR_MAX) << mode.name << ": the lamp never reached the clamp - check it";
        EXPECT_GT(lamp_luma, 240.0) << mode.name << ": the overbright lamp does not tonemap to white";
    }
}

// The Skybox's inspector title reads Procedural while no cube map loaded, as Rust's does, and Cube map once one has.
TEST(GoldenRender, TheSkyboxTitleSaysWhetherACubeMapLoaded)
{
    SKIP_WITHOUT_GPU();

    ScopedModelOverride nothing("Models/ShadowTest/no_such_model.obj");
    {
        const ScopedEnvVar no_faces("KATAGLYPHIS_SKYBOX_DIR", "Resources/Textures/Skybox/no-such-sky");
        EngineHarness harness;
        harness.render_frames(1);
        ASSERT_TRUE(harness.renderer->skyIsAnalytic())
          << "KATAGLYPHIS_SKYBOX_DIR named no faces, yet a cube map loaded";
        EXPECT_TRUE(harness.feedback.skyIsAnalytic) << "the renderer does not tell the editor";
        EXPECT_EQ(harness.gui->skyboxSubtitle(), std::string_view("Procedural"));
        ASSERT_NE(harness.gui->skyNote(), nullptr) << "the Sky tab does not say the procedural sky stands in";
        EXPECT_EQ(std::string_view(harness.gui->skyNote()), "No cube map loaded, so the procedural sky stands in.");
    }

    const TempSkybox red_sky = red_skybox();
    ASSERT_TRUE(red_sky.written()) << "could not write the red faces";
    const ScopedEnvVar use_red_sky("KATAGLYPHIS_SKYBOX_DIR", red_sky.string().c_str());
    EngineHarness harness;
    harness.render_frames(1);
    ASSERT_FALSE(harness.renderer->skyIsAnalytic()) << "the red faces did not load, so the test measures nothing";
    EXPECT_FALSE(harness.feedback.skyIsAnalytic);
    EXPECT_EQ(harness.gui->skyboxSubtitle(), std::string_view("Cube map"));
    EXPECT_EQ(harness.gui->skyNote(), nullptr) << "the Sky tab names the procedural sky while a cube map draws";
}

namespace {

// An unlit card about `centre` with the sides `across` and `up`: the fog's light is all there is to compute around it.
struct FogCard
{
    glm::dvec4 color;
    glm::vec3 centre;
    glm::vec3 across;
    glm::vec3 up;
};

std::optional<GltfVariant> write_fog_cards(const char *file_name, std::span<const FogCard> cards)
{
    return write_gltf_variant(EMISSIVE_CARD_MODEL, file_name, [cards](auto &gltf) {
        std::vector<nlohmann::json> materials;
        std::vector<std::pair<std::size_t, nlohmann::json>> nodes;
        for (const FogCard &card : cards) {
            nodes.emplace_back(materials.size(), card_node(card.centre, card.across, card.up));
            materials.push_back(unlit_material(card.color));
        }
        make_card_scene(gltf, materials, nodes);
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit" });
    });
}

// One colour all around, and the radiance the sky is drawn with: what ACES shows as that colour (aces.slang).
TempSkybox flat_skybox()
{
    return TempSkybox(1, [](const glm::vec3 &) { return SkyColour{ 64, 128, 188 }; });
}
constexpr glm::dvec3 FLAT_SKY(0.054907, 0.150303, 0.359233);

constexpr float FOG_RENDER_SCALE = 0.25F;

// A little over the cards' middle and looking along -z, the horizon in view, at a quarter of the window's resolution.
GUISceneSharedVars &look_into_the_fog(EngineHarness &harness, float density, float height, float glow)
{
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.render_scale = FOG_RENDER_SCALE;
    renderer_vars.pathTracingSamplesPerPixel = 1;
    renderer_vars.pathTracingMaxBounces = 1;
    harness.camera->set_camera_position(glm::vec3(0.0F, 3.4F, 13.8F));
    harness.camera->set_orientation(-90.0F, -10.0F);
    auto &vars = harness.settings.scene;
    vars.directional_light_direction[0] = 0.5F;
    vars.directional_light_direction[1] = 0.8F;
    vars.directional_light_direction[2] = 0.6F;
    vars.directional_light_color[0] = 1.0F;
    vars.directional_light_color[1] = 0.9F;
    vars.directional_light_color[2] = 0.8F;
    vars.directional_light_radiance = 3.0F;
    vars.cascaded_shadow_intensity = 1.0F;
    vars.fog_enabled = true;
    vars.fog_density = density;
    vars.fog_height = height;
    vars.fog_glow = glow;
    return vars;
}

struct HdrPicture
{
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<float> rgba;

    [[nodiscard]] glm::dvec3 at(uint32_t x, uint32_t y) const
    {
        const float *texel = &rgba[(static_cast<std::size_t>(y) * width + x) * 4U];
        return { texel[0], texel[1], texel[2] };
    }
};

// What `mode` shows once it has settled; the path tracer's mean of `frames` frames.
HdrPicture draw_fog(EngineHarness &harness, const SkyLitMode &mode, int frames = 1)
{
    std::ignore = choose_mode(harness, mode);
    harness.render_frames(SETTLE_FRAMES);
    harness.settings.renderer.pathTracingRestartRequested = true;
    if (mode.pathTracing) { harness.render_frames(frames - 1); }
    HdrPicture picture;
    picture.rgba = harness.capture_hdr_frame(picture.width, picture.height);
    if (picture.rgba.size() != static_cast<std::size_t>(picture.width) * picture.height * 4U) { picture = {}; }
    return picture;
}

// Fog in a scene's box, all in sunlight under the flat sky, its air summed in steps, not by the shaders' closed form.
struct UnshadowedFog
{
    glm::dvec3 low;
    glm::dvec3 high;
    GUISceneSharedVars vars;

    // How many times over the air along `dir` hides what stands `distance` away, or infinitely far without one.
    [[nodiscard]] double
      optical_depth(const glm::dvec3 &eye, const glm::dvec3 &dir, const std::optional<double> &distance) const
    {
        const double size = glm::length(high - low);
        const double density = -std::log(1.0 - static_cast<double>(vars.fog_density)) / size;
        const double height = static_cast<double>(vars.fog_height) * size;
        const auto air = [&](double y) { return std::exp(-std::max(y - low.y, 0.0) / height); };
        // The eye stands over the base, so a ray that climbs leaves the fog and any other never does.
        if (!distance.has_value()) {
            return dir.y > 0.0 ? density * height * air(eye.y) / dir.y : std::numeric_limits<double>::infinity();
        }
        constexpr int STEPS = 200;
        const double step = *distance / STEPS;
        double sum = 0.0;
        for (int i = 0; i < STEPS; ++i) { sum += air(eye.y + dir.y * (i + 0.5) * step); }
        return density * step * sum;
    }

    [[nodiscard]] glm::dvec3 before(const glm::dvec3 &color,
      const glm::dvec3 &eye,
      const glm::dvec3 &dir,
      const std::optional<double> &distance) const
    {
        const double left = std::exp(-optical_depth(eye, dir, distance));
        const auto g = static_cast<double>(vars.fog_glow);
        const double towards =
          glm::dot(dir, glm::normalize(glm::dvec3(glm::make_vec3(vars.directional_light_direction))));
        const double phase = (1.0 - g * g) / (4.0 * std::numbers::pi * std::pow(1.0 + g * g - 2.0 * g * towards, 1.5));
        const glm::dvec3 sun = glm::dvec3(glm::make_vec3(vars.directional_light_color))
                               * static_cast<double>(vars.directional_light_radiance);
        return color * left + (FLAT_SKY + sun * phase) * (1.0 - left);
    }
};

// A ray through the plane at a z: how far away that is, and whether it meets the card there.
struct PlaneHit
{
    double distance = 0.0;
    bool on_card = false;
};

// None within two pixels of the edge of the card from `low` to `high`.
std::optional<PlaneHit>
  meet_card(const glm::dvec3 &eye, const glm::dvec3 &dir, const glm::dvec3 &low, const glm::dvec3 &high)
{
    const double distance = (low.z - eye.z) / dir.z;
    const glm::dvec3 at = eye + dir * distance;
    const glm::dvec3 inside = glm::min(at - low, high - at);
    const double margin = std::min(inside.x, inside.y);
    const double pixel = distance * glm::radians(45.0) / (WINDOW_HEIGHT * static_cast<double>(FOG_RENDER_SCALE));
    if (std::abs(margin) < 2.0 * pixel) { return std::nullopt; }
    return PlaneHit{ .distance = distance, .on_card = margin > 0.0 };
}

// Over every fourth pixel: how many rays meet the card from `low` to `high` or pass it, and how far off `expected`.
struct FogMiss
{
    std::size_t pixels = 0;
    double worst = 0.0;
};

std::array<FogMiss, 2> fog_misses(EngineHarness &harness,
  const HdrPicture &picture,
  const glm::dvec3 &low,
  const glm::dvec3 &high,
  const std::function<glm::dvec3(const glm::dvec3 &eye, const glm::dvec3 &dir, const PlaneHit &hit)> &expected)
{
    const glm::dmat4 to_world(harness_inverse_view_projection(harness, picture.width, picture.height));
    const glm::dvec3 eye(harness.camera->get_camera_position());
    std::array<FogMiss, 2> misses{};
    for (uint32_t y = 2; y < picture.height; y += 4U) {
        for (uint32_t x = 2; x < picture.width; x += 4U) {
            const glm::dvec4 along =
              to_world
              * glm::dvec4((x + 0.5) / picture.width * 2.0 - 1.0, (y + 0.5) / picture.height * 2.0 - 1.0, 0.5, 1.0);
            const glm::dvec3 dir = glm::normalize(glm::dvec3(along) / along.w - eye);
            const std::optional<PlaneHit> hit = meet_card(eye, dir, low, high);
            if (!hit.has_value()) { continue; }
            const glm::dvec3 off = glm::abs(picture.at(x, y) - expected(eye, dir, *hit));
            FogMiss &part = misses[hit->on_card ? 0U : 1U];
            ++part.pixels;
            part.worst = std::max({ part.worst, off.r, off.g, off.b });
        }
    }
    return misses;
}

void expect_few_misses(const std::array<FogMiss, 2> &misses, const char *mode, double limit)
{
    for (const FogMiss &part : misses) {
        GTEST_LOG_(INFO) << mode << ": " << part.pixels << " pixels, off by at most " << part.worst;
        EXPECT_GT(part.pixels, 500U) << "too few pixels to measure";
        EXPECT_LT(part.worst, limit);
    }
}

}// namespace

// Half the picture a wall, half the sky: without a shadow, and with the wall's own, which falls behind it, out of view.
TEST(GoldenRender, UnshadowedFogHasItsClosedFormInEveryMode)
{
    SKIP_WITHOUT_GPU();
    const TempSkybox flat_sky = flat_skybox();
    ASSERT_TRUE(flat_sky.written()) << "could not write the flat skybox";
    const ScopedEnvVar use_flat_sky("KATAGLYPHIS_SKYBOX_DIR", flat_sky.string().c_str());
    const std::array<FogCard, 1> cards = { FogCard{ .color = glm::dvec4(0.5, 0.25, 0.75, 1.0),
      .centre = glm::vec3(-6.0F, 1.0F, 0.0F),
      .across = glm::vec3(12.0F, 0.0F, 0.0F),
      .up = glm::vec3(0.0F, 14.0F, 0.0F) } };
    const auto wall = write_fog_cards("kataglyphis_fog_wall.gltf", cards);
    ASSERT_TRUE(wall.has_value()) << "could not write the wall";
    const ScopedModelOverride use_wall(wall->string().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    ASSERT_FALSE(harness.renderer->skyIsAnalytic()) << "the flat faces did not load, so the test measures nothing";
    auto &scene_vars = look_into_the_fog(harness, 0.6F, 0.3F, 0.5F);
    const std::vector<SkyLitMode> modes = every_mode(harness);
    glm::dvec3 low(-12.0, -6.0, 0.0);
    glm::dvec3 high(0.0, 8.0, 0.0);
    const auto expect_the_closed_form = [&](const SkyLitMode &mode, double limit) {
        const HdrPicture picture = draw_fog(harness, mode);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        ASSERT_FALSE(picture.rgba.empty()) << "no frame was captured";
        const UnshadowedFog fog{ .low = low, .high = high, .vars = scene_vars };
        const auto seen = [&](const glm::dvec3 &eye, const glm::dvec3 &dir, const PlaneHit &hit) {
            return hit.on_card ? fog.before(glm::dvec3(cards[0].color), eye, dir, hit.distance)
                               : fog.before(FLAT_SKY, eye, dir, std::nullopt);
        };
        expect_few_misses(fog_misses(harness, picture, low, high, seen), mode.name, limit);
    };
    for (const bool shadows : { false, true }) {
        scene_vars.shadows_enabled = shadows;
        for (const SkyLitMode &mode : modes) {
            SCOPED_TRACE(std::string(mode.name) + (shadows ? ", with shadows" : ", without shadows"));
            // The volume's slice at the wall ends behind it, in the wall's shadow.
            expect_the_closed_form(mode, shadows ? 0.02 : 0.01);
        }
    }

    // The box is the file's under the Model tab's transform, so the fog's base goes with the wall.
    scene_vars.shadows_enabled = false;
    scene_vars.model_position[1] = 3.0F;
    scene_vars.model_transform_changed = true;
    harness.render_frame();
    scene_vars.model_transform_changed = false;
    low.y += 3.0;
    high.y += 3.0;
    expect_the_closed_form(modes[0], 0.01);

    for (const SkyLitMode &mode : modes) {
        SCOPED_TRACE(mode.name);
        scene_vars.fog_enabled = false;
        const HdrPicture off = draw_fog(harness, mode);
        scene_vars.fog_enabled = true;
        const float density = std::exchange(scene_vars.fog_density, 0.0F);
        const HdrPicture thin = draw_fog(harness, mode);
        scene_vars.fog_density = density;
        ASSERT_FALSE(off.rgba.empty()) << "no frame was captured";
        EXPECT_TRUE(off.rgba == thin.rgba) << "air of no density shows";
    }
}

// The wall through 40 km of the computed sky's air, by its closed form; the sky behind it has its own already.
TEST(GoldenRender, TheAirBeforeAWallDimsItAndSendsItsOwnLightInEveryMode)
{
    SKIP_WITHOUT_GPU();
    const std::array<FogCard, 1> cards = { FogCard{ .color = glm::dvec4(0.5, 0.25, 0.75, 1.0),
      .centre = glm::vec3(-6.0F, 1.0F, 0.0F),
      .across = glm::vec3(12.0F, 0.0F, 0.0F),
      .up = glm::vec3(0.0F, 14.0F, 0.0F) } };
    const auto wall = write_fog_cards("kataglyphis_far_air_wall.gltf", cards);
    ASSERT_TRUE(wall.has_value()) << "could not write the wall";
    const ScopedModelOverride use_wall(wall->string().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &scene_vars = look_into_the_fog(harness, 0.6F, 0.3F, 0.5F);
    scene_vars.fog_enabled = false;
    scene_vars.atmosphere_enabled = true;
    constexpr float kDistance = 40.0F;
    const glm::dvec3 low(-12.0, -6.0, 0.0);
    const glm::dvec3 high(0.0, 8.0, 0.0);
    const Kataglyphis::FarAir air = computed_sky_of(scene_vars).farAir(kDistance);
    const glm::dvec3 sun = glm::normalize(glm::dvec3(glm::make_vec3(scene_vars.directional_light_direction)));
    const auto through_the_air = [&](const glm::dvec3 &color, const glm::dvec3 &dir, double distance) {
        const glm::dvec3 left = glm::exp(-glm::dvec3(air.takes) * distance / glm::length(high - low));
        const double cosine = glm::dot(dir, sun);
        const double even = 3.0 / (16.0 * std::numbers::pi) * (1.0 + cosine * cosine);
        // Cornette and Shanks' phase function at 0.8, over the molecules'.
        const double ahead = 0.72 / (2.64 * std::pow(1.64 - 1.6 * cosine, 1.5));
        const glm::dvec3 light =
          (glm::dvec3(air.molecules) + glm::dvec3(air.haze) * ahead) * even + glm::dvec3(air.glow);
        return color * left + light * (1.0 - left);
    };
    for (const SkyLitMode &mode : every_mode(harness)) {
        SCOPED_TRACE(mode.name);
        scene_vars.atmosphere_distance = 0.0F;
        const HdrPicture clear = draw_fog(harness, mode);
        scene_vars.atmosphere_distance = kDistance;
        const HdrPicture seen = draw_fog(harness, mode);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        ASSERT_FALSE(clear.rgba.empty() || seen.rgba.empty()) << "no frame was captured";
        const auto wall_through_the_air = [&](const glm::dvec3 &, const glm::dvec3 &dir, const PlaneHit &hit) {
            return through_the_air(glm::dvec3(cards[0].color), dir, hit.distance);
        };
        const FogMiss on_wall = fog_misses(harness, seen, low, high, wall_through_the_air)[0];
        const FogMiss unlike = fog_misses(harness, clear, low, high, wall_through_the_air)[0];
        GTEST_LOG_(INFO) << mode.name << ": " << on_wall.pixels << " pixels of wall, off by at most " << on_wall.worst
                         << "; without the air " << unlike.worst;
        EXPECT_GT(on_wall.pixels, 500U) << "too few pixels to measure";
        EXPECT_LT(on_wall.worst, 0.005);
        EXPECT_GT(unlike.worst, 0.05) << "the air hardly shows, so the test measures nothing";

        const std::vector<glm::vec3> looks = pixel_directions(harness, seen.width, seen.height);
        const glm::dvec3 eye(harness.camera->get_camera_position());
        std::size_t in_sky = 0;
        std::size_t changed = 0;
        for (std::size_t pixel = 0; pixel < looks.size(); ++pixel) {
            const std::optional<PlaneHit> hit = meet_card(eye, glm::dvec3(looks[pixel]), low, high);
            if (!hit.has_value() || hit->on_card) { continue; }
            ++in_sky;
            changed += texel_rgb(clear.rgba, pixel) == texel_rgb(seen.rgba, pixel) ? 0U : 1U;
        }
        EXPECT_GT(in_sky, 5000U);
        EXPECT_EQ(changed, 0U) << "the sky was drawn through the air a second time";
    }

    // Only the computed sky has such air.
    scene_vars.atmosphere_enabled = false;
    const HdrPicture photo_far = draw_fog(harness, every_mode(harness)[0]);
    scene_vars.atmosphere_distance = 0.0F;
    const HdrPicture photo = draw_fog(harness, every_mode(harness)[0]);
    ASSERT_FALSE(photo.rgba.empty()) << "no frame was captured";
    EXPECT_TRUE(photo.rgba == photo_far.rgba) << "another sky got the air";
}

// Alpha blending puts fogged glass over a fogged wall, and that is what light through both comes to.
TEST(GoldenRender, GlassInFogShowsTheFogBeforeAndBehindIt)
{
    SKIP_WITHOUT_GPU();
    const TempSkybox flat_sky = flat_skybox();
    ASSERT_TRUE(flat_sky.written()) << "could not write the flat skybox";
    const ScopedEnvVar use_flat_sky("KATAGLYPHIS_SKYBOX_DIR", flat_sky.string().c_str());
    const FogCard wall{ .color = glm::dvec4(0.25, 0.75, 0.5, 1.0),
        .centre = glm::vec3(0.0F, 0.0F, -5.0F),
        .across = glm::vec3(40.0F, 0.0F, 0.0F),
        .up = glm::vec3(0.0F, 30.0F, 0.0F) };
    const FogCard glass{ .color = glm::dvec4(0.8, 0.1, 0.2, 0.4),
        .centre = glm::vec3(-4.5F, 1.0F, 3.0F),
        .across = glm::vec3(9.0F, 0.0F, 0.0F),
        .up = glm::vec3(0.0F, 12.0F, 0.0F) };
    const auto file = write_fog_cards("kataglyphis_fog_glass.gltf", std::array{ wall, glass });
    ASSERT_TRUE(file.has_value()) << "could not write the glass";
    const ScopedModelOverride use_glass(file->string().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &scene_vars = look_into_the_fog(harness, 0.7F, 0.5F, 0.3F);
    scene_vars.shadows_enabled = false;
    const UnshadowedFog fog{
        .low = glm::dvec3(-20.0, -15.0, -5.0), .high = glm::dvec3(20.0, 15.0, 3.0), .vars = scene_vars
    };
    const auto seen = [&](const glm::dvec3 &eye, const glm::dvec3 &dir, const PlaneHit &hit) {
        const glm::dvec3 behind = fog.before(glm::dvec3(wall.color), eye, dir, (-5.0 - eye.z) / dir.z);
        if (!hit.on_card) { return behind; }
        return glm::mix(behind, fog.before(glm::dvec3(glass.color), eye, dir, hit.distance), glass.color.a);
    };
    for (const SkyLitMode &mode : every_mode(harness)) {
        // The tracers take glass for solid.
        if (mode.raytracing || mode.pathTracing) { continue; }
        SCOPED_TRACE(mode.name);
        const HdrPicture picture = draw_fog(harness, mode);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        ASSERT_FALSE(picture.rgba.empty()) << "no frame was captured";
        expect_few_misses(
          fog_misses(harness, picture, glm::dvec3(-9.0, -5.0, 3.0), glm::dvec3(0.0, 7.0, 3.0), seen), mode.name, 0.01);
    }
}

namespace {

// The rms difference of two pictures' means over 12 x 12 pixels, but for blocks with a card's edge, which samples blur.
double block_strays(const HdrPicture &a, const HdrPicture &b, const HdrPicture &fogless)
{
    constexpr uint32_t BLOCK = 12;
    double squares = 0.0;
    std::size_t blocks = 0;
    for (uint32_t top = 0; top + BLOCK <= a.height; top += BLOCK) {
        for (uint32_t left = 0; left + BLOCK <= a.width; left += BLOCK) {
            glm::dvec3 sum(0.0);
            bool has_edge = false;
            for (uint32_t y = top; y < top + BLOCK; ++y) {
                for (uint32_t x = left; x < left + BLOCK; ++x) {
                    sum += a.at(x, y) - b.at(x, y);
                    has_edge = has_edge || glm::distance(fogless.at(x, y), fogless.at(left, top)) > 1e-3;
                }
            }
            if (has_edge) { continue; }
            const glm::dvec3 mean = sum / static_cast<double>(BLOCK * BLOCK);
            squares += glm::dot(mean, mean);
            ++blocks;
        }
    }
    EXPECT_GT(blocks, 200U) << "too few blocks without an edge";
    return std::sqrt(squares / static_cast<double>(std::max<std::size_t>(blocks, 1U)));
}

}// namespace

// Slats under a slanted sun: from its first frame on the volume finds the shafts that the path tracer's rays find.
TEST(GoldenRender, TheSunsShaftsStandWhereThePathTracersRaysFindThem)
{
    SKIP_WITHOUT_GPU();
    const TempSkybox flat_sky = flat_skybox();
    ASSERT_TRUE(flat_sky.written()) << "could not write the flat skybox";
    const ScopedEnvVar use_flat_sky("KATAGLYPHIS_SKYBOX_DIR", flat_sky.string().c_str());
    const glm::dvec4 dark(0.02, 0.02, 0.02, 1.0);
    std::vector<FogCard> cards = { FogCard{ .color = dark,
      .centre = glm::vec3(0.0F),
      .across = glm::vec3(18.0F, 0.0F, 0.0F),
      .up = glm::vec3(0.0F, 0.0F, 14.0F) } };
    for (int slat = -3; slat <= 3; ++slat) {
        cards.push_back(FogCard{ .color = dark,
          .centre = glm::vec3(2.4F * static_cast<float>(slat), 7.0F, 0.0F),
          .across = glm::vec3(1.2F, 0.0F, 0.0F),
          .up = glm::vec3(0.0F, 0.0F, 14.0F) });
    }
    const auto slats = write_fog_cards("kataglyphis_fog_slats.gltf", cards);
    ASSERT_TRUE(slats.has_value()) << "could not write the slats";
    const ScopedModelOverride use_slats(slats->string().c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    if (!harness.renderer->tracesRays()) { GTEST_SKIP() << "Hardware raytracing unsupported."; }
    auto &scene_vars = look_into_the_fog(harness, 0.8F, 1.0F, 0.3F);
    scene_vars.directional_light_direction[0] = 0.4F;
    scene_vars.directional_light_direction[1] = 1.0F;
    scene_vars.directional_light_direction[2] = 0.1F;
    harness.camera->set_camera_position(glm::vec3(2.8F, 4.6F, 15.7F));
    harness.camera->set_orientation(-100.0F, -4.0F);

    std::vector<SkyLitMode> modes = every_mode(harness);
    harness.settings.renderer.pathTracingSamplesPerPixel = 8;
    const HdrPicture traced = draw_fog(harness, modes.back(), path_traced_history(8, 8));
    scene_vars.fog_enabled = false;
    const HdrPicture fogless = draw_fog(harness, modes.back());
    scene_vars.fog_enabled = true;
    modes.pop_back();
    scene_vars.shadows_enabled = false;
    const HdrPicture unshadowed = draw_fog(harness, modes[0]);
    scene_vars.shadows_enabled = true;
    ASSERT_FALSE(traced.rgba.empty() || fogless.rgba.empty() || unshadowed.rgba.empty()) << "no frame was captured";
    const double shafts = block_strays(unshadowed, traced, fogless);
    EXPECT_GT(shafts, 0.02) << "the slats shadow next to nothing, so the test measures nothing";
    for (const SkyLitMode &mode : modes) {
        const HdrPicture drawn = draw_fog(harness, mode);
        ASSERT_FALSE(harness.renderer->hasDeviceLost());
        ASSERT_FALSE(drawn.rgba.empty()) << "no frame was captured";
        const double off = block_strays(drawn, traced, fogless);
        GTEST_LOG_(INFO) << mode.name << ": " << off << " off the traced shafts, which are " << shafts << " deep";
        EXPECT_LT(off, 0.1 * shafts) << mode.name << " has the fog's shafts elsewhere";
    }
}
