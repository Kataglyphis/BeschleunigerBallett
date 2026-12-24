// A plain translation unit: the bridge header stays out of the module interfaces, which include only the plain header.
#include "renderer/DenoiseView.hpp"

#include <algorithm>
#include <array>

#include <glm/gtc/type_ptr.hpp>

#include "oxidant_bridge/denoise.h"

namespace Kataglyphis::VulkanRendererInternals {

namespace {
    namespace ox = kataglyphis::oxidant::denoise;
}// namespace

struct DenoiseView::Bridged
{ rust::Box<ox::DenoiseView> view = ox::new_denoise_view(); };

std::uint32_t denoisePasses() { return ox::denoise_passes(); }

std::uint32_t denoisePictures() { return ox::denoise_pictures(); }

DenoiseView::DenoiseView() : bridged(std::make_unique<Bridged>()) {}
DenoiseView::~DenoiseView() = default;
DenoiseView::DenoiseView(DenoiseView &&) noexcept = default;
DenoiseView &DenoiseView::operator=(DenoiseView &&) noexcept = default;

void DenoiseView::start(const glm::mat4 &viewProjection, bool onlyTheCamera, std::uint64_t samples)
{
    std::array<float, 16> columns{};
    std::copy_n(glm::value_ptr(viewProjection), columns.size(), columns.begin());
    bridged->view->start(columns, onlyTheCamera, samples);
}

std::uint32_t DenoiseView::stream() const { return bridged->view->stream(); }

std::uint32_t DenoiseView::written() const { return bridged->view->written(); }

DenoiseUniforms DenoiseView::uniforms(const glm::uvec2 &size, std::uint64_t samples, std::uint32_t pass) const
{
    const ox::DenoiseFrame frame = bridged->view->pass_frame(size.x, size.y, samples, pass);
    return DenoiseUniforms{
        .size = glm::make_vec4(frame.size.data()),
        .clip_to_world = glm::make_mat4(frame.clip_to_world.data()),
        .last_world_to_clip = glm::make_mat4(frame.last_world_to_clip.data()),
        .last_clip_to_world = glm::make_mat4(frame.last_clip_to_world.data()),
        .last = glm::make_vec4(frame.last.data()),
    };
}

}// namespace Kataglyphis::VulkanRendererInternals
