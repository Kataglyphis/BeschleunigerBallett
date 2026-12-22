// The engine composes its lens from Rust's parts with its own aspect; the product must be Rust's whole lens, Y up there.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "common/SceneUboMarshal.hpp"
#include "common/Shot.hpp"
#include "oxidant_bridge/frame_math.h"

namespace {

namespace px = kataglyphis::oxidant::frame_math;

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();

glm::mat4 toGlm(const px::Matrix4 &matrix)
{
    glm::mat4 out(0.0F);
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            out[column][row] = matrix.columns[static_cast<std::size_t>(column * 4 + row)];
        }
    }
    return out;
}

// Vulkan's clip Y points down, WebGPU's up: the one difference between the two renderers' matrices.
const glm::mat4 kFlipY =
  glm::mat4(glm::vec4(1, 0, 0, 0), glm::vec4(0, -1, 0, 0), glm::vec4(0, 0, 1, 0), glm::vec4(0, 0, 0, 1));

// glm and glam round tan and the products differently in the last bits, nothing more.
void expectNear(const glm::mat4 &cpp, const glm::mat4 &rust, const std::string &what)
{
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            const float tolerance = 1e-5F * std::max(1.0F, std::abs(rust[column][row]));
            EXPECT_NEAR(cpp[column][row], rust[column][row], tolerance)
              << what << ": column " << column << ", row " << row;
        }
    }
}

// What the Rust renderer hands its lens: width over height in floats, infinite or NaN for a zero height.
float frameAspect(std::uint32_t width, std::uint32_t height)
{
    if (height > 0) { return static_cast<float>(width) / static_cast<float>(height); }
    return width > 0 ? kInf : kNaN;
}

struct RectCase
{
    std::string name;
    px::ViewportRect rect;
};

std::vector<RectCase> rectCases()
{
    return {
        { "the whole frame", { 0.0F, 0.0F, 1.0F, 1.0F } },
        { "the editor's docked rect", { 0.155F, 0.04F, 0.79F, 0.77F } },
        { "edges past the frame", { -0.5F, 0.2F, 1.5F, 0.9F } },
        { "NaN edges", { kNaN, 0.1F, 0.9F, kNaN } },
        { "a collapsed rect", { 0.5F, 0.5F, 0.52F, 0.9F } },
        { "an inverted rect", { 0.8F, 0.1F, 0.2F, 0.9F } },
    };
}

}// namespace

TEST(RendererParity, LensMatchesOxidantsWithRowOneNegated)
{
    struct Frame
    {
        std::uint32_t width;
        std::uint32_t height;
    };
    constexpr float kNear = 0.1F;
    for (const float fov : { 20.0F, 45.0F, 110.0F }) {
        // An empty frame (a minimized window) has aspect 1 in both renderers, whichever side is zero.
        for (const Frame frame : { Frame{ 1600, 900 },
               Frame{ 1920, 1080 },
               Frame{ 900, 1600 },
               Frame{ 1600, 0 },
               Frame{ 0, 768 },
               Frame{ 0, 0 } }) {
            for (const float far : { 150.0F, 4000.0F }) {
                for (const RectCase &input : rectCases()) {
                    const Kataglyphis::ViewportFraction rect =
                      Kataglyphis::sanitizeViewportFraction(input.rect.x0, input.rect.y0, input.rect.x1, input.rect.y1);
                    // VulkanRenderer::updateUniforms' projection, step for step.
                    const glm::mat4 cpp =
                      Kataglyphis::makeViewportRemap(rect)
                      * Kataglyphis::makeVulkanProjection(
                        fov, Kataglyphis::viewportAspectRatio(frame.width, frame.height, rect), kNear, far);
                    const px::Lens lens{ .fov_y_deg = fov,
                        .frame_aspect = frameAspect(frame.width, frame.height),
                        .near_plane = kNear,
                        .far_plane = far,
                        .viewport = input.rect };
                    expectNear(cpp,
                      kFlipY * toGlm(px::lens_projection(lens)),
                      input.name + ", fov " + std::to_string(fov) + ", " + std::to_string(frame.width) + "x"
                        + std::to_string(frame.height) + ", far " + std::to_string(far));
                }
            }
        }
    }
}

// F12's picture is the Rust viewer's: its size, and a mean where the screen shows one.
TEST(RendererParity, TheShotIsOxidants)
{
    const Kataglyphis::Shot raster = Kataglyphis::shotOf(false, 0, 8);
    EXPECT_EQ(raster.width, 1920U);
    EXPECT_EQ(raster.height, 1080U);
    EXPECT_EQ(raster.frames, 1U);
    EXPECT_GT(Kataglyphis::shotOf(true, 0, 8).frames, 1U) << "one jittered frame is jagged";
    EXPECT_EQ(Kataglyphis::shotOf(false, 40, 8).frames, 5U) << "as many samples as the screen's path-traced mean";
}
