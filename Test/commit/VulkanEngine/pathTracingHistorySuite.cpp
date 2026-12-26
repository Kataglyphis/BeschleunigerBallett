#include <gtest/gtest.h>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <optional>

#include "common/SceneUboMarshal.hpp"
#include "renderer/PathTracingHistory.hpp"
#include "scene/atmospheric_effects/clouds/CloudShadowKey.hpp"

using Kataglyphis::VulkanRendererInternals::PathTracingHistoryKey;

namespace {

using Kataglyphis::FogParams;
using Kataglyphis::VulkanRendererInternals::DirectionalLightData;
using Kataglyphis::VulkanRendererInternals::makePathTracingHistoryKey;
using Kataglyphis::VulkanRendererInternals::onlyTheCameraMoved;
using Kataglyphis::VulkanRendererInternals::PathTracingFurnace;
using Kataglyphis::VulkanRendererInternals::PathTracingSky;

// The tangent of the default sun's angular radius.
constexpr float kSunTanRadius = 0.004625F;

// The renderer's own key for `light`, so the tests hold whatever the key keeps of it.
auto key_for(const DirectionalLightData &light,
  float sunTanRadius = kSunTanRadius,
  bool sampleSky = true,
  bool sampleEmitters = true) -> PathTracingHistoryKey
{
    return makePathTracingHistoryKey(glm::mat4(1.0F),
      glm::mat4(1.0F),
      light,
      sunTanRadius,
      4,
      3,
      0.0F,
      0.0F,
      5.0F,
      sampleSky,
      sampleEmitters,
      PathTracingSky{},
      PathTracingFurnace{},
      false,
      FogParams{});
}

auto make_key() -> PathTracingHistoryKey
{
    return key_for(DirectionalLightData{
      .direction = glm::vec4(0.0F, -1.0F, 0.0F, 0.35F), .color = glm::vec4(1.0F, 1.0F, 1.0F, 2.0F) });
}

}// namespace

TEST(PathTracingHistoryUnit, IdenticalKeysCompareEqual)
{
    const PathTracingHistoryKey a = make_key();
    const PathTracingHistoryKey b = make_key();

    EXPECT_TRUE(a == b);
    EXPECT_FALSE(a != b);
}

TEST(PathTracingHistoryUnit, ALightDirectionChangeInvalidatesTheHistory)
{
    const PathTracingHistoryKey a = make_key();
    const PathTracingHistoryKey b = key_for(DirectionalLightData{
      .direction = glm::vec4(1.0F, 0.0F, 0.0F, 0.35F), .color = glm::vec4(1.0F, 1.0F, 1.0F, 2.0F) });

    EXPECT_TRUE(a != b);
}

// Every path draws a point of the sun's disk, so a mean across two sizes holds two penumbrae.
TEST(PathTracingHistoryUnit, ASunSizeChangeInvalidatesTheHistory)
{
    const DirectionalLightData light{ .direction = glm::vec4(0.0F, -1.0F, 0.0F, 0.35F),
        .color = glm::vec4(1.0F, 1.0F, 1.0F, 2.0F) };

    EXPECT_TRUE(key_for(light) == key_for(light));
    EXPECT_TRUE(key_for(light) != key_for(light, 2.0F * kSunTanRadius)) << "the Size slider kept the mean";
}

// Radiance rides in .w, which an rgb-only comparison would drop.
TEST(PathTracingHistoryUnit, ARadianceChangeInvalidatesTheHistory)
{
    const PathTracingHistoryKey a = make_key();
    PathTracingHistoryKey b = make_key();
    b.lightColorAndRadiance.w = a.lightColorAndRadiance.w + 1.0F;

    EXPECT_TRUE(a != b);
}

TEST(PathTracingHistoryUnit, ACameraMoveStillInvalidatesTheHistory)
{
    const PathTracingHistoryKey a = make_key();
    PathTracingHistoryKey b = make_key();
    b.view = glm::translate(glm::mat4(1.0F), glm::vec3(1.0F, 0.0F, 0.0F));

    EXPECT_TRUE(a != b);
}

// Primary rays come from inv_projection, so a FOV change would blend two fields of view.
TEST(PathTracingHistoryUnit, ProjectionChangeInvalidatesTheHistory)
{
    const PathTracingHistoryKey a = make_key();
    PathTracingHistoryKey b = make_key();
    b.projection = glm::perspective(glm::radians(60.0F), 16.0F / 9.0F, 0.1F, 150.0F);

    EXPECT_TRUE(a != b);
}

