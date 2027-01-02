// Disabled: what the switches whose default waits for a measurement cost on this device, by its own timestamps.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "ClockBallast.hpp"
#include "common/host_device_shared_vars.hpp"

import kataglyphis.vulkan.renderer;

using namespace Kataglyphis::TestSupport::GoldenRender;

namespace {

using Renderer = Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars;
constexpr const char *LANTERNS = "Models/LanternMarket/LanternMarket.glb";
constexpr const char *DINOSAURS = "Models/Dinosaurs/dinosaurs.obj";
constexpr const char *SPONZA = "Models/crytek-sponza/sponza_triag.obj";

// Past GpuPassAverage's window, so each reading is its own setting's.
constexpr int TIMED_FRAMES = static_cast<int>(Kataglyphis::GpuTimingSubsystem::GpuPassAverage::WINDOW) + 8;
// Each setting is read this often, in turn, so a clock that drifts meets them all alike.
constexpr std::size_t ROUNDS = 3;
// A load that stays the same may not change its time by more, or the settings met different clocks.
constexpr double STEADY_CLOCK = 1.05;

bool fetched(const char *model) { return std::filesystem::exists(std::filesystem::path("Resources") / model); }

struct Setting
{
    const char *name;
    std::function<void(EngineHarness &)> apply;
};

double median(std::vector<double> values)
{
    std::ranges::sort(values);
    return values.at(values.size() / 2U);
}

// A line a setting: the frame without the ballast, and the passes named.
void time_settings(EngineHarness &harness,
  const char *scene,
  const std::vector<Setting> &settings,
  std::initializer_list<GpuTimedPass> passes,
  GpuTimedPass ballast_pass = GpuTimedPass::Particles)
{
    using Kataglyphis::VulkanRendererInternals::FrontendShared::GPU_TIMED_PASS_NAMES;
    const auto &timings = harness.feedback.gpuTimings;
    ASSERT_TRUE(timings.supported) << "the device has no timestamps";
    // Negative while a pass has no reading.
    const auto milliseconds = [&timings](std::size_t pass) {
        return static_cast<double>(std::max(timings.pass_ms.at(pass), 0.0F));
    };
    const Renderer before = harness.settings.renderer;
    const auto particles = harness.settings.particles;
    std::vector<std::vector<std::vector<double>>> read(
      settings.size(), std::vector<std::vector<double>>(passes.size() + 1U));
    std::vector<double> ballast;
    std::vector<std::uint64_t> triangles(settings.size());
    for (std::size_t round = 0; round < ROUNDS; ++round) {
        for (std::size_t at = 0; at < settings.size(); ++at) {
            harness.settings.renderer = before;
            harness.settings.particles = particles;
            settings[at].apply(harness);
            if (ballast_pass == GpuTimedPass::Particles) { fill_with_particles(harness); }
            harness.render_frames(WARMUP_FRAMES + TIMED_FRAMES);
            double frame = 0.0;
            for (std::size_t pass = 0; pass < GPU_TIMED_PASS_NAMES.size(); ++pass) {
                // A nested pass is indented, and its parent has its time.
                const bool nested = GPU_TIMED_PASS_NAMES.at(pass)[0] == ' ';
                if (!nested && pass != static_cast<std::size_t>(ballast_pass)) { frame += milliseconds(pass); }
            }
            read[at][0].push_back(frame);
            ballast.push_back(milliseconds(static_cast<std::size_t>(ballast_pass)));
            triangles[at] = harness.feedback.visibility.mesh_triangles;
            std::size_t slot = 1;
            for (const GpuTimedPass pass : passes) {
                read[at][slot++].push_back(milliseconds(static_cast<std::size_t>(pass)));
            }
        }
    }
    harness.settings.renderer = before;
    harness.settings.particles = particles;
    for (std::size_t at = 0; at < settings.size(); ++at) {
        std::string line = std::string("TIMING | ") + scene + " | " + settings[at].name;
        const auto add = [&line](const char *name, const std::vector<double> &values) {
            std::array<char, 96> text{};
            std::ignore = std::snprintf(text.data(),
              text.size(),
              " | %s %.3f (%.3f-%.3f)",
              name,
              median(values),
              *std::ranges::min_element(values),
              *std::ranges::max_element(values));
            line += text.data();
        };
        add("frame", read[at][0]);
        std::size_t slot = 1;
        for (const GpuTimedPass pass : passes) {
            const std::string name = GPU_TIMED_PASS_NAMES.at(static_cast<std::size_t>(pass));
            add(name.substr(name.find_first_not_of(' ')).c_str(), read[at][slot++]);
        }
        GTEST_LOG_(INFO) << line << " | triangles " << triangles[at];
    }
    const auto [least, most] = std::ranges::minmax(ballast);
    GTEST_LOG_(INFO) << "TIMING | " << scene << " | ballast " << median(ballast) << " (" << least << "-" << most << ")";
    EXPECT_GT(least, 0.0) << "the ballast did not draw";
    EXPECT_LE(most, least * STEADY_CLOCK) << "the clock moved, so the rows do not compare";
    ASSERT_FALSE(harness.renderer->hasDeviceLost());
}

void raster(EngineHarness &harness, RasterizationMode path)
{
    harness.settings.renderer.rasterizationMode = path;
    harness.settings.renderer.raytracing = false;
    harness.settings.renderer.pathTracing = false;
}

}// namespace

