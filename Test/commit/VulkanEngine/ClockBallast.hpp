#pragma once

// A load for the timing sweeps: the driver slows the clock until the card is about half busy, so light frames lie.

#include <cstddef>
#include <cstdint>

#include "renderer/Particles.hpp"

#include "GoldenRenderHarness.hpp"

namespace Kataglyphis::TestSupport::GoldenRender {

// Four full budgets, `ahead` metres before the camera; one of less than 0 is out of sight and only steps and sorts.
inline void fill_with_particles(EngineHarness &harness, float ahead = 0.8F)
{
    using namespace Kataglyphis::VulkanRendererInternals;
    const glm::vec3 place = harness.camera->get_camera_position() + ahead * harness.camera->get_camera_direction();
    auto &particles = harness.settings.particles;
    // Those already born would stay where the last camera left them.
    particles = ParticleSettings{};
    harness.render_frame();
    for (std::size_t index = 0; index < kMaxParticleEmitters; ++index) {
        ParticleEmitter emitter = index % 2U == 0U ? sparksEmitter(place, 2.0F) : smokeEmitter(place, 2.0F);
        emitter.budget = particleRanges().max_budget;
        emitter.rate = particleRanges().rate.max;
        emitter.seed = static_cast<std::uint32_t>(index);
        ASSERT_TRUE(addEmitter(particles, emitter));
    }
    // Long enough for every budget to be full.
    particles.seconds = 60.0;
}

}// namespace Kataglyphis::TestSupport::GoldenRender