// A ray that misses sees the photo, the navy or the computed sky, so another one changes what the mean converges to.
TEST(PathTracingHistoryUnit, AnotherSkyInvalidatesTheHistory)
{
    const PathTracingHistoryKey a = make_key();
    PathTracingHistoryKey another_mode = make_key();
    another_mode.sky.mode = a.sky.mode + 1.0F;
    EXPECT_TRUE(a != another_mode);

    // Haze under a set sun changes the computed sky but not the light on the scene, so only the revision tells.
    PathTracingHistoryKey baked_again = make_key();
    baked_again.sky.revision = a.sky.revision + 1U;
    EXPECT_TRUE(a != baked_again);
}

// Rust's settings are its key, so its switches start the mean over too, and both editors show the noise they save.
TEST(PathTracingHistoryUnit, TheLightSwitchesStartTheMeanOver)
{
    const DirectionalLightData light{ .direction = glm::vec4(0.0F, -1.0F, 0.0F, 0.35F),
        .color = glm::vec4(1.0F, 1.0F, 1.0F, 2.0F) };
    const PathTracingHistoryKey drawn = key_for(light, kSunTanRadius, true, true);
    for (const PathTracingHistoryKey &found :
      { key_for(light, kSunTanRadius, false, true), key_for(light, kSunTanRadius, true, false) }) {
        EXPECT_TRUE(drawn != found);
        EXPECT_FALSE(onlyTheCameraMoved(drawn, found));
    }
}

// Every camera ray ends in the fog, so a mean across a change of it would hold the old air.
TEST(PathTracingHistoryUnit, AnotherFogInvalidatesTheHistory)
{
    const PathTracingHistoryKey clear = make_key();
    PathTracingHistoryKey foggy = make_key();
    foggy.fog.air.x = 0.5F;
    EXPECT_TRUE(clear != foggy);
    PathTracingHistoryKey glowing = foggy;
    glowing.fog.sky.w = 0.6F;
    EXPECT_TRUE(foggy != glowing);
}

// The denoiser needs what every sample of the mean saw first, so its switch starts the mean over.
TEST(PathTracingHistoryUnit, TheDenoisersSwitchInvalidatesTheHistory)
{
    PathTracingHistoryKey denoised = make_key();
    denoised.denoise = true;
    EXPECT_TRUE(make_key() != denoised);
}

// A frame's fog holds its camera, whose move alone must not cost the denoiser what the last view found.
TEST(PathTracingHistoryUnit, OnlyAMovedCameraKeepsWhatTheLastViewFound)
{
    PathTracingHistoryKey last = make_key();
    last.fog.air = glm::vec4(0.1F, 0.4F, 0.2F, 0.0F);
    PathTracingHistoryKey now = last;
    now.view = glm::translate(glm::mat4(1.0F), glm::vec3(1.0F, 0.0F, 0.0F));
    now.projection = glm::perspective(glm::radians(60.0F), 16.0F / 9.0F, 0.1F, 150.0F);
    now.fog.air.y = 0.9F;
    now.fog.eye = glm::vec4(1.0F, 2.0F, 3.0F, 0.0F);
    now.fog.axis = glm::vec4(0.0F, 0.0F, -1.0F, 0.0F);
    EXPECT_TRUE(onlyTheCameraMoved(last, now));
    PathTracingHistoryKey denser = now;
    denser.fog.air.x = 0.2F;
    EXPECT_FALSE(onlyTheCameraMoved(last, denser));
    PathTracingHistoryKey darker = now;
    darker.lightColorAndRadiance.w *= 0.5F;
    EXPECT_FALSE(onlyTheCameraMoved(last, darker));
}

// The Ambient slider moves dirLight.direction.w, which scales the sky a path-traced bounce sees, so it restarts the mean.
TEST(PathTracingHistoryUnit, TheAmbientInTheLightsWInvalidatesTheHistory)
{
    const DirectionalLightData dim{ .direction = glm::vec4(0.0F, -1.0F, 0.0F, 0.35F),
        .color = glm::vec4(1.0F, 1.0F, 1.0F, 2.0F) };
    DirectionalLightData bright = dim;
    bright.direction.w = 2.0F;

    EXPECT_TRUE(key_for(dim) != key_for(bright)) << "an Ambient change kept the path-traced mean";
}

// Clamped samples in a mean of free ones would leave it at neither picture.
TEST(PathTracingHistoryUnit, TheFireflyClampInvalidatesTheHistory)
{
    PathTracingHistoryKey clamped = make_key();
    clamped.clampSample = 10.0F;
    EXPECT_TRUE(make_key() != clamped);
}