TEST(GoldenRender, DISABLED_SwitchSweepTimesEachOpenDefaultOnThisDevice)
{
    SKIP_WITHOUT_GPU();

    constexpr auto FORWARD = RasterizationMode::Forward;
    constexpr auto DEFERRED = RasterizationMode::Deferred;
    for (const auto &[name, path] :
      { std::pair{ "Sponza", SPONZA }, std::pair{ "LanternMarket", LANTERNS }, std::pair{ "Dinosaurs", DINOSAURS } }) {
        if (!fetched(path)) {
            GTEST_LOG_(INFO) << name << " is not fetched";
            continue;
        }
        const ScopedModelOverride model(path);
        EngineHarness harness;
        harness.resize_window(1920, 1080);
        harness.settings.scene.shadows_enabled = true;
        harness.settings.renderer.vsync = false;
        // The levels are made by a load that asks for them.
        harness.settings.renderer.lod_enabled = true;
        harness.render_frame();
        harness.scene->beginModelReplaceAsync(path);
        harness.render_frames(WARMUP_FRAMES);
        harness.settings.renderer.lod_enabled = false;
        ASSERT_EQ(harness.scene->getModelCount(), 1U) << name << " did not load";
        ASSERT_GT(harness.feedback.visibility.meshes_drawn, 0U) << name << " is out of sight";

        const auto plain = [](RasterizationMode mode) {
            return [mode](EngineHarness &run) {
                raster(run, mode);
                run.settings.renderer.ssao_strength = 0.0F;
            };
        };
        const auto with = [plain](RasterizationMode mode, const std::function<void(Renderer &)> &change) {
            return [mode, change, plain](EngineHarness &run) {
                plain(mode)(run);
                change(run.settings.renderer);
            };
        };
        const auto ssao = [](Renderer &vars) { vars.ssao_strength = 0.7F; };
        const auto levels = [](Renderer &vars) { vars.lod_enabled = true; };
        const auto culled = [](Renderer &vars) { vars.occlusion_culling_enabled = true; };
        time_settings(harness,
          name,
          { { "forward", plain(FORWARD) },
            { "forward, SSAO 0.7", with(FORWARD, ssao) },
            { "forward, levels of detail", with(FORWARD, levels) },
            { "forward, occlusion culling", with(FORWARD, culled) } },
          { GpuTimedPass::Main, GpuTimedPass::Forward, GpuTimedPass::Ssao });
        std::vector<Setting> deferred = { { "deferred", plain(DEFERRED) },
            { "deferred, SSAO 0.7", with(DEFERRED, ssao) },
            { "deferred, levels of detail", with(DEFERRED, levels) },
            { "deferred, occlusion culling", with(DEFERRED, culled) } };
        if (harness.feedback.offersTracedOcclusion) {
            deferred.push_back(
              { "deferred, traced shadows", with(DEFERRED, [](Renderer &vars) { vars.traced_shadows = true; }) });
            deferred.push_back({ "deferred, traced shadows and AO", with(DEFERRED, [](Renderer &vars) {
                                    vars.traced_shadows = true;
                                    vars.traced_ao = true;
                                    vars.ssao_strength = 0.7F;
                                }) });
        }
        time_settings(harness,
          name,
          deferred,
          { GpuTimedPass::GBuffer,
            GpuTimedPass::DeferredLighting,
            GpuTimedPass::ShadowCascades,
            GpuTimedPass::Ssao,
            GpuTimedPass::TracedOcclusion });
        // From afar, where the levels set in.
        const glm::vec3 near = harness.camera->get_camera_position();
        const float away = 30.0F + 3.0F * glm::length(near);
        harness.camera->set_far_plane(10.0F * away);
        harness.camera->set_camera_position(near - away * harness.camera->get_camera_direction());
        const std::string far_scene = std::string(name) + " from afar";
        time_settings(harness,
          far_scene.c_str(),
          { { "deferred", plain(DEFERRED) }, { "deferred, levels of detail", with(DEFERRED, levels) } },
          { GpuTimedPass::GBuffer });
        with(DEFERRED, levels)(harness);
        harness.render_frames(WARMUP_FRAMES);
        const std::uint64_t coarse = harness.feedback.visibility.mesh_triangles;
        plain(DEFERRED)(harness);
        harness.settings.renderer.lod_enabled = false;
        harness.render_frames(WARMUP_FRAMES);
        EXPECT_LT(coarse, harness.feedback.visibility.mesh_triangles) << name << ": no level set in";
    }
}

