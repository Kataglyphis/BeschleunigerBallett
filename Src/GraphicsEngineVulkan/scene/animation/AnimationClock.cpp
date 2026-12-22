module;

#include <cstddef>
#include <span>
#include <string>

#include "oxidant_bridge/animation.h"

module kataglyphis.vulkan.animation_clock;

namespace Kataglyphis {

namespace {
    namespace ox = kataglyphis::oxidant::animation;
}// namespace

AnimationSpeedRange animationSpeedRange()
{
    const ox::SpeedRange range = ox::speed_range();
    return AnimationSpeedRange{ .min = range.min, .max = range.max };
}

AnimationClock advancedClock(const AnimationClock &clock, std::span<const AnimationClip> clips, float stepS)
{
    // A scene without the clip has nothing to run through, so its clock waits at the start.
    const float duration = clock.clip < clips.size() ? clips[clock.clip].durationS : 0.0F;
    const ox::Playback next = ox::advanced(
      ox::Playback{ .clip = clock.clip, .playing = clock.playing, .speed = clock.speed, .time_s = clock.timeS },
      stepS,
      duration);
    return AnimationClock{ .clip = next.clip, .playing = next.playing, .speed = next.speed, .timeS = next.time_s };
}

}// namespace Kataglyphis
