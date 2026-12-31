// Goldens: OxidANT's particles over the C++ engine's picture, each against its closed form.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include "renderer/DebugView.hpp"

#include "GoldenRenderHarness.hpp"

import kataglyphis.vulkan.renderer;

using namespace Kataglyphis::TestSupport::GoldenRender;
using Kataglyphis::VulkanRendererInternals::ParticleEmitter;

namespace {

constexpr float kEye = 2.0F;
constexpr float kFov = 45.0F;
// A blob's one birth is 1.5 of its 10 s old then: faded in, not yet out.
constexpr double kSettledSeconds = 3.5;
// The half floats' rounding, of the sprite and of the sum.
constexpr double kRounding = 3e-3;
// The way from the screen's edge the depth's texels, half as many at half the scale, may blur.
constexpr float kEdgePixels = 4.0F;

// One disk that stands still.
ParticleEmitter blob(const glm::vec3 &position, const std::array<float, 3> &color, bool additive)
{
    ParticleEmitter emitter;
    emitter.position = { position.x, position.y, position.z };
    emitter.rate = 0.5F;
    emitter.life = 10.0F;
    emitter.size = { 0.8F, 0.8F };
    emitter.color_start = color;
    emitter.color_end = color;
    emitter.opacity = { 0.75F, 0.75F };
    emitter.additive = additive;
    return emitter;
}

// `emitters` alone, with their first birth settled in the next frame.
void emit(EngineHarness &harness, std::span<const ParticleEmitter> emitters)
{
    auto &particles = harness.settings.particles;
    particles.count = 0;
    for (const ParticleEmitter &emitter : emitters) { ASSERT_TRUE(addEmitter(particles, emitter)); }
    ++particles.restarts;
    particles.seconds += kSettledSeconds;
}

struct Picture
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<float> rgba;

    [[nodiscard]] double channel(std::uint32_t x, std::uint32_t y, std::size_t c) const
    { return static_cast<double>(rgba[(static_cast<std::size_t>(y) * width + x) * 4U + c]); }
};

Picture settled(EngineHarness &harness, std::span<const ParticleEmitter> emitters)
{
    emit(harness, emitters);
    harness.render_frames(SETTLE_FRAMES);
    Picture picture;
    picture.rgba = harness.capture_hdr_frame(picture.width, picture.height);
    return picture;
}

// The share of `emitter`'s blob a pixel shows where nothing hides it.
double opacity_at(const ParticleEmitter &emitter, const Picture &picture, std::uint32_t x, std::uint32_t y)
{
    const double away = static_cast<double>(kEye - emitter.position[2]);
    const double unit = 2.0 * std::tan(glm::radians(static_cast<double>(kFov)) * 0.5) * away / picture.height;
    const double across = (x + 0.5 - picture.width * 0.5) * unit - static_cast<double>(emitter.position[0]);
    const double up = (picture.height * 0.5 - y - 0.5) * unit - static_cast<double>(emitter.position[1]);
    const double radius = 0.5 * static_cast<double>(emitter.size[0]);
    const double inside = std::max(1.0 - (across * across + up * up) / (radius * radius), 0.0);
    return inside * inside * static_cast<double>(emitter.opacity[0]);
}

// `picture` is `bare` under the blobs, farthest first, right of the screen's edge and bare left of it.
void expect_under(const Picture &picture, const Picture &bare, std::span<const ParticleEmitter> blobs)
{
    ASSERT_EQ(picture.rgba.size(), bare.rgba.size());
    ASSERT_FALSE(picture.rgba.empty()) << "no frame was captured";
    double worst = 0.0;
    std::string where;
    double most = 0.0;
    for (std::uint32_t y = 0; y < picture.height; ++y) {
        for (std::uint32_t x = 0; x < picture.width; ++x) {
            const float column = static_cast<float>(x) + 0.5F - 0.5F * static_cast<float>(picture.width);
            if (std::abs(column) < kEdgePixels) { continue; }
            for (std::size_t c = 0; c < 3U; ++c) {
                double expected = bare.channel(x, y, c);
                for (const ParticleEmitter &blob : blobs) {
                    const double opacity = column > 0.0F ? opacity_at(blob, picture, x, y) : 0.0;
                    most = std::max(most, opacity);
                    expected = expected * (blob.additive ? 1.0 : 1.0 - opacity)
                               + static_cast<double>(blob.color_start[c] * blob.brightness) * opacity;
                }
                const double off = std::abs(picture.channel(x, y, c) - expected) / std::max(expected, 1.0);
                if (off <= worst) { continue; }
                worst = off;
                where = "pixel " + std::to_string(x) + ", " + std::to_string(y) + " channel " + std::to_string(c)
                        + " is " + std::to_string(picture.channel(x, y, c)) + ", not " + std::to_string(expected);
            }
        }
    }
    EXPECT_GT(most, 0.5) << "no blob is in view";
    EXPECT_LE(worst, kRounding) << where;
}