// Another lens draws another picture; a pinhole draws the same one at every focus.
TEST(PathTracingHistoryUnit, TheLensInvalidatesTheHistory)
{
    PathTracingHistoryKey wide = make_key();
    EXPECT_FLOAT_EQ(wide.focusDistance, 0.0F) << "a pinhole's focus restarts the mean";
    wide.lensRadius = 0.1F;
    EXPECT_TRUE(make_key() != wide);
    PathTracingHistoryKey refocused = wide;
    refocused.focusDistance = 2.0F;
    EXPECT_TRUE(wide != refocused);
}

// The editor's White furnace swaps every surface and the sky, so a mean across the toggle blends two scenes.
TEST(PathTracingHistoryUnit, TheFurnaceAndItsSurfaceInvalidateTheHistory)
{
    const PathTracingHistoryKey off = make_key();
    EXPECT_FALSE(off.furnace.on) << "a key made without the furnace holds it on";
    PathTracingHistoryKey on = make_key();
    on.furnace.on = true;
    EXPECT_TRUE(off != on) << "the White furnace toggle kept the path-traced mean";

    for (const auto edit : { +[](PathTracingFurnace &furnace) { furnace.radiance = 2.0F; },
           +[](PathTracingFurnace &furnace) { furnace.metallic = 1.0F; },
           +[](PathTracingFurnace &furnace) { furnace.roughness = 0.25F; } }) {
        PathTracingHistoryKey changed = on;
        edit(changed.furnace);
        EXPECT_TRUE(on != changed) << "a furnace surface change kept the path-traced mean";
    }
}

namespace {

using Kataglyphis::CloudShadowKey;

// The default clouds under the default sun, as fillSceneUboClouds packs them; each field overrides one setting.
struct CloudInputs
{
    glm::vec3 wind{ 0.0F };
    float density = 0.63F;
    int marchSteps = 8;
    int lightSteps = 3;
    bool powder = true;
};

auto cloud_key(const CloudInputs &inputs) -> CloudShadowKey
{
    Kataglyphis::VulkanRendererInternals::SceneUBO ubo{};
    Kataglyphis::fillSceneUboClouds(ubo,
      glm::vec3(630.0F, 3.15F, 630.0F),
      inputs.density,
      glm::vec3(-0.364F, 367.0F, -18.351F),
      0.493F,
      inputs.marchSteps,
      inputs.lightSteps,
      0.966F,
      0.034F,
      inputs.powder,
      inputs.wind);
    ubo.dirLight.direction = glm::vec4(0.0F, -1.0F, 0.0F, 0.35F);
    return Kataglyphis::makeCloudShadowKey(ubo);
}

auto key_with_clouds(const std::optional<CloudShadowKey> &clouds) -> PathTracingHistoryKey
{
    return makePathTracingHistoryKey(glm::mat4(1.0F),
      glm::mat4(1.0F),
      DirectionalLightData{
        .direction = glm::vec4(0.0F, -1.0F, 0.0F, 0.35F), .color = glm::vec4(1.0F, 1.0F, 1.0F, 2.0F) },
      kSunTanRadius,
      4,
      3,
      0.0F,
      0.0F,
      5.0F,
      true,
      true,
      PathTracingSky{},
      PathTracingFurnace{},
      false,
      FogParams{},
      clouds);
}

}// namespace

// The owner's rule: the mean averages the shadow the wind drifts, and restarts on everything else about it.
TEST(PathTracingHistoryUnit, TheWindKeepsTheMeanAndEveryOtherCloudShadowChangeRestartsIt)
{
    const CloudShadowKey still = cloud_key({});
    const CloudShadowKey drifted = cloud_key({ .wind = glm::vec3(40.0F, 0.0F, 15.0F) });
    ASSERT_TRUE(still != drifted) << "precondition: the wind moves the bake's key";
    EXPECT_TRUE(
      key_with_clouds(Kataglyphis::cloudShadowShape(still)) == key_with_clouds(Kataglyphis::cloudShadowShape(drifted)))
      << "a drifting cloud shadow restarted the path-traced mean";

    EXPECT_TRUE(key_with_clouds(Kataglyphis::cloudShadowShape(still))
                != key_with_clouds(Kataglyphis::cloudShadowShape(cloud_key({ .density = 0.9F }))))
      << "a density change kept the path-traced mean";
    EXPECT_TRUE(key_with_clouds(std::nullopt) != key_with_clouds(Kataglyphis::cloudShadowShape(still)))
      << "switching cloud shadows on kept the path-traced mean";
    EXPECT_TRUE(key_with_clouds(std::nullopt) == make_key()) << "a key without cloud shadows is the default one";
}

