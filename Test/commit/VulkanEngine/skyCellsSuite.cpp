// CPU tests for the cells the path tracer draws the sky by: OxidANT's, behind the bridge, and when they are made; no device.

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "oxidant_bridge/skybox.h"
#include "scene/sky_box/AnalyticSky.hpp"
#include "scene/sky_box/PhotoLight.hpp"
#include "scene/sky_box/SkyBaker.hpp"
#include "scene/sky_box/SkyCells.hpp"

namespace {

using Kataglyphis::kSkyCellsEdge;
using Kataglyphis::kSkyCellsFloats;
using Kataglyphis::PhotoLight;
using Kataglyphis::SkyCells;

constexpr std::uint32_t kFaceSize = 64;

// A dim photo with a window 6 degrees wide in the middle of its +X face.
PhotoLight photo_with_a_window(const std::array<unsigned char, 3> &window)
{
    std::vector<unsigned char> faces(std::size_t{ 6 } * kFaceSize * kFaceSize * 4U, 40);
    for (std::size_t row = 30; row < 34; ++row) {
        for (std::size_t column = 30; column < 34; ++column) {
            for (std::size_t channel = 0; channel < 3; ++channel) {
                faces[((row * kFaceSize + column) * 4U) + channel] = window[channel];
            }
        }
    }
    return PhotoLight(kFaceSize, faces);
}

// How often the path tracer draws a face's cells, relative to an even draw: the third float of each, summed.
float draws_of_face(std::span<const float> cells, std::size_t face)
{
    const std::size_t face_floats = std::size_t{ 4 } * kSkyCellsEdge * kSkyCellsEdge;
    float sum = 0.0F;
    for (std::size_t i = (face * face_floats) + 2U; i < (face + 1U) * face_floats; i += 4U) { sum += cells[i]; }
    return sum;
}

}// namespace

// The engine creates its texture before the first sky, so its size is a constant here.
TEST(SkyCellsUnit, TheCellsHaveTheSizeOxidantMakes)
{
    EXPECT_EQ(kSkyCellsEdge, kataglyphis::oxidant::skybox::sky_cells_edge());

    Kataglyphis::SkyBaker baker;
    EXPECT_TRUE(baker.skyCells().empty()) << "no sky yet";
    baker.follow({ .haze = 1.0F, .towardsSun = { 0.0F, 0.1F, -1.0F }, .light = { 5.0F, 4.0F, 3.0F } });
    const std::vector<float> cells = baker.skyCells();
    ASSERT_EQ(cells.size(), kSkyCellsFloats);
    EXPECT_GT(draws_of_face(cells, 0), 3.0F * draws_of_face(cells, 1))
      << "the glow lies towards +X, as in the baked maps";
}

// The sun is the path tracer's own light, and the rest of a photo counts where it outshines its mean.
TEST(SkyCellsUnit, ABrightWindowHasCellsAndTheSunNone)
{
    // Without blue, so the search takes it for no sun.
    const PhotoLight window = photo_with_a_window({ 255, 200, 0 });
    EXPECT_FALSE(window.sun().has_value());
    const std::vector<float> cells = window.skyCells(glm::vec3(0.0F));
    ASSERT_EQ(cells.size(), kSkyCellsFloats);
    EXPECT_GT(draws_of_face(cells, 0), 0.0F);
    for (std::size_t face = 1; face < 6; ++face) { EXPECT_EQ(draws_of_face(cells, face), 0.0F) << "face " << face; }
    EXPECT_NE(window.skyCells(glm::vec3(0.2F, 0.1F, 0.0F)), cells) << "the sunlit ground joins the photo";

    const PhotoLight sun = photo_with_a_window({ 255, 255, 255 });
    ASSERT_TRUE(sun.sun().has_value());
    EXPECT_GT(sun.sun()->x, 0.99F);
    EXPECT_TRUE(sun.skyCells(glm::vec3(0.0F)).empty()) << "the sun would light twice";
}

// SkyBox gives the analytic sky no cells without asking: an even sky needs none.
TEST(SkyCellsUnit, AnEvenSkyHasNoCells)
{
    const PhotoLight analytic(
      Kataglyphis::kAnalyticSkyFaceSize, Kataglyphis::analyticSkyFaces(Kataglyphis::kAnalyticSkyFaceSize));
    EXPECT_TRUE(analytic.skyCells(glm::vec3(0.0F)).empty());
    EXPECT_FALSE(analytic.sun().has_value());

    const std::vector<unsigned char> too_few(10, 255);
    const PhotoLight broken(kFaceSize, too_few);
    EXPECT_FALSE(broken.sun().has_value());
    EXPECT_TRUE(broken.skyCells(glm::vec3(1.0F)).empty());
    const PhotoLight none;
    EXPECT_FALSE(none.sun().has_value());
    EXPECT_TRUE(none.skyCells(glm::vec3(1.0F)).empty());
}

// Made for another sky only, and uploaded once by a frame that draws from them and was submitted.
TEST(SkyCellsUnit, OnlyAnotherSkysCellsAreMadeAndUploaded)
{
    int made = 0;
    const auto make = [&made] {
        ++made;
        return std::vector<float>(kSkyCellsFloats, static_cast<float>(made));
    };
    SkyCells cells;
    EXPECT_EQ(cells.edge(), 0U);
    EXPECT_FALSE(cells.uploadDue());

    cells.follow({ .computed = true, .revision = 1 }, make);
    EXPECT_EQ(made, 1);
    EXPECT_EQ(cells.edge(), kSkyCellsEdge);
    EXPECT_TRUE(cells.uploadDue());
    cells.follow({ .computed = true, .revision = 1 }, make);
    EXPECT_TRUE(cells.uploadDue()) << "a dropped frame uploaded nothing";
    cells.frameSubmitted();
    EXPECT_FALSE(cells.uploadDue());

    // A raster frame, or one with the switch off, and back: the texture still holds them.
    cells.rest();
    EXPECT_EQ(cells.edge(), 0U);
    cells.follow({ .computed = true, .revision = 1 }, make);
    EXPECT_EQ(made, 1) << "the same sky";
    EXPECT_FALSE(cells.uploadDue());

    cells.follow({ .computed = true, .revision = 2 }, make);
    EXPECT_EQ(made, 2);
    EXPECT_EQ(cells.cells().front(), 2.0F);
    // Submitted without them, as a frame that shows no sky is: they wait for the next that draws.
    cells.rest();
    EXPECT_FALSE(cells.uploadDue());
    cells.frameSubmitted();
    cells.follow({ .computed = true, .revision = 2 }, make);
    EXPECT_TRUE(cells.uploadDue()) << "the texture still holds the sky before";

    cells.follow({ .ground = glm::vec3(0.1F) }, make);
    cells.follow({ .ground = glm::vec3(0.2F) }, make);
    EXPECT_EQ(made, 4) << "the photo, then another light on its ground";
}

TEST(SkyCellsUnit, WithoutCellsThereIsNoTable)
{
    SkyCells cells;
    cells.follow({ .revision = 1 }, [] { return std::vector<float>{}; });
    EXPECT_EQ(cells.edge(), 0U) << "an even sky";
    EXPECT_FALSE(cells.uploadDue());
    cells.follow({ .revision = 2 }, [] { return std::vector<float>(8, 1.0F); });
    EXPECT_EQ(cells.edge(), 0U) << "cells for a table of another size";
    EXPECT_FALSE(cells.uploadDue());
}
