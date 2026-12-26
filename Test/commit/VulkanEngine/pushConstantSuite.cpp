// Mirrored in common/push_constants.slang; the host range is self-consistent, so drift raises no validation error.

#include <gtest/gtest.h>

#include <cstddef>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "renderer/pushConstants/PushConstantPathTracing.hpp"
#include "renderer/pushConstants/PushConstantPost.hpp"
#include "renderer/pushConstants/PushConstantRasterizer.hpp"
#include "renderer/pushConstants/PushConstantRayTracing.hpp"
#include "shared/scene/ObjMaterial.hpp"

namespace {
using Kataglyphis::VulkanRendererInternals::PushConstantPathTracing;
using Kataglyphis::VulkanRendererInternals::PushConstantPost;
using Kataglyphis::VulkanRendererInternals::PushConstantRasterizer;
using Kataglyphis::VulkanRendererInternals::PushConstantRaytracing;
using Kataglyphis::VulkanRendererInternals::PushConstantRaytracingBvh;
}// namespace

TEST(PushConstantRasterizerUnit, ModelMatrixComesFirstAtOffsetZero)
{
    // A field inserted before model would shift every draw's transform.
    EXPECT_EQ(offsetof(PushConstantRasterizer, model), 0U);
    EXPECT_EQ(sizeof(glm::mat4), 64U);
}

TEST(PushConstantRasterizerUnit, ObjectIndexFollowsTheMatrixAndIsCovered)
{
    // model (64 bytes), then objectIndex: the shader derives the normal transform from model.
    EXPECT_EQ(offsetof(PushConstantRasterizer, objectIndex), 64U);
    // The places' address is eight bytes wide, so it starts at a multiple of eight.
    EXPECT_EQ(offsetof(PushConstantRasterizer, instanced), 68U);
    EXPECT_EQ(offsetof(PushConstantRasterizer, instances), 72U);
    EXPECT_EQ(offsetof(PushConstantRasterizer, draws), 80U);
    EXPECT_EQ(offsetof(PushConstantRasterizer, firstTriangle), 88U);
    // The matrix's alignment rounds it up from 92.
    EXPECT_EQ(sizeof(PushConstantRasterizer), 96U);
}

TEST(PushConstantRasterizerUnit, FitsTheGuaranteedPushConstantBudget)
{
    // Vulkan guarantees only 128 bytes; more works on desktop GPUs and fails on minimal ones.
    EXPECT_LE(sizeof(PushConstantRasterizer), 128U);
}

TEST(PushConstantRasterizerUnit, CarriesTheValuesItIsGiven)
{
    PushConstantRasterizer push{};
    push.model = glm::scale(glm::mat4(1.0F), glm::vec3(3.0F));
    push.objectIndex = 7U;

    EXPECT_EQ(push.objectIndex, 7U);
    EXPECT_EQ(push.instanced, 0U) << "a mesh is drawn once unless a draw names its places";
    EXPECT_EQ(push.firstTriangle, 0U) << "a mesh is drawn whole unless a draw names a level of detail";
    EXPECT_FLOAT_EQ(push.model[0][0], 3.0F);
    EXPECT_NE(push.model, glm::mat4(1.0F));
}

// Mirrored in path_tracing/path_tracing.slang; a reordered field desyncs the two silently.
TEST(PushConstantPathTracingUnit, MatchesTheSlangTwinLayout)
{
    EXPECT_EQ(offsetof(PushConstantPathTracing, clearColor), 0U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, width), 16U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, height), 20U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, tile_x), 24U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, tile_y), 28U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, tile_width), 32U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, tile_height), 36U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, first_sample), 40U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, samples), 44U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, accumulated), 48U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, max_bounces), 52U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, furnace_metallic), 56U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, furnace_roughness), 60U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, keeps_depth), 64U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, sky_mode), 68U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, skybox_yaw), 72U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, clamp_sample), 76U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, lens_radius), 80U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, focus_distance), 84U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, denoise), 88U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, sky_table_edge), 92U);
    EXPECT_EQ(offsetof(PushConstantPathTracing, emitter_places), 96U);
    EXPECT_GE(sizeof(PushConstantPathTracing), 100U);
    EXPECT_LE(sizeof(PushConstantPathTracing), 128U);
}

