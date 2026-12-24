#pragma once

#include <cstdint>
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

    // Opens a frame of `width` by `height` pixels; its projection, moved to the frame's sample of every pixel.
    [[nodiscard]] glm::mat4
      begin(const glm::mat4 &view, const glm::mat4 &projection, std::uint32_t width, std::uint32_t height);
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
