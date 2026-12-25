// Slang lays SceneUBO out std140 but glm's vec4 is unaligned, so the host must pad; never adjust the numbers.

#include <gtest/gtest.h>

#include <cstddef>
#include <glm/glm.hpp>

#include "renderer/SceneUBO.hpp"

namespace {
using Kataglyphis::VulkanRendererInternals::SceneUBO;
}// namespace

TEST(SceneUboLayoutUnit, MatchesTheCompiledStd140Block)
{
    EXPECT_EQ(offsetof(SceneUBO, dirLight), 0U);
    EXPECT_EQ(offsetof(SceneUBO, dirLight.direction), 0U);
    EXPECT_EQ(offsetof(SceneUBO, dirLight.color), 16U);
    EXPECT_EQ(offsetof(SceneUBO, pcfRadius), 32U);
    EXPECT_EQ(offsetof(SceneUBO, cascadedShadowIntensity), 36U);
    EXPECT_EQ(offsetof(SceneUBO, numCascades), 40U);
    EXPECT_EQ(offsetof(SceneUBO, punctualShadowCount), 44U);
    EXPECT_EQ(offsetof(SceneUBO, cascadeSplits), 48U);
    EXPECT_EQ(offsetof(SceneUBO, cascadeBiasScales), 64U);
    EXPECT_EQ(offsetof(SceneUBO, cascadeLightSpaceMatrices), 80U);
    EXPECT_EQ(offsetof(SceneUBO, view_dir), 272U);
    EXPECT_EQ(offsetof(SceneUBO, cam_pos), 288U);
    EXPECT_EQ(offsetof(SceneUBO, cloudLightMarch), 304U);
    EXPECT_EQ(offsetof(SceneUBO, cloudMeshScale), 320U);
    EXPECT_EQ(offsetof(SceneUBO, cloudMeshOffset), 336U);
    EXPECT_EQ(offsetof(SceneUBO, cloudParameters), 352U);
    EXPECT_EQ(sizeof(glm::mat4) * CASCADE_COUNT, 192U);
    EXPECT_EQ(offsetof(SceneUBO, cloudAmbientTop), 368U);
    EXPECT_EQ(offsetof(SceneUBO, cloudAmbientBottom), 384U);
    EXPECT_EQ(offsetof(SceneUBO, iblParams), 400U);
    EXPECT_EQ(offsetof(SceneUBO, screenOcclusion), 416U);
    EXPECT_EQ(offsetof(SceneUBO, lightTiles), 432U);
    EXPECT_EQ(offsetof(SceneUBO, cloudShadow), 448U);
    EXPECT_EQ(offsetof(SceneUBO, sunDisk), 464U);
    EXPECT_EQ(offsetof(SceneUBO, skyGround), 480U);
    EXPECT_EQ(offsetof(SceneUBO, fog), 496U);
    EXPECT_EQ(offsetof(SceneUBO, skyVisibility), 704U);
    EXPECT_EQ(offsetof(SceneUBO, debugView), 768U);
    EXPECT_EQ(sizeof(SceneUBO), 784U);
}
