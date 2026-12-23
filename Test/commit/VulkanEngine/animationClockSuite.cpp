// The editor's clock over the bridge: OxidANT steps it, the C++ side only names the clip whose length it wraps at.

#include <gtest/gtest.h>

#include <vector>

import kataglyphis.vulkan.animation_clock;

namespace {

using Kataglyphis::advancedClock;
using Kataglyphis::AnimationClip;
using Kataglyphis::AnimationClock;

const std::vector<AnimationClip> kClips = { { "walk", 2.0F }, { "wave", 0.5F } };

}// namespace

TEST(AnimationClockUnit, APlayingClipRunsAtItsSpeedAndStartsOverPastItsEnd)
{
    AnimationClock clock;
    clock = advancedClock(clock, kClips, 0.25F);
    EXPECT_FLOAT_EQ(clock.timeS, 0.25F);
    clock.speed = 2.0F;
    clock = advancedClock(clock, kClips, 1.0F);
    EXPECT_FLOAT_EQ(clock.timeS, 0.25F) << "2.25 s into a clip of 2 s";
    EXPECT_FLOAT_EQ(clock.speed, 2.0F);
    EXPECT_TRUE(clock.playing);
}

// The length must be the clock's own clip's: another's would wrap it early or let it run past the last key.
TEST(AnimationClockUnit, AClipWrapsAtItsOwnLength)
{
    const AnimationClock wave{ .clip = 1, .playing = true, .speed = 1.0F, .timeS = 0.4F };
    const AnimationClock next = advancedClock(wave, kClips, 0.2F);
    EXPECT_NEAR(next.timeS, 0.1F, 1e-6F);
    EXPECT_EQ(next.clip, 1U);
}

TEST(AnimationClockUnit, APausedClipStandsWhereItIs)
{
    const AnimationClock paused{ .clip = 0, .playing = false, .speed = 1.0F, .timeS = 1.5F };
    const AnimationClock next = advancedClock(paused, kClips, 0.25F);
    EXPECT_FLOAT_EQ(next.timeS, 1.5F);
    EXPECT_FALSE(next.playing);
}

// Before a load, after a still model, and with a clip the file does not have, no frame moves the clock.
TEST(AnimationClockUnit, AClockWithoutItsClipWaitsAtTheStart)
{
    EXPECT_FLOAT_EQ(advancedClock(AnimationClock{}, {}, 0.25F).timeS, 0.0F);
    const AnimationClock past_the_last{ .clip = 7, .playing = true, .speed = 1.0F, .timeS = 0.5F };
    EXPECT_FLOAT_EQ(advancedClock(past_the_last, kClips, 0.25F).timeS, 0.0F);
}