// A grey wall through the origin, and with `screen` a dark one a unit before its left half; nothing lights either.
void with_wall(bool screen, const std::function<void(EngineHarness &)> &check)
{
    const auto model = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_particle_wall.gltf", [&](auto &gltf) {
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit" });
        std::vector<std::pair<std::size_t, nlohmann::json>> nodes = { { 0U, upright_card(glm::vec3(0.0F), 8.0F) } };
        if (screen) { nodes.emplace_back(1U, upright_card(glm::vec3(-4.0F, 0.0F, 1.0F), 8.0F)); }
        make_card_scene(gltf,
          { unlit_material(glm::dvec4(0.4, 0.4, 0.4, 1.0)), unlit_material(glm::dvec4(0.1, 0.1, 0.1, 1.0)) },
          nodes);
    });
    ASSERT_TRUE(model.has_value()) << "could not write the wall";
    const std::string path = model->string();
    const ScopedModelOverride scene(path.c_str());
    ScopedValidationErrorCounter validation_errors;
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.resize_window(WINDOW_WIDTH / 4, WINDOW_HEIGHT / 4);
    harness.useForwardRaster();
    harness.settings.scene.directional_light_radiance = 0.0F;
    harness.settings.scene.directional_light_ambient = 0.0F;
    harness.settings.scene.skybox_enabled = false;
    harness.settings.renderer.pathTracingSamplesPerPixel = 1;
    harness.settings.renderer.pathTracingMaxBounces = 1;
    harness.camera->set_fov(kFov);
    harness.settings.scene.camera_fov = kFov;
    harness.camera->set_near_plane(0.1F);
    harness.camera->set_far_plane(100.0F);
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.0F, kEye));
    harness.camera->set_orientation(-90.0F, 0.0F);
    harness.render_frames(WARMUP_FRAMES);
    check(harness);
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation_errors.errorCount(), 0);
}

struct Mode
{
    const char *name;
    RasterizationMode path = RasterizationMode::Forward;
    MsaaMode msaa = MsaaMode::Off;
    float scale = 1.0F;
    bool temporal = false;
    bool ray_traced = false;
    bool path_traced = false;
};

constexpr std::array kModes = {
    Mode{ .name = "forward" },
    Mode{ .name = "forward, four samples", .msaa = MsaaMode::Four },
    Mode{ .name = "deferred", .path = RasterizationMode::Deferred },
    Mode{ .name = "half the size", .scale = 0.5F },
    Mode{ .name = "temporal", .temporal = true },
    Mode{ .name = "temporal from half the size", .scale = 0.5F, .temporal = true },
    Mode{ .name = "ray traced", .ray_traced = true },
    Mode{ .name = "path traced", .path_traced = true },
};

void pick(EngineHarness &harness, const Mode &mode)
{
    auto &renderer_vars = harness.settings.renderer;
    renderer_vars.rasterizationMode = mode.path;
    renderer_vars.msaaMode = mode.msaa;
    renderer_vars.render_scale = mode.scale;
    renderer_vars.temporal_aa = mode.temporal;
    renderer_vars.raytracing = mode.ray_traced;
    renderer_vars.pathTracing = mode.path_traced;
}

}// namespace

