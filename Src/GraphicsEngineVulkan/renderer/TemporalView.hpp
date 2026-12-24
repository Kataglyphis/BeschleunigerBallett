#pragma once

#include <memory>

#include <glm/glm.hpp>

#include "renderer/TemporalUniforms.hpp"

namespace Kataglyphis::VulkanRendererInternals {

// What resolves an open frame, and where the last resolved one looked, without its jitter.
struct TemporalResolve
{
    TemporalUniforms uniforms;
    glm::mat4 lastViewProjection;
};

// The pixels of the scene each frame draws, and of the picture whose frames they make up, at least as many.
struct TemporalSizes
{
    glm::uvec2 scene{ 1U };
    glm::uvec2 picture{ 1U };
};

// The level bias of the scene's textures, which keeps them as fine as the picture shows them.
[[nodiscard]] float temporalMipBias(const TemporalSizes &sizes);

// render_core::temporal through the bridge: where a frame samples its pixels and how many frames their mean may span.
class TemporalView
{
  public:
    TemporalView();
    ~TemporalView();
    TemporalView(const TemporalView &) = delete;
    TemporalView &operator=(const TemporalView &) = delete;
    TemporalView(TemporalView &&) noexcept;
    TemporalView &operator=(TemporalView &&) noexcept;

    // Opens a frame; its projection, moved to the frame's sample of every pixel of the scene.
    [[nodiscard]] glm::mat4 begin(const glm::mat4 &view, const glm::mat4 &projection, const TemporalSizes &sizes);
    // What resolves the open frame; `unchanged` when nothing it draws changed since the last one but, perhaps, its camera.
    [[nodiscard]] TemporalResolve resolve(bool unchanged);
    // The next frame stands alone.
    void restart();
    // The frame is not resolved, so it draws its own projection.
    void skip();

  private:
    struct Bridged;
    std::unique_ptr<Bridged> bridged;
};

}// namespace Kataglyphis::VulkanRendererInternals
