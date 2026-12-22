module;

#include <cstddef>
#include <span>
#include <string>

export module kataglyphis.vulkan.animation_clock;

// OxidANT's playback clock through the bridge, whose generated header only this module's .cpp includes.
export namespace Kataglyphis {

/// One of a loaded file's clips, as the editor lists it.
struct AnimationClip
{
    std::string name;
    float durationS = 0.0F;
};

/// Where an animated scene stands. A loaded scene starts at the default: its first clip, playing at its own speed.
struct AnimationClock
{
    /// The clip by its index in the file.
    std::size_t clip = 0;
    bool playing = true;
    /// Clip seconds per second.
    float speed = 1.0F;
    /// Seconds into the clip, its end included.
    float timeS = 0.0F;
};

/// The Speed slider's ends, OxidANT's.
struct AnimationSpeedRange
{
    float min = 0.0F;
    float max = 0.0F;
};

[[nodiscard]] AnimationSpeedRange animationSpeedRange();

/// `clock` after a frame of `stepS` seconds: a playing clip starts over past its end, a paused one stands.
[[nodiscard]] AnimationClock
  advancedClock(const AnimationClock &clock, std::span<const AnimationClip> clips, float stepS);

}// namespace Kataglyphis
