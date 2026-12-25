#pragma once

#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace Kataglyphis::VulkanRendererInternals {

// OxidANT's LineSet, one bit a switch; RustBridgeUnit holds the two together.
enum class DebugLineSet : std::uint8_t { Boxes = 1, LightRanges = 2, ShadowCascades = 4, CullingFrustum = 8 };

[[nodiscard]] constexpr bool hasLines(std::uint8_t sets, DebugLineSet set)
{ return (sets & static_cast<std::uint8_t>(set)) != 0; }

// `sets` with the lines of `set` on or off.
[[nodiscard]] constexpr std::uint8_t withLines(std::uint8_t sets, DebugLineSet set, bool on)
{
    const auto bit = static_cast<std::uint8_t>(set);
    return static_cast<std::uint8_t>(on ? sets | bit : sets & ~bit);
}

// A switch as the Renderer tab lists it: its label and its hover text.
struct DebugLineRow
{
    DebugLineSet set = DebugLineSet::Boxes;
    std::string label;
    std::string hint;
};

// Every switch in the Rust editor's order.
[[nodiscard]] const std::vector<DebugLineRow> &debugLineRows();

// An end of a line as debug_lines.slang takes it: its place in clip space, and its colour as light.
struct DebugLineEnd
{
    glm::vec4 clip{ 0.0F };
    glm::vec4 light{ 0.0F };
};

// A box's lower and upper corner; the wrong way round it is none.
using DebugBox = std::array<glm::vec3, 2>;

// Where one frame's lines lie; what no switch asks for may stay empty.
struct DebugLineFrame
{
    std::uint8_t sets = 0;
    // World to the clip space the scene is drawn in.
    glm::mat4 viewProjection{ 1.0F };
    // What HeldCullingView gave for this frame.
    glm::mat4 culling{ 1.0F };
    // The picture's exposure, which the colours take back.
    float exposureEv = 0.0F;
    DebugBox sceneBox{ glm::vec3(1.0F), glm::vec3(-1.0F) };
    std::span<const DebugBox> meshBoxes{};
    // Four rows a light, as the light buffer holds them.
    std::span<const glm::vec4> lightRows{};
    // World to each shadow map's clip space, the finest first.
    std::span<const glm::mat4> cascades{};
};

// Two ends a line.
[[nodiscard]] std::vector<DebugLineEnd> debugLineEnds(const DebugLineFrame &frame);

// The view that culls: the camera's, held from when the culling frustum's switch goes on until it goes off.
class HeldCullingView
{
  public:
    HeldCullingView();
    HeldCullingView(const HeldCullingView &) = delete;
    HeldCullingView &operator=(const HeldCullingView &) = delete;
    HeldCullingView(HeldCullingView &&) noexcept;
    HeldCullingView &operator=(HeldCullingView &&) noexcept;
    ~HeldCullingView();

    [[nodiscard]] glm::mat4 ofFrame(std::uint8_t sets, const glm::mat4 &camera);
    // Takes the camera's view anew with the next frame, as for another scene.
    void forgetScene();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

}// namespace Kataglyphis::VulkanRendererInternals