// Mirrored in post/post.slang.
TEST(PushConstantPostUnit, MatchesTheSlangTwinLayout)
{
    EXPECT_EQ(offsetof(PushConstantPost, clouds_enabled), 0U);
    EXPECT_EQ(offsetof(PushConstantPost, bloom_strength), 4U);
    EXPECT_EQ(offsetof(PushConstantPost, scene_scaled), 8U);
    EXPECT_EQ(offsetof(PushConstantPost, tonemapper), 12U);
    EXPECT_EQ(offsetof(PushConstantPost, dither), 16U);
    EXPECT_EQ(offsetof(PushConstantPost, table_size), 20U);
    EXPECT_EQ(offsetof(PushConstantPost, table_strength), 24U);
    EXPECT_EQ(offsetof(PushConstantPost, peak), 28U);
    EXPECT_EQ(sizeof(PushConstantPost), 32U);
}

// Mirrored in raytracing/rt_types.slang.
TEST(PushConstantRaytracingUnit, MatchesTheSlangTwinLayout)
{
    EXPECT_EQ(offsetof(PushConstantRaytracing, clear_color), 0U);
    EXPECT_EQ(offsetof(PushConstantRaytracing, sky_mode), 16U);
    EXPECT_EQ(offsetof(PushConstantRaytracing, skybox_yaw), 20U);
    EXPECT_EQ(offsetof(PushConstantRaytracingBvh, sky_mode), 24U);
    EXPECT_EQ(offsetof(PushConstantRaytracingBvh, skybox_yaw), 28U);
}

// A failure is a real C++/Slang layout finding against common/scene_types.slang; never adjust the numbers.
TEST(ObjMaterialLayoutUnit, MatchesTheSlangTwinScalarLayout)
{
    EXPECT_EQ(offsetof(ObjMaterial, diffuse), 0U);
    EXPECT_EQ(offsetof(ObjMaterial, emission), 12U);
    EXPECT_EQ(offsetof(ObjMaterial, shininess), 24U);
    EXPECT_EQ(offsetof(ObjMaterial, dissolve), 28U);
    EXPECT_EQ(offsetof(ObjMaterial, textureID), 32U);
    EXPECT_EQ(offsetof(ObjMaterial, alphaCutoff), 36U);
    EXPECT_EQ(offsetof(ObjMaterial, uv_transform_row0), 40U);
    EXPECT_EQ(offsetof(ObjMaterial, uv_transform_row1), 52U);
    EXPECT_EQ(offsetof(ObjMaterial, metallic), 64U);
    EXPECT_EQ(offsetof(ObjMaterial, roughness), 68U);
    EXPECT_EQ(offsetof(ObjMaterial, emissiveTextureID), 72U);
    EXPECT_EQ(offsetof(ObjMaterial, normalTextureID), 76U);
    EXPECT_EQ(offsetof(ObjMaterial, normalScale), 80U);
    EXPECT_EQ(offsetof(ObjMaterial, metallicRoughnessTextureID), 84U);
    EXPECT_EQ(offsetof(ObjMaterial, normal_uv_transform_row0), 88U);
    EXPECT_EQ(offsetof(ObjMaterial, normal_uv_transform_row1), 100U);
    EXPECT_EQ(offsetof(ObjMaterial, metallic_roughness_uv_transform_row0), 112U);
    EXPECT_EQ(offsetof(ObjMaterial, metallic_roughness_uv_transform_row1), 124U);
    EXPECT_EQ(offsetof(ObjMaterial, emissive_uv_transform_row0), 136U);
    EXPECT_EQ(offsetof(ObjMaterial, emissive_uv_transform_row1), 148U);
    EXPECT_EQ(offsetof(ObjMaterial, unlit), 160U);
    EXPECT_EQ(offsetof(ObjMaterial, alphaTextureID), 164U);
    EXPECT_EQ(offsetof(ObjMaterial, uv1SlotMask), 168U);
    EXPECT_EQ(offsetof(ObjMaterial, alphaMode), 172U);
    EXPECT_EQ(offsetof(ObjMaterial, occlusionTextureID), 176U);
    EXPECT_EQ(offsetof(ObjMaterial, occlusionStrength), 180U);
    EXPECT_EQ(offsetof(ObjMaterial, occlusion_uv_transform_row0), 184U);
    EXPECT_EQ(offsetof(ObjMaterial, occlusion_uv_transform_row1), 196U);
    EXPECT_EQ(offsetof(ObjMaterial, dielectric), 208U);
    EXPECT_EQ(offsetof(ObjMaterial, lobes), 224U);
    EXPECT_EQ(offsetof(ObjMaterial, sheen), 240U);
    EXPECT_EQ(offsetof(ObjMaterial, glass), 256U);
    EXPECT_EQ(offsetof(ObjMaterial, absorption), 272U);
    EXPECT_EQ(offsetof(ObjMaterial, film), 288U);
    EXPECT_EQ(sizeof(ObjMaterial), 304U);
}