// Sorted from the back whatever their order, hidden by the screen and by the wall, and added or laid over by formula.
TEST(GoldenRender, ParticlesMeetThePictureByTheirFormulasInEveryMode)
{
    SKIP_WITHOUT_GPU();

    with_wall(true, [](EngineHarness &harness) {
        const ParticleEmitter behind = blob(glm::vec3(0.1F, 0.0F, -0.2F), { 5.0F, 5.0F, 5.0F }, true);
        const ParticleEmitter farther = blob(glm::vec3(0.1F, 0.05F, 0.3F), { 0.9F, 0.2F, 0.0F }, false);
        ParticleEmitter between = blob(glm::vec3(0.15F, 0.0F, 0.5F), { 0.0F, 0.1F, 1.0F }, true);
        between.brightness = 2.0F;
        const ParticleEmitter nearest = blob(glm::vec3(0.1F, -0.05F, 0.8F), { 0.0F, 0.9F, 0.1F }, false);
        const std::array emitters = { nearest, behind, farther, between };
        const std::array seen = { farther, between, nearest };
        for (const Mode &mode : kModes) {
            SCOPED_TRACE(mode.name);
            if ((mode.ray_traced || mode.path_traced) && !harness.renderer->tracesRays()) { continue; }
            pick(harness, mode);
            const Picture bare = settled(harness, {});
            expect_under(settled(harness, emitters), bare, seen);
        }
    });
}

// Without an emitter, and under a debug view, a frame is the one it always was.
TEST(GoldenRender, WithoutAnEmitterThereIsNoBufferAndNoOtherPixel)
{
    SKIP_WITHOUT_GPU();

    with_wall(false, [](EngineHarness &harness) {
        const auto bytes = [&] { return harness.renderer->sceneTargetFootprint().particleBytes; };
        const std::array glow = { blob(glm::vec3(0.0F, 0.0F, 0.5F), { 1.0F, 1.0F, 1.0F }, true) };
        const Picture bare = settled(harness, {});
        EXPECT_EQ(bytes(), 0U);
        EXPECT_NE(settled(harness, glow).rgba, bare.rgba) << "the blob does not show";
        EXPECT_GT(bytes(), 0U);
        harness.settings.renderer.debug_view = Kataglyphis::VulkanRendererInternals::DebugView::BaseColor;
        const Picture view = settled(harness, glow);
        EXPECT_EQ(settled(harness, {}).rgba, view.rgba) << "a debug view shows them";
        harness.settings.renderer.debug_view = Kataglyphis::VulkanRendererInternals::DebugView::Off;
        EXPECT_EQ(settled(harness, {}).rgba, bare.rgba) << "they left something in the picture";
        EXPECT_EQ(bytes(), 0U) << "the buffers outlived the last emitter";
    });
}

// The same frame drawn again moves nobody; time, a restart and a resize do what they do in a fresh start.
TEST(GoldenRender, ParticlesFollowTheirClockAndARestartRepeatsThem)
{
    SKIP_WITHOUT_GPU();

    with_wall(false, [](EngineHarness &harness) {
        namespace vk_internals = Kataglyphis::VulkanRendererInternals;
        auto &particles = harness.settings.particles;
        const std::array sparks = { vk_internals::sparksEmitter(glm::vec3(0.0F, -0.3F, 0.5F), 0.4F) };
        const auto play = [&](int reload_at) {
            for (int step = 0; step < 4; ++step) {
                particles.seconds += 0.13;
                harness.settings.renderer.shader_hot_reload_triggered = step == reload_at;
                harness.render_frame();
            }
            Picture picture;
            picture.rgba = harness.capture_hdr_frame(picture.width, picture.height);
            return picture;
        };
        ASSERT_TRUE(addEmitter(particles, sparks[0]));
        harness.render_frame();
        const Picture first = play(-1);
        Picture held;
        held.rgba = harness.capture_hdr_frame(held.width, held.height);
        EXPECT_EQ(held.rgba, first.rgba) << "a still clock moved them";
        EXPECT_NE(play(-1).rgba, first.rgba) << "time moves nobody";
        // The frame that restarts them takes no time, as the first one did.
        ++particles.restarts;
        harness.render_frame();
        EXPECT_EQ(play(2).rgba, first.rgba) << "a restart, with new shaders on the way, is no fresh start";
        particles.emitters[0].seed += 1U;
        ++particles.restarts;
        harness.render_frame();
        EXPECT_NE(play(-1).rgba, first.rgba) << "another seed draws the same particles";
    });
}