// By hardware rays where the device has them, then by the compute BVH.
TEST(GoldenRender, DISABLED_TracedSweepTimesBothTraversalsAndTheLampDraws)
{
    SKIP_WITHOUT_GPU();

    if (!fetched(LANTERNS)) { GTEST_SKIP() << "LanternMarket is not fetched"; }
    for (const char *compute : { "", "1" }) {
        const ScopedEnvVar traversal("KATAGLYPHIS_FORCE_COMPUTE_BVH", compute);
        const ScopedModelOverride model(LANTERNS);
        EngineHarness harness;
        ASSERT_TRUE(harness.renderer->tracesRays()) << "nothing walks the scene";
        ASSERT_EQ(harness.scene->getModelCount(), 1U) << "the scene did not load";
        harness.resize_window(1920, 1080);
        harness.settings.renderer.vsync = false;
        harness.settings.renderer.pathTracingSamplesPerPixel = 2;
        harness.settings.renderer.pathTracingMaxBounces = 4;
        harness.render_frames(WARMUP_FRAMES);
        const auto traced = [](bool lamps) {
            return [lamps](EngineHarness &run) {
                run.settings.renderer.pathTracing = true;
                run.settings.renderer.pathTracingSampleEmitters = lamps;
            };
        };
        const std::string scene = std::string("LanternMarket, ")
                                  + (harness.renderer->supportsHardwareRaytracing() ? "hardware" : "compute BVH");
        time_settings(harness,
          scene.c_str(),
          { { "ray traced", [](EngineHarness &run) { run.settings.renderer.raytracing = true; } },
            { "path traced, lamps by chance", traced(false) },
            { "path traced, lamps drawn", traced(true) } },
          { GpuTimedPass::RayTrace, GpuTimedPass::PathTrace });
        const auto particles = [traced](float ahead) {
            return [traced, ahead](EngineHarness &run) {
                traced(false)(run);
                fill_with_particles(run, ahead);
            };
        };
        time_settings(harness,
          scene.c_str(),
          { { "particles out of sight", particles(-50.0F) },
            { "particles at 8 m", particles(8.0F) },
            { "particles at 4 m", particles(4.0F) },
            { "particles at 0.8 m", particles(0.8F) } },
          { GpuTimedPass::Particles },
          GpuTimedPass::PathTrace);
    }
}