// The map rebakes while anything it reads moves, the wind included, and not while all of it holds still.
TEST(CloudShadowKeyUnit, TheMapRebakesExactlyWhenTheCloudsOrTheSunChange)
{
    const CloudShadowKey baked = cloud_key({});
    EXPECT_TRUE(Kataglyphis::needsCloudShadowBake(std::nullopt, baked)) << "the first frame must bake";
    EXPECT_FALSE(Kataglyphis::needsCloudShadowBake(baked, baked)) << "still clouds under a still sun rebaked";
    EXPECT_TRUE(Kataglyphis::needsCloudShadowBake(baked, cloud_key({ .wind = glm::vec3(4.0F, 0.0F, 1.5F) })))
      << "the wind drifted the clouds but the map kept their old shadow";
    CloudShadowKey turned = baked;
    turned.lightDirection = glm::vec3(0.3F, -0.9F, 0.1F);
    EXPECT_TRUE(Kataglyphis::needsCloudShadowBake(baked, turned)) << "the sun turned but the map kept its old shadow";
    EXPECT_TRUE(Kataglyphis::needsCloudShadowBake(baked, cloud_key({ .density = 0.9F })));
}

// The bake sets its own light steps, never reads powder and caps march steps at 16, so none of those rebake or restart.
TEST(CloudShadowKeyUnit, SettingsTheBakeIgnoresNeitherRebakeNorRestartTheMean)
{
    const CloudShadowKey baked = cloud_key({ .marchSteps = 16 });
    for (const CloudInputs &ignored : { CloudInputs{ .marchSteps = 16, .lightSteps = 12 },
           CloudInputs{ .marchSteps = 16, .powder = false },
           CloudInputs{ .marchSteps = 64 },
           CloudInputs{ .marchSteps = 128, .lightSteps = 1, .powder = false } }) {
        const CloudShadowKey changed = cloud_key(ignored);
        EXPECT_FALSE(Kataglyphis::needsCloudShadowBake(baked, changed))
          << "march " << ignored.marchSteps << ", light " << ignored.lightSteps << ", powder " << ignored.powder
          << " rebaked a map the bake would fill alike";
        EXPECT_TRUE(key_with_clouds(Kataglyphis::cloudShadowShape(baked))
                    == key_with_clouds(Kataglyphis::cloudShadowShape(changed)))
          << "a setting the bake ignores restarted the path-traced mean";
    }
    // Below the cap the march's steps set the bake's.
    EXPECT_TRUE(Kataglyphis::needsCloudShadowBake(baked, cloud_key({ .marchSteps = 8 })));
    EXPECT_TRUE(key_with_clouds(Kataglyphis::cloudShadowShape(baked))
                != key_with_clouds(Kataglyphis::cloudShadowShape(cloud_key({ .marchSteps = 8 }))));
}

// A recorded bake reaches the map only with its submit; a dropped frame's bake must be recorded again.
TEST(CloudShadowKeyUnit, OnlyASubmittedBakeCountsAsTheMapsContent)
{
    const CloudShadowKey first = cloud_key({});
    const CloudShadowKey turned = [&first] {
        CloudShadowKey key = first;
        key.lightDirection = glm::vec3(0.3F, -0.9F, 0.1F);
        return key;
    }();
    Kataglyphis::CloudShadowBakes bakes;
    bakes.record(first);
    EXPECT_TRUE(bakes.needed(first)) << "a recorded, unsubmitted bake counted as the map's";
    bakes.submitted();
    EXPECT_FALSE(bakes.needed(first)) << "the submitted bake did not count";

    bakes.record(turned);
    bakes.dropped();
    EXPECT_TRUE(bakes.needed(turned)) << "a dropped frame's bake counted as the map's";
    EXPECT_FALSE(bakes.needed(first)) << "the dropped frame changed what the map holds";
    // A later frame that records no bake must not commit the dropped one.
    bakes.submitted();
    EXPECT_TRUE(bakes.needed(turned)) << "a submit without a bake committed a dropped frame's";

    bakes.record(turned);
    bakes.submitted();
    EXPECT_FALSE(bakes.needed(turned));
    bakes.forget();
    EXPECT_TRUE(bakes.needed(turned)) << "a forgotten map still counted its bake";
}
