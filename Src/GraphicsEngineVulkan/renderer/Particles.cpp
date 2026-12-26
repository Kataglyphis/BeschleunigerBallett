// A plain translation unit: the bridge header stays out of the module interfaces, which include only the plain header.
#include "renderer/Particles.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "oxidant_bridge/particles.h"

namespace Kataglyphis::VulkanRendererInternals {
namespace {

    namespace bridge = kataglyphis::oxidant::particles;

    std::array<float, 16> columns(const glm::mat4 &matrix)
    {
        std::array<float, 16> numbers{};
        std::copy_n(glm::value_ptr(matrix), numbers.size(), numbers.begin());
        return numbers;
    }

    ParticleEmitter fromBridge(const bridge::Emitter &emitter)
    {
        return ParticleEmitter{ .position = emitter.position,
            .radius = emitter.radius,
            .direction = emitter.direction,
            .cone_deg = emitter.cone_deg,
            .rate = emitter.rate,
            .life = emitter.life,
            .life_spread = emitter.life_spread,
            .speed = emitter.speed,
            .speed_spread = emitter.speed_spread,
            .gravity = emitter.gravity,
            .drag = emitter.drag,
            .size = emitter.size,
            .color_start = emitter.color_start,
            .color_end = emitter.color_end,
            .brightness = emitter.brightness,
            .opacity = emitter.opacity,
            .additive = emitter.additive,
            .lit = emitter.lit,
            .softness = emitter.softness,
            .budget = emitter.budget,
            .seed = emitter.seed };
    }

    bridge::Emitter toBridge(const ParticleEmitter &emitter)
    {
        return bridge::Emitter{ .position = emitter.position,
            .radius = emitter.radius,
            .direction = emitter.direction,
            .cone_deg = emitter.cone_deg,
            .rate = emitter.rate,
            .life = emitter.life,
            .life_spread = emitter.life_spread,
            .speed = emitter.speed,
            .speed_spread = emitter.speed_spread,
            .gravity = emitter.gravity,
            .drag = emitter.drag,
            .size = emitter.size,
            .color_start = emitter.color_start,
            .color_end = emitter.color_end,
            .brightness = emitter.brightness,
            .opacity = emitter.opacity,
            .additive = emitter.additive,
            .lit = emitter.lit,
            .softness = emitter.softness,
            .budget = emitter.budget,
            .seed = emitter.seed };
    }

    ParticleRange fromBridge(const bridge::ParticleRange &range) { return { .min = range.min, .max = range.max }; }