// In dark fog the air takes the same share from a blob's light as from the wall's right behind it.
TEST(GoldenRender, FogDimsAGlowingBlobAsItDimsTheWallBehindIt)
{
    SKIP_WITHOUT_GPU();

    with_wall(false, [](EngineHarness &harness) {
        const Picture clear = settled(harness, {});
        auto &scene_vars = harness.settings.scene;
        scene_vars.fog_enabled = true;
        scene_vars.fog_density = 0.8F;
        scene_vars.fog_height = 0.5F;
        scene_vars.fog_glow = 0.0F;
        const Picture bare = settled(harness, {});
        ParticleEmitter glow = blob(glm::vec3(0.0F, 0.0F, 0.02F), { 1.0F, 1.0F, 1.0F }, true);
        glow.size = { 0.3F, 0.3F };
        const std::uint32_t x = clear.width / 2U;
        const std::uint32_t y = clear.height / 2U;
        const double left = bare.channel(x, y, 1) / clear.channel(x, y, 1);
        ASSERT_LT(left, 0.9) << "there is no fog to speak of";
        const Picture picture = settled(harness, std::array{ glow });
        const double added = picture.channel(x, y, 1) - bare.channel(x, y, 1);
        EXPECT_NEAR(added, left * opacity_at(glow, picture, x, y), 0.01);
    });
}

// The sun's light reaches a lit blob from every side alike: its colour by the irradiance over a sphere.
TEST(GoldenRender, ALitBlobTakesTheSunsLight)
{
    SKIP_WITHOUT_GPU();

    with_wall(false, [](EngineHarness &harness) {
        ParticleEmitter smoke = blob(glm::vec3(0.0F, 0.0F, 0.5F), { 0.5F, 0.5F, 0.5F }, false);
        smoke.lit = true;
        const Picture shaded = settled(harness, std::array{ smoke });
        auto &scene_vars = harness.settings.scene;
        scene_vars.directional_light_radiance = 4.0F * glm::pi<float>();
        const std::array<float, 3> sun = { 1.0F, 0.5F, 0.25F };
        std::ranges::copy(sun, std::begin(scene_vars.directional_light_color));
        const Picture picture = settled(harness, std::array{ smoke });
        const std::uint32_t x = picture.width / 2U;
        const std::uint32_t y = picture.height / 2U;
        for (std::size_t c = 0; c < 3U; ++c) {
            const double gained = picture.channel(x, y, c) - shaded.channel(x, y, c);
            EXPECT_NEAR(gained, 0.5 * static_cast<double>(sun[c]) * opacity_at(smoke, picture, x, y), 0.01) << c;
        }
    });
}

// Every path hands the depth and the picture over, and an emitter that comes or goes replaces the shared buffers.
TEST(GoldenRender, ParticlesAreFreeOfSyncHazards)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride use_scene(EMISSIVE_CARD_MODEL);
    ScopedSyncValidation sync_validation;
    EngineHarness harness;
    harness.useForwardRaster().render_scale = 0.5F;
    // From the first frame: the layer reports one message id ten times, then goes quiet.
    ScopedValidationErrorCounter validation_errors;
    namespace vk_internals = Kataglyphis::VulkanRendererInternals;
    auto &particles = harness.settings.particles;
    const auto run = [&] {
        for (int frame = 0; frame < SETTLE_FRAMES; ++frame) {
            particles.seconds += 0.05;
            harness.render_frame();
        }
    };
    ASSERT_TRUE(addEmitter(particles, vk_internals::sparksEmitter(glm::vec3(0.0F, 4.0F, 15.0F), 1.0F)));
    run();
    ASSERT_TRUE(addEmitter(particles, vk_internals::smokeEmitter(glm::vec3(0.0F, 4.0F, 15.0F), 1.0F)));
    harness.settings.scene.fog_enabled = true;
    harness.settings.scene.clouds_enabled = true;
    harness.settings.renderer.auto_exposure = true;
    for (const Mode &mode : kModes) {
        if ((mode.ray_traced || mode.path_traced) && !harness.renderer->tracesRays()) { continue; }
        pick(harness, mode);
        run();
    }
    particles.count = 0;
    run();
    particles.count = 1;
    harness.settings.renderer.shader_hot_reload_triggered = true;
    run();
    harness.renderer->recreateSwapChain();
    run();
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation_errors.errorCount(), 0)
      << "a barrier of the particles' buffers or picture (ParticleStage.cpp) or of the depth or fog they read is gone";
}
