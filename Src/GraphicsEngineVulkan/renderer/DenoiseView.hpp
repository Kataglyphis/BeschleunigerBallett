#pragma once

#include <cstdint>
#include <memory>

#include <glm/glm.hpp>

#include "renderer/DenoiseUniforms.hpp"

namespace Kataglyphis::VulkanRendererInternals {

// How many passes a denoised frame takes: the join with the last view, then the filter's.
[[nodiscard]] std::uint32_t denoisePasses();
// How many pictures of four floats a pixel the path tracer hands the denoiser.
[[nodiscard]] std::uint32_t denoisePictures();

// render_core::denoise through the bridge: what each pass reads, and which view's light a young mean may join.
class DenoiseView
{
  public:
    DenoiseView();
    ~DenoiseView();
    DenoiseView(const DenoiseView &) = delete;
    DenoiseView &operator=(const DenoiseView &) = delete;
    DenoiseView(DenoiseView &&) noexcept;
    DenoiseView &operator=(DenoiseView &&) noexcept;

    // A mean starts over; what the last one found in its `samples` goes on when nothing but the camera changed.
    void start(const glm::mat4 &viewProjection, bool onlyTheCamera, std::uint64_t samples);
    // What the path tracer is told: one more than the number its first sample draws from, never 0.
    [[nodiscard]] std::uint32_t stream() const;
    // Which of the two pictures of a view this mean's frames write; they read the other.
    [[nodiscard]] std::uint32_t written() const;
    [[nodiscard]] DenoiseUniforms uniforms(const glm::uvec2 &size, std::uint64_t samples, std::uint32_t pass) const;

  private:
    struct Bridged;
    std::unique_ptr<Bridged> bridged;
};

}// namespace Kataglyphis::VulkanRendererInternals