    ParticleRanges bridgedRanges()
    {
        const bridge::ParticleRanges ranges = bridge::particle_ranges();
        return ParticleRanges{ .max_emitters = ranges.max_emitters,
            .position = fromBridge(ranges.position),
            .radius = fromBridge(ranges.radius),
            .cone_deg = fromBridge(ranges.cone_deg),
            .rate = fromBridge(ranges.rate),
            .life = fromBridge(ranges.life),
            .life_spread = fromBridge(ranges.life_spread),
            .speed = fromBridge(ranges.speed),
            .speed_spread = fromBridge(ranges.speed_spread),
            .gravity = fromBridge(ranges.gravity),
            .drag = fromBridge(ranges.drag),
            .size = fromBridge(ranges.size),
            .brightness = fromBridge(ranges.brightness),
            .opacity = fromBridge(ranges.opacity),
            .softness = fromBridge(ranges.softness),
            .clock = fromBridge(ranges.clock),
            .min_budget = ranges.min_budget,
            .max_budget = ranges.max_budget };
    }

}// namespace

bool addEmitter(ParticleSettings &settings, const ParticleEmitter &emitter)
{
    if (settings.count >= settings.emitters.size()) { return false; }
    settings.emitters[settings.count++] = emitter;
    return true;
}

void removeEmitter(ParticleSettings &settings, std::size_t index)
{
    if (index >= settings.count) { return; }
    std::copy(settings.emitters.begin() + index + 1,
      settings.emitters.begin() + settings.count,
      settings.emitters.begin() + index);
    --settings.count;
}

void advanceParticles(ParticleSettings &settings, float step_s)
{ settings.seconds += static_cast<double>(bridge::particle_clock_step(settings.playing, settings.speed, step_s)); }

ParticleEmitter sparksEmitter(const glm::vec3 &at, float size)
{ return fromBridge(bridge::particle_sparks({ at.x, at.y, at.z }, size)); }

ParticleEmitter smokeEmitter(const glm::vec3 &at, float size)
{ return fromBridge(bridge::particle_smoke({ at.x, at.y, at.z }, size)); }

float drawnParticleRate(const ParticleEmitter &emitter) { return bridge::particle_drawn_rate(toBridge(emitter)); }

const ParticleRanges &particleRanges()
{
    static const ParticleRanges ranges = bridgedRanges();
    return ranges;
}

std::vector<ParticleSortDispatch> particleSort(std::uint32_t places)
{
    std::vector<ParticleSortDispatch> dispatches;
    for (const bridge::ParticleSort &step : bridge::particle_sort(places)) {
        dispatches.push_back(
          ParticleSortDispatch{ .uniforms = { .half_block = step.half_block, .flip = step.flip, .whole = step.whole },
            .local = step.local,
            .workgroups = step.workgroups });
    }
    return dispatches;
}

std::size_t particleFrameBytes() { return bridge::particle_frame_bytes(); }

struct ParticleClock::Impl
{
    rust::Box<bridge::ParticleClock> clock = bridge::new_particle_clock();
    // ParticleSettings' numbers as of the last kept step, none before the first frame, and as the taken one has them.
    std::optional<double> keptSeconds;
    double takenSeconds = 0.0;
    std::uint32_t restarts = 0;
};

ParticleClock::ParticleClock() : impl(std::make_unique<Impl>()) {}
ParticleClock::ParticleClock(ParticleClock &&) noexcept = default;
ParticleClock &ParticleClock::operator=(ParticleClock &&) noexcept = default;
ParticleClock::~ParticleClock() = default;

ParticleStep ParticleClock::takeStep(const ParticleSettings &settings)
{
    if (settings.restarts != impl->restarts) {
        impl->clock->restart_particles();
        impl->restarts = settings.restarts;
    }
    std::vector<bridge::Emitter> emitters;
    emitters.reserve(settings.count);
    for (const ParticleEmitter &emitter : settings.used()) { emitters.push_back(toBridge(emitter)); }
    if (!impl->keptSeconds.has_value()) { impl->keptSeconds = settings.seconds; }
    impl->takenSeconds = settings.seconds;
    const bridge::ParticleStep step = impl->clock->take_particle_step(
      rust::Slice<const bridge::Emitter>(emitters.data(), emitters.size()), settings.seconds - *impl->keptSeconds);
    return { .slots = step.slots, .places = step.places, .startsOver = step.starts_over };
}

std::vector<std::byte> ParticleClock::frame(const ParticleView &seen) const
{
    static_assert(sizeof(FogParams) == sizeof(bridge::ParticleView::fog));
    const rust::Vec<std::uint8_t> filled = impl->clock->particle_frame(bridge::ParticleView{ .view = columns(seen.view),
      .lens = columns(seen.lens),
      .depth_lens = columns(seen.depthLens),
      .picture = { seen.picture.x, seen.picture.y },
      .depth = { seen.depth.x, seen.depth.y },
      .fog = std::bit_cast<decltype(bridge::ParticleView::fog)>(seen.fog) });
    std::vector<std::byte> bytes(filled.size());
    if (!bytes.empty()) { std::memcpy(bytes.data(), filled.data(), bytes.size()); }
    return bytes;
}

void ParticleClock::keepStep()
{
    impl->clock->keep_particle_step();
    impl->keptSeconds = impl->takenSeconds;
}

void ParticleClock::restart(const ParticleSettings &settings)
{
    impl->clock->restart_particles();
    impl->restarts = settings.restarts;
    impl->keptSeconds = settings.seconds;
    impl->takenSeconds = settings.seconds;
}

}// namespace Kataglyphis::VulkanRendererInternals
