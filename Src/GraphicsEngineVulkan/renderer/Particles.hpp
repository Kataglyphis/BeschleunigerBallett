#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "common/Fog.hpp"

namespace Kataglyphis::VulkanRendererInternals {

// OxidANT's MAX_EMITTERS; ParticleUnit holds the two together.
inline constexpr std::size_t kMaxParticleEmitters = 4;

// What the editor's Step moves paused particles on by, OxidANT's.
inline constexpr double kParticleStepSeconds = 1.0 / 60.0;

// One source of particles, render_core::particles' Emitter field for field; lengths are in scene units.
struct ParticleEmitter
{
    std::array<float, 3> position{};
    float radius = 0.0F;
    std::array<float, 3> direction{ 0.0F, 1.0F, 0.0F };
    float cone_deg = 0.0F;
    float rate = 0.0F;
    float life = 1.0F;
    float life_spread = 0.0F;
    float speed = 0.0F;
    float speed_spread = 0.0F;
    float gravity = 0.0F;
    float drag = 0.0F;
    // At birth and at the end, as the colours and opacities.
    std::array<float, 2> size{ 0.1F, 0.1F };
    std::array<float, 3> color_start{ 1.0F, 1.0F, 1.0F };
    std::array<float, 3> color_end{ 1.0F, 1.0F, 1.0F };
    float brightness = 1.0F;
    std::array<float, 2> opacity{ 1.0F, 1.0F };
    // It adds its light; else it covers what is behind.
    bool additive = false;
    bool lit = false;
    float softness = 0.0F;
    std::uint32_t budget = 16;
    std::uint32_t seed = 0;

    friend bool operator==(const ParticleEmitter &, const ParticleEmitter &) = default;
};

// The scene's emitters and their clock; a scene that lands takes them away, and no preference keeps them.
struct ParticleSettings
{
    // The first `count` are the scene's.
    std::array<ParticleEmitter, kMaxParticleEmitters> emitters{};
    std::uint32_t count = 0;
    // Off holds every particle where it is.
    bool playing = true;
    // Particle seconds per second.
    float speed = 1.0F;
    // The particle time so far, which the app moves on; what came since the last drawn frame is the next one's step.
    double seconds = 0.0;
    // Another number lets everybody go and begins with the first birth again.
    std::uint32_t restarts = 0;

    [[nodiscard]] std::span<const ParticleEmitter> used() const { return std::span(emitters).first(count); }
};

// False without a place for another one.
bool addEmitter(ParticleSettings &settings, const ParticleEmitter &emitter);
void removeEmitter(ParticleSettings &settings, std::size_t index);
// `step_s` seconds later, by the switch and the speed.
void advanceParticles(ParticleSettings &settings, float step_s);

// Glowing sparks that spray about `size` high and fall, and grey smoke that rises and widens.
[[nodiscard]] ParticleEmitter sparksEmitter(const glm::vec3 &at, float size);
[[nodiscard]] ParticleEmitter smokeEmitter(const glm::vec3 &at, float size);
// Births a second: the set rate, or what the budget has room for.
[[nodiscard]] float drawnParticleRate(const ParticleEmitter &emitter);

// Both ends included.
struct ParticleRange
{
    float min = 0.0F;
    float max = 0.0F;
};

// The PARTICLES controls' ends, OxidANT's.
struct ParticleRanges
{
    std::uint32_t max_emitters = 0;
    ParticleRange position{};
    ParticleRange radius{};
    ParticleRange cone_deg{};
    ParticleRange rate{};
    ParticleRange life{};
    ParticleRange life_spread{};
    ParticleRange speed{};
    ParticleRange speed_spread{};
    ParticleRange gravity{};
    ParticleRange drag{};
    ParticleRange size{};
    ParticleRange brightness{};
    ParticleRange opacity{};
    ParticleRange softness{};
    ParticleRange clock{};
    std::uint32_t min_budget = 0;
    std::uint32_t max_budget = 0;
};
[[nodiscard]] const ParticleRanges &particleRanges();

// How a frame sees its particles; both lenses are Vulkan's.
struct ParticleView
{
    glm::mat4 view{ 1.0F };
    // Without temporal anti-aliasing's jitter, which the picture has none of.
    glm::mat4 lens{ 1.0F };
    // What the scene's depth was drawn with.
    glm::mat4 depthLens{ 1.0F };
    glm::uvec2 picture{ 1U };
    glm::uvec2 depth{ 1U };
    FogParams fog{};
};

// What a step's buffers and dispatches are sized by.
struct ParticleStep
{
    std::uint32_t slots = 0;
    std::uint32_t places = 0;
    // The slots hold nobody of these emitters yet and must be zeroed.
    bool startsOver = false;
};

// simulate.slang's SortStep, and who runs it.
struct ParticleSortUniforms
{
    std::uint32_t half_block = 0;
    std::uint32_t flip = 0;
    std::uint32_t whole = 0;
    std::uint32_t pad = 0;
};
struct ParticleSortDispatch
{
    ParticleSortUniforms uniforms{};
    // The kernel that works in a workgroup's memory runs it.
    bool local = false;
    std::uint32_t workgroups = 0;
};
[[nodiscard]] std::vector<ParticleSortDispatch> particleSort(std::uint32_t places);

// The bytes of particle_frame.slang's ParticleFrame, which OxidANT fills.
[[nodiscard]] std::size_t particleFrameBytes();

// The births and the time of the drawn frames, OxidANT's.
class ParticleClock
{
  public:
    ParticleClock();
    ParticleClock(const ParticleClock &) = delete;
    ParticleClock &operator=(const ParticleClock &) = delete;
    ParticleClock(ParticleClock &&) noexcept;
    ParticleClock &operator=(ParticleClock &&) noexcept;
    ~ParticleClock();

    // The time since the last kept step as one step; a frame that is dropped takes the same one again.
    [[nodiscard]] ParticleStep takeStep(const ParticleSettings &settings);
    // The taken step's uniforms; empty before the first.
    [[nodiscard]] std::vector<std::byte> frame(const ParticleView &seen) const;
    // The taken step was drawn.
    void keepStep();
    // Everybody is gone, and time counts from `settings`' on.
    void restart(const ParticleSettings &settings);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

}// namespace Kataglyphis::VulkanRendererInternals