// ObjMaterial is an aggregate, so only the member initializers carry its documented sentinels.
TEST(ObjMaterialLayoutUnit, ValueInitializedMaterialCarriesTheDocumentedSentinels)
{
    const ObjMaterial m{};

    EXPECT_EQ(m.diffuse, glm::vec3(0.7F));
    EXPECT_EQ(m.emission, glm::vec3(0.0F));
    EXPECT_FLOAT_EQ(m.shininess, 0.0F);
    EXPECT_FLOAT_EQ(m.dissolve, 1.0F);
    EXPECT_EQ(m.textureID, -1);
    EXPECT_FLOAT_EQ(m.alphaCutoff, -1.0F);
    EXPECT_EQ(m.uv_transform_row0, glm::vec3(1.0F, 0.0F, 0.0F));
    EXPECT_EQ(m.uv_transform_row1, glm::vec3(0.0F, 1.0F, 0.0F));
    EXPECT_FLOAT_EQ(m.metallic, 0.0F);
    EXPECT_FLOAT_EQ(m.roughness, -1.0F);
    EXPECT_EQ(m.emissiveTextureID, -1);
    EXPECT_EQ(m.normalTextureID, -1);
    EXPECT_FLOAT_EQ(m.normalScale, 1.0F);
    EXPECT_EQ(m.metallicRoughnessTextureID, -1);
    EXPECT_EQ(m.normal_uv_transform_row0, glm::vec3(1.0F, 0.0F, 0.0F));
    EXPECT_EQ(m.normal_uv_transform_row1, glm::vec3(0.0F, 1.0F, 0.0F));
    EXPECT_EQ(m.metallic_roughness_uv_transform_row0, glm::vec3(1.0F, 0.0F, 0.0F));
    EXPECT_EQ(m.metallic_roughness_uv_transform_row1, glm::vec3(0.0F, 1.0F, 0.0F));
    EXPECT_EQ(m.emissive_uv_transform_row0, glm::vec3(1.0F, 0.0F, 0.0F));
    EXPECT_EQ(m.emissive_uv_transform_row1, glm::vec3(0.0F, 1.0F, 0.0F));
    EXPECT_EQ(m.unlit, 0);
    EXPECT_EQ(m.alphaTextureID, -1);
    EXPECT_EQ(m.alphaMode, ALPHA_OPAQUE);
    EXPECT_EQ(m.occlusionTextureID, -1);
    EXPECT_FLOAT_EQ(m.occlusionStrength, 1.0F);
    EXPECT_EQ(m.occlusion_uv_transform_row0, glm::vec3(1.0F, 0.0F, 0.0F));
    EXPECT_EQ(m.occlusion_uv_transform_row1, glm::vec3(0.0F, 1.0F, 0.0F));
    EXPECT_EQ(m.dielectric, glm::vec4(0.04F, 0.04F, 0.04F, 1.0F));
    EXPECT_EQ(m.lobes, glm::vec4(0.0F));
    EXPECT_EQ(m.sheen, glm::vec4(0.0F));
    EXPECT_EQ(m.glass, glm::vec4(0.0F, 1.5F, 0.0F, 0.0F));
    EXPECT_EQ(m.absorption, glm::vec4(0.0F));
    EXPECT_EQ(m.film, glm::vec4(0.0F));
}
