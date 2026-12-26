// OxidANT bakes the grid; its own tests hold what the cells see. Here: what crosses the bridge.
#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <optional>
#include <thread>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "RepoFiles.hpp"
#include "scene/sky_box/SkyVisibility.hpp"

import kataglyphis.vulkan.gltf_loader;

using Kataglyphis::TestSupport::oxidantGltfFixture;

namespace {

std::optional<Kataglyphis::BakedSkyVisibility> finish(Kataglyphis::SkyVisibilityBake &bake)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    while (std::chrono::steady_clock::now() < deadline) {
        if (std::optional<Kataglyphis::BakedSkyVisibility> baked = bake.poll(); baked.has_value()) { return baked; }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return std::nullopt;
}

}// namespace

TEST(SkyVisibilityUnit, AParsedModelBakesItsGridOnceAndPlacesItWithTheModel)
{
    Kataglyphis::GltfLoader loader;
    EXPECT_EQ(loader.getSkyOccluders(), nullptr) << "nothing parsed yet";
    ASSERT_TRUE(loader.parseCpu(oxidantGltfFixture("cube_on_plane.gltf"))) << loader.getParseError();
    ASSERT_NE(loader.getSkyOccluders(), nullptr);

    Kataglyphis::SkyVisibilityBake bake(*loader.getSkyOccluders());
    const std::array<glm::vec4, 4> none{};
    EXPECT_EQ(bake.gridRows(glm::mat4(1.0F)), none) << "no grid before the bake is done";
    const std::optional<Kataglyphis::BakedSkyVisibility> baked = finish(bake);
    ASSERT_TRUE(baked.has_value()) << "the bake did not end";
    ASSERT_GT(baked->width, 1U);
    EXPECT_EQ(baked->texels.size(), std::size_t{ 4 } * baked->width * baked->height * baked->depth);
    EXPECT_FALSE(bake.poll().has_value()) << "the grid is handed over once";
    // A renderer on another device takes the same grid without a second bake.
    bake.handOverAgain();
    const std::optional<Kataglyphis::BakedSkyVisibility> again = bake.poll();
    ASSERT_TRUE(again.has_value()) << "the grid was gone after its first renderer";
    EXPECT_EQ(again->texels, baked->texels);
    EXPECT_FALSE(bake.poll().has_value()) << "and once more only";

    // The grid's middle is the model's, wherever the model stands.
    const glm::mat4 root = glm::translate(glm::mat4(1.0F), glm::vec3(3.0F, -2.0F, 7.0F));
    const std::array<glm::vec4, 4> still = bake.gridRows(glm::mat4(1.0F));
    const std::array<glm::vec4, 4> moved = bake.gridRows(root);
    EXPECT_GT(still[3].w, 0.0F) << "a cell's edge";
    const glm::vec4 place(0.25F, 0.5F, -0.25F, 1.0F);
    for (std::size_t axis = 0; axis < 3; ++axis) {
        EXPECT_NEAR(glm::dot(moved[axis], root * place), glm::dot(still[axis], place), 1e-4F) << axis;
    }
}
