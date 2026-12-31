// OxidANT's particles through the bridge: the editor's emitters and ranges, and the clock the drawn frames keep.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <vector>

#include <glm/glm.hpp>

#include "renderer/Particles.hpp"

namespace {

using namespace Kataglyphis::VulkanRendererInternals;

ParticleSettings with(const ParticleEmitter &emitter)
{
    ParticleSettings settings;
    addEmitter(settings, emitter);
    return settings;
}

ParticleEmitter steady(std::uint32_t budget)
{
    ParticleEmitter emitter;
    emitter.rate = 10.0F;
    emitter.budget = budget;
    return emitter;
}

}// namespace

TEST(ParticleUnit, TheScenesPlacesAndRangesAreOxidants)
{
    const ParticleRanges &ranges = particleRanges();
    EXPECT_EQ(ranges.max_emitters, kMaxParticleEmitters);
    EXPECT_LT(ranges.min_budget, ranges.max_budget);
    for (const ParticleRange range : { ranges.position,
           ranges.radius,
           ranges.cone_deg,
           ranges.rate,
           ranges.life,
           ranges.life_spread,
           ranges.speed,
           ranges.speed_spread,
           ranges.gravity,
           ranges.drag,
           ranges.size,
           ranges.brightness,
           ranges.opacity,
           ranges.softness,
           ranges.clock }) {
        EXPECT_LT(range.min, range.max);
    }
    EXPECT_EQ(ranges.cone_deg.max, 180.0F);
    EXPECT_TRUE(ranges.gravity.min < 0.0F) << "smoke rises";
}

TEST(ParticleUnit, ThePresetsStandWhereAskedAndDifferAsFireAndSmokeDo)
{
    const glm::vec3 at(1.0F, 2.0F, 3.0F);
    const ParticleEmitter sparks = sparksEmitter(at, 2.0F);
    const ParticleEmitter smoke = smokeEmitter(at, 2.0F);
    for (const ParticleEmitter &emitter : { sparks, smoke }) {
        EXPECT_EQ(emitter.position, (std::array{ 1.0F, 2.0F, 3.0F }));
        EXPECT_GT(emitter.budget, 0U);
    }
    EXPECT_TRUE(sparks.additive && !sparks.lit && sparks.gravity > 0.0F);
    EXPECT_TRUE(!smoke.additive && smoke.lit && smoke.size[1] > smoke.size[0]);
    EXPECT_GT(sparksEmitter(at, 4.0F).speed, sparks.speed) << "a larger fountain needs more speed";
    ParticleEmitter crowded = smoke;
    crowded.rate = 1000.0F;
    crowded.life = 2.0F;
    crowded.life_spread = 0.5F;
    crowded.budget = 300;
    EXPECT_FLOAT_EQ(drawnParticleRate(crowded), 100.0F);
}

TEST(ParticleUnit, EmittersFillTheirPlacesAndCloseUpWhenOneGoes)
{
    ParticleSettings settings;
    for (std::uint32_t seed = 0; seed < kMaxParticleEmitters; ++seed) {
        ParticleEmitter emitter;
        emitter.seed = seed;
        EXPECT_TRUE(addEmitter(settings, emitter));
    }
    EXPECT_FALSE(addEmitter(settings, ParticleEmitter{})) << "one more than the buffers have room for";
    removeEmitter(settings, 1);
    removeEmitter(settings, 7);
    ASSERT_EQ(settings.used().size(), kMaxParticleEmitters - 1U);
    EXPECT_EQ(settings.used()[0].seed, 0U);
    EXPECT_EQ(settings.used()[1].seed, 2U);
    EXPECT_EQ(settings.used()[2].seed, 3U);
}

TEST(ParticleUnit, TheClockFollowsTheSwitchAndTheSpeed)
{
    ParticleSettings settings;
    advanceParticles(settings, 0.5F);
    EXPECT_DOUBLE_EQ(settings.seconds, 0.5);
    settings.speed = 2.0F;
    advanceParticles(settings, 0.5F);
    EXPECT_DOUBLE_EQ(settings.seconds, 1.5);
    settings.playing = false;
    advanceParticles(settings, 0.5F);
    EXPECT_DOUBLE_EQ(settings.seconds, 1.5) << "a held clock went on";
}

// What a frame's uniforms say of a step, whatever they mean: equal bytes are the same births at the same time.
TEST(ParticleUnit, ADroppedFramesStepIsTakenAgainAndAKeptOneIsNot)
{
    ParticleSettings settings = with(steady(100));
    settings.seconds = 40.0;
    ParticleClock clock;
    const ParticleView seen{};
    EXPECT_TRUE(clock.frame(seen).empty()) << "uniforms before any step";
    EXPECT_TRUE(clock.takeStep(settings).startsOver);
    const std::vector<std::byte> nobody = clock.frame(seen);
    EXPECT_EQ(nobody.size(), particleFrameBytes());
    clock.keepStep();

    settings.seconds = 41.0;
    const ParticleStep step = clock.takeStep(settings);
    EXPECT_FALSE(step.startsOver);
    const std::vector<std::byte> second = clock.frame(seen);
    EXPECT_NE(second, nobody);
    EXPECT_FALSE(clock.takeStep(settings).startsOver);
    EXPECT_EQ(clock.frame(seen), second) << "a dropped frame lost its births";
    clock.keepStep();
    EXPECT_FALSE(clock.takeStep(settings).startsOver);
    EXPECT_NE(clock.frame(seen), second) << "the same births came twice";

    // The clock of a new device counts from where the program's stands, not from its start.
    ParticleClock fresh;
    EXPECT_TRUE(fresh.takeStep(settings).startsOver);
    EXPECT_EQ(fresh.frame(seen), nobody);
}

TEST(ParticleUnit, ARestartAndAnotherLayoutStartOver)
{
    ParticleSettings settings = with(steady(100));
    ParticleClock clock;
    std::ignore = clock.takeStep(settings);
    clock.keepStep();
    EXPECT_FALSE(clock.takeStep(settings).startsOver);
    ++settings.restarts;
    EXPECT_TRUE(clock.takeStep(settings).startsOver);
    clock.keepStep();
    EXPECT_FALSE(clock.takeStep(settings).startsOver);
    settings.emitters[0].budget = 300;
    const ParticleStep larger = clock.takeStep(settings);
    EXPECT_TRUE(larger.startsOver);
    EXPECT_EQ(larger.slots, 300U);
    EXPECT_GE(larger.places, larger.slots);
    clock.restart(settings);
    EXPECT_TRUE(clock.takeStep(settings).startsOver);
}

// The dispatches put keys in ascending order, as the kernels compare them: a sort step of `half_block` or a whole group.
TEST(ParticleUnit, TheSortTouchesEveryPlace)
{
    constexpr std::uint32_t kPlaces = 4096;
    const std::vector<ParticleSortDispatch> sort = particleSort(kPlaces);
    ASSERT_FALSE(sort.empty());
    EXPECT_TRUE(std::ranges::any_of(sort, [](const ParticleSortDispatch &step) { return step.local; }));
    EXPECT_TRUE(std::ranges::any_of(sort, [](const ParticleSortDispatch &step) { return !step.local; }));
    EXPECT_TRUE(std::ranges::all_of(sort, [](const ParticleSortDispatch &step) { return step.workgroups > 0U; }));
    EXPECT_GT(particleSort(2U * kPlaces).size(), sort.size());
}
