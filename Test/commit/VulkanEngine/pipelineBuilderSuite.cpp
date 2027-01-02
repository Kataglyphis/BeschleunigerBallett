// buildState() assembles everything build() sets without a device; each *CallSite test re-creates a real caller.

#include <gtest/gtest.h>

#include <vulkan/vulkan.hpp>

#include "common/SceneDepth.hpp"

import kataglyphis.vulkan.pipeline_builder;

using Kataglyphis::GraphicsPipelineState;
using Kataglyphis::linkGraphicsPipelineCreateInfo;
using Kataglyphis::PipelineBuilder;

namespace {

constexpr vk::Format kColor = vk::Format::eR16G16B16A16Sfloat;
constexpr vk::Format kDepth = vk::Format::eD32Sfloat;

TEST(PipelineBuilderUnit, DefaultStateMatchesTheDocumentedDefaults)
{
    const GraphicsPipelineState state = PipelineBuilder().buildState();

    EXPECT_EQ(state.input_assembly.topology, vk::PrimitiveTopology::eTriangleList);
    EXPECT_EQ(state.input_assembly.primitiveRestartEnable, VK_FALSE);

    EXPECT_EQ(state.viewport_state_create_info.viewportCount, 1U);
    EXPECT_EQ(state.viewport_state_create_info.scissorCount, 1U);
    EXPECT_EQ(state.viewport_state_create_info.pViewports, nullptr);
    EXPECT_EQ(state.viewport_state_create_info.pScissors, nullptr);

    ASSERT_EQ(state.dynamic_states.size(), 2U);
    EXPECT_EQ(state.dynamic_states[0], vk::DynamicState::eViewport);
    EXPECT_EQ(state.dynamic_states[1], vk::DynamicState::eScissor);

    EXPECT_EQ(state.rasterizer_create_info.polygonMode, vk::PolygonMode::eFill);
    EXPECT_FLOAT_EQ(state.rasterizer_create_info.lineWidth, 1.0F);
    EXPECT_EQ(state.rasterizer_create_info.cullMode, vk::CullModeFlagBits::eBack);
    EXPECT_EQ(state.rasterizer_create_info.frontFace, vk::FrontFace::eCounterClockwise);
    EXPECT_EQ(state.rasterizer_create_info.depthClampEnable, VK_FALSE);

    EXPECT_EQ(state.multisample_create_info.rasterizationSamples, vk::SampleCountFlagBits::e1);

    EXPECT_EQ(state.depth_stencil_create_info.depthTestEnable, VK_TRUE);
    EXPECT_EQ(state.depth_stencil_create_info.depthWriteEnable, VK_TRUE);
    EXPECT_EQ(state.depth_stencil_create_info.depthCompareOp, vk::CompareOp::eLess);

    // No default attachment: a pipeline without setRenderingFormats renders into nothing.
    EXPECT_TRUE(state.color_states.empty());
    EXPECT_FALSE(state.use_color_blend_state);
    EXPECT_EQ(state.rendering_create_info.colorAttachmentCount, 0U);
    EXPECT_EQ(state.rendering_create_info.pColorAttachmentFormats, nullptr);
    EXPECT_EQ(state.rendering_create_info.depthAttachmentFormat, vk::Format::eUndefined);
    EXPECT_EQ(state.rendering_create_info.stencilAttachmentFormat, vk::Format::eUndefined);
    EXPECT_EQ(state.rendering_create_info.viewMask, 0U);
}

TEST(PipelineBuilderUnit, SampleCountReachesTheMultisampleState)
{
    const GraphicsPipelineState state = PipelineBuilder()
                                          .setSampleCount(vk::SampleCountFlagBits::e4)
                                          .setRenderingFormats({ kColor }, kDepth)
                                          .buildState();
    EXPECT_EQ(state.multisample_create_info.rasterizationSamples, vk::SampleCountFlagBits::e4);
    // One shade a pixel and no coverage from alpha, as the Rust renderer's pipelines.
    EXPECT_EQ(state.multisample_create_info.sampleShadingEnable, VK_FALSE);
    EXPECT_EQ(state.multisample_create_info.alphaToCoverageEnable, VK_FALSE);
}

TEST(PipelineBuilderUnit, DynamicCullingAppendsCullModeAndFrontFace)
{
    const GraphicsPipelineState enabled = PipelineBuilder().setDynamicCulling(true).buildState();
    ASSERT_EQ(enabled.dynamic_states.size(), 4U);
    EXPECT_EQ(enabled.dynamic_states[2], vk::DynamicState::eCullMode);
    EXPECT_EQ(enabled.dynamic_states[3], vk::DynamicState::eFrontFace);

    const GraphicsPipelineState disabled = PipelineBuilder().setDynamicCulling(false).buildState();
    EXPECT_EQ(disabled.dynamic_states.size(), 2U);
}

// Asked for by name only: a pipeline that lets the bias float without anyone setting it is undefined behaviour.
TEST(PipelineBuilderUnit, DynamicDepthBiasAppendsTheBiasAndItsSwitch)
{
    const GraphicsPipelineState enabled = PipelineBuilder().setDynamicDepthBias(true).buildState();
    ASSERT_EQ(enabled.dynamic_states.size(), 4U);
    EXPECT_EQ(enabled.dynamic_states[2], vk::DynamicState::eDepthBiasEnable);
    EXPECT_EQ(enabled.dynamic_states[3], vk::DynamicState::eDepthBias);
    EXPECT_EQ(enabled.rasterizer_create_info.depthBiasEnable, VK_FALSE);

    const GraphicsPipelineState both = PipelineBuilder().setDynamicCulling(true).setDynamicDepthBias(true).buildState();
    EXPECT_EQ(both.dynamic_states.size(), 6U);
}

// The wireframe's edges: lines over the drawn faces, from both sides, that never write the depth they test.
TEST(PipelineBuilderUnit, MatchesWireframePassCallSite)
{
    const GraphicsPipelineState state = PipelineBuilder()
                                          .setTopology(vk::PrimitiveTopology::eLineList)
                                          .setCullMode(vk::CullModeFlagBits::eNone)
                                          .setDepthCompareOp(Kataglyphis::kNearerOrLevel)
                                          .setDepthWrite(false)
                                          .setRenderingFormats({ kColor }, kDepth)
                                          .buildState();
    EXPECT_EQ(state.input_assembly.topology, vk::PrimitiveTopology::eLineList);
    EXPECT_EQ(state.rasterizer_create_info.cullMode, vk::CullModeFlagBits::eNone);
    EXPECT_EQ(state.depth_stencil_create_info.depthCompareOp, vk::CompareOp::eGreaterOrEqual);
    EXPECT_EQ(state.depth_stencil_create_info.depthTestEnable, VK_TRUE);
    EXPECT_EQ(state.depth_stencil_create_info.depthWriteEnable, VK_FALSE);
    EXPECT_EQ(state.dynamic_states.size(), 2U);
}

// The debug lines behind the scene: a sample the whole ones do not take, laid over what hides them.
TEST(PipelineBuilderUnit, MatchesDebugLinePassCallSite)
{
    const GraphicsPipelineState state = PipelineBuilder()
                                          .setTopology(vk::PrimitiveTopology::eLineList)
                                          .setCullMode(vk::CullModeFlagBits::eNone)
                                          .setDepthCompareOp(vk::CompareOp::eLess)
                                          .setDepthWrite(false)
                                          .setAlphaBlending(true)
                                          .setCoverageAccumulation(true)
                                          .setSampleCount(vk::SampleCountFlagBits::e4)
                                          .setRenderingFormats({ kColor }, kDepth)
                                          .buildState();
    EXPECT_EQ(state.input_assembly.topology, vk::PrimitiveTopology::eLineList);
    EXPECT_EQ(state.depth_stencil_create_info.depthCompareOp, vk::CompareOp::eLess);
    EXPECT_EQ(state.depth_stencil_create_info.depthWriteEnable, VK_FALSE);
    EXPECT_EQ(state.multisample_create_info.rasterizationSamples, vk::SampleCountFlagBits::e4);
    ASSERT_EQ(state.color_states.size(), 1U);
    EXPECT_EQ(state.color_states[0].blendEnable, VK_TRUE);
    // The opaque pixel under a faint line stays opaque.
    EXPECT_EQ(state.color_states[0].dstAlphaBlendFactor, vk::BlendFactor::eOneMinusSrcAlpha);
}

TEST(PipelineBuilderUnit, AlphaBlendingUsesTheStandardFactors)
{
    const GraphicsPipelineState blending =
      PipelineBuilder().setRenderingFormats({ kColor }).setAlphaBlending(true).buildState();
    ASSERT_EQ(blending.color_states.size(), 1U);
    const vk::PipelineColorBlendAttachmentState &attachment = blending.color_states[0];
    EXPECT_EQ(attachment.blendEnable, VK_TRUE);
    EXPECT_EQ(attachment.srcColorBlendFactor, vk::BlendFactor::eSrcAlpha);
    EXPECT_EQ(attachment.dstColorBlendFactor, vk::BlendFactor::eOneMinusSrcAlpha);
    EXPECT_EQ(attachment.colorBlendOp, vk::BlendOp::eAdd);
    EXPECT_EQ(attachment.srcAlphaBlendFactor, vk::BlendFactor::eOne);
    EXPECT_EQ(attachment.dstAlphaBlendFactor, vk::BlendFactor::eZero);
    EXPECT_EQ(attachment.alphaBlendOp, vk::BlendOp::eAdd);

    const GraphicsPipelineState no_blending = PipelineBuilder().setRenderingFormats({ kColor }).buildState();
    ASSERT_EQ(no_blending.color_states.size(), 1U);
    EXPECT_EQ(no_blending.color_states[0].blendEnable, VK_FALSE);
}

TEST(PipelineBuilderUnit, EachColorFormatGetsOneBlendState)
{
    const GraphicsPipelineState state = PipelineBuilder().setRenderingFormats({ kColor, kColor, kColor }).buildState();
    ASSERT_EQ(state.color_states.size(), 3U);
    EXPECT_EQ(state.color_blending.attachmentCount, 3U);
    EXPECT_TRUE(state.use_color_blend_state);
    for (const vk::PipelineColorBlendAttachmentState &attachment : state.color_states) {
        EXPECT_EQ(attachment.blendEnable, VK_FALSE);
    }
}

TEST(PipelineBuilderUnit, RenderingFormatsReachThePipelineRenderingCreateInfo)
{
    const GraphicsPipelineState state =
      PipelineBuilder().setRenderingFormats({ kColor, vk::Format::eR8G8B8A8Srgb }, kDepth).buildState();

    ASSERT_EQ(state.rendering_create_info.colorAttachmentCount, 2U);
    ASSERT_NE(state.rendering_create_info.pColorAttachmentFormats, nullptr);
    EXPECT_EQ(state.rendering_create_info.pColorAttachmentFormats[0], kColor);
    EXPECT_EQ(state.rendering_create_info.pColorAttachmentFormats[1], vk::Format::eR8G8B8A8Srgb);
    // The formats point into the state itself, so moving it keeps them valid.
    EXPECT_EQ(state.rendering_create_info.pColorAttachmentFormats, state.color_formats.data());
    EXPECT_EQ(state.rendering_create_info.depthAttachmentFormat, kDepth);
    EXPECT_EQ(state.rendering_create_info.stencilAttachmentFormat, vk::Format::eUndefined);
}

TEST(PipelineBuilderUnit, LinkChainsTheRenderingInfoInsteadOfARenderPass)
{
    const GraphicsPipelineState state = PipelineBuilder().setRenderingFormats({ kColor }, kDepth).buildState();
    const vk::GraphicsPipelineCreateInfo info = linkGraphicsPipelineCreateInfo(state, {}, vk::PipelineLayout(nullptr));

    EXPECT_EQ(info.pNext, &state.rendering_create_info);
    EXPECT_EQ(info.renderPass, vk::RenderPass(nullptr));
    EXPECT_EQ(info.subpass, 0U);
    EXPECT_EQ(info.pColorBlendState, &state.color_blending);
    EXPECT_EQ(info.pDepthStencilState, &state.depth_stencil_create_info);
}

TEST(PipelineBuilderUnit, DepthOnlyPipelineHasNoColorBlendState)
{
    const GraphicsPipelineState state = PipelineBuilder().setRenderingFormats({}, kDepth).buildState();
    const vk::GraphicsPipelineCreateInfo info = linkGraphicsPipelineCreateInfo(state, {}, vk::PipelineLayout(nullptr));
    EXPECT_FALSE(state.use_color_blend_state);
    EXPECT_EQ(info.pColorBlendState, nullptr);
    EXPECT_EQ(state.rendering_create_info.colorAttachmentCount, 0U);
}

TEST(PipelineBuilderUnit, EmptyVertexInputCarriesNullPointers)
{
    const GraphicsPipelineState state = PipelineBuilder().setVertexInput({}, {}).buildState();
    EXPECT_EQ(state.vertex_input_create_info.vertexBindingDescriptionCount, 0U);
    EXPECT_EQ(state.vertex_input_create_info.vertexAttributeDescriptionCount, 0U);
    EXPECT_EQ(state.vertex_input_create_info.pVertexBindingDescriptions, nullptr);
    EXPECT_EQ(state.vertex_input_create_info.pVertexAttributeDescriptions, nullptr);
}

TEST(PipelineBuilderUnit, MatchesForwardRasterizerCallSite)
{
    // Rasterizer.cpp: dynamic culling serves doubleSided glTF meshes and mirrored models.
    const GraphicsPipelineState state = PipelineBuilder()
                                          .setAlphaBlending(true)
                                          .setDynamicCulling(true)
                                          .setRenderingFormats({ kColor }, kDepth)
                                          .buildState();

    ASSERT_EQ(state.color_states.size(), 1U);
    EXPECT_EQ(state.color_states[0].blendEnable, VK_TRUE);
    ASSERT_EQ(state.dynamic_states.size(), 4U);
    EXPECT_EQ(state.dynamic_states[2], vk::DynamicState::eCullMode);
    EXPECT_EQ(state.dynamic_states[3], vk::DynamicState::eFrontFace);
    EXPECT_EQ(state.rasterizer_create_info.cullMode, vk::CullModeFlagBits::eBack);
    EXPECT_EQ(state.depth_stencil_create_info.depthTestEnable, VK_TRUE);
    EXPECT_EQ(state.rendering_create_info.depthAttachmentFormat, kDepth);
}

TEST(PipelineBuilderUnit, CoverageAccumulationKeepsAnOpaquePixelOpaque)
{
    const GraphicsPipelineState state = PipelineBuilder()
                                          .setRenderingFormats({ kColor })
                                          .setAlphaBlending(true)
                                          .setCoverageAccumulation(true)
                                          .buildState();
    ASSERT_EQ(state.color_states.size(), 1U);
    const vk::PipelineColorBlendAttachmentState &attachment = state.color_states[0];
    EXPECT_EQ(attachment.srcColorBlendFactor, vk::BlendFactor::eSrcAlpha);
    EXPECT_EQ(attachment.dstColorBlendFactor, vk::BlendFactor::eOneMinusSrcAlpha);
    // alpha = src.a + dst.a * (1 - src.a): 1 over an opaque pixel, src.a over a cleared one.
    EXPECT_EQ(attachment.srcAlphaBlendFactor, vk::BlendFactor::eOne);
    EXPECT_EQ(attachment.dstAlphaBlendFactor, vk::BlendFactor::eOneMinusSrcAlpha);
}

TEST(PipelineBuilderUnit, MatchesTransparentSceneCallSite)
{
    // Rasterizer.cpp's buildTransparentScenePipeline: glTF BLEND tests the opaque depth but never writes it.
    const GraphicsPipelineState state = PipelineBuilder()
                                          .setAlphaBlending(true)
                                          .setCoverageAccumulation(true)
                                          .setDepthWrite(false)
                                          .setDynamicCulling(true)
                                          .setRenderingFormats({ kColor }, kDepth)
                                          .buildState();

    ASSERT_EQ(state.color_states.size(), 1U);
    EXPECT_EQ(state.color_states[0].blendEnable, VK_TRUE);
    EXPECT_EQ(state.color_states[0].dstAlphaBlendFactor, vk::BlendFactor::eOneMinusSrcAlpha);
    EXPECT_EQ(state.depth_stencil_create_info.depthTestEnable, VK_TRUE);
    EXPECT_EQ(state.depth_stencil_create_info.depthWriteEnable, VK_FALSE);
    EXPECT_EQ(state.depth_stencil_create_info.depthCompareOp, vk::CompareOp::eLess);
    ASSERT_EQ(state.dynamic_states.size(), 4U);
    EXPECT_EQ(state.rendering_create_info.depthAttachmentFormat, kDepth);
}

TEST(PipelineBuilderUnit, MatchesDeferredGeometryCallSite)
{
    // DeferredRasterizer.cpp geometry pipeline: three G-buffer attachments and depth.
    const GraphicsPipelineState state = PipelineBuilder()
                                          .setDynamicCulling(true)
                                          .setRenderingFormats({ kColor, vk::Format::eR8G8B8A8Srgb, kColor }, kDepth)
                                          .buildState();

    ASSERT_EQ(state.color_states.size(), 3U);
    EXPECT_EQ(state.color_blending.attachmentCount, 3U);
    EXPECT_EQ(state.rendering_create_info.colorAttachmentCount, 3U);
    ASSERT_EQ(state.dynamic_states.size(), 4U);
    EXPECT_EQ(state.dynamic_states[2], vk::DynamicState::eCullMode);
    EXPECT_EQ(state.dynamic_states[3], vk::DynamicState::eFrontFace);
}

TEST(PipelineBuilderUnit, MatchesDeferredLightingCallSite)
{
    // DeferredRasterizer.cpp lighting pipeline: a vertex-less fullscreen triangle with no depth attachment.
    const GraphicsPipelineState state = PipelineBuilder()
                                          .setVertexInput({}, {})
                                          .setCullMode(vk::CullModeFlagBits::eNone)
                                          .setDepthTest(false)
                                          .setDepthWrite(false)
                                          .setRenderingFormats({ kColor })
                                          .buildState();

    EXPECT_EQ(state.vertex_input_create_info.pVertexBindingDescriptions, nullptr);
    EXPECT_EQ(state.rasterizer_create_info.cullMode, vk::CullModeFlagBits::eNone);
    EXPECT_EQ(state.depth_stencil_create_info.depthTestEnable, VK_FALSE);
    EXPECT_EQ(state.depth_stencil_create_info.depthWriteEnable, VK_FALSE);
    EXPECT_EQ(state.rendering_create_info.depthAttachmentFormat, vk::Format::eUndefined);
}

TEST(PipelineBuilderUnit, MatchesPostStageCallSite)
{
    // PostStage.cpp: the HDR target holds the sky, so post overwrites every swapchain pixel without blending.
    const GraphicsPipelineState state = PipelineBuilder()
                                          .setCullMode(vk::CullModeFlagBits::eNone)
                                          .setDepthTest(false)
                                          .setDepthWrite(false)
                                          .setRenderingFormats({ vk::Format::eB8G8R8A8Unorm })
                                          .buildState();

    EXPECT_EQ(state.rasterizer_create_info.cullMode, vk::CullModeFlagBits::eNone);
    ASSERT_EQ(state.color_states.size(), 1U);
    EXPECT_EQ(state.color_states[0].blendEnable, VK_FALSE);
    EXPECT_EQ(state.depth_stencil_create_info.depthTestEnable, VK_FALSE);
    EXPECT_EQ(state.rendering_create_info.pColorAttachmentFormats[0], vk::Format::eB8G8R8A8Unorm);
}

TEST(PipelineBuilderUnit, MatchesFxaaStageCallSite)
{
    // FxaaStage.cpp: a vertex-less fullscreen triangle that overwrites the swapchain image, before the GUI blends.
    const GraphicsPipelineState state = PipelineBuilder()
                                          .setVertexInput({}, {})
                                          .setCullMode(vk::CullModeFlagBits::eNone)
                                          .setDepthTest(false)
                                          .setDepthWrite(false)
                                          .setRenderingFormats({ vk::Format::eB8G8R8A8Unorm })
                                          .buildState();

    EXPECT_EQ(state.vertex_input_create_info.pVertexBindingDescriptions, nullptr);
    ASSERT_EQ(state.color_states.size(), 1U);
    EXPECT_EQ(state.color_states[0].blendEnable, VK_FALSE);
    EXPECT_EQ(state.depth_stencil_create_info.depthTestEnable, VK_FALSE);
    EXPECT_EQ(state.rendering_create_info.depthAttachmentFormat, vk::Format::eUndefined);
    EXPECT_EQ(state.rendering_create_info.pColorAttachmentFormats[0], vk::Format::eB8G8R8A8Unorm);
}

TEST(PipelineBuilderUnit, MatchesCascadedShadowMapCallSite)
{
    // CascadedShadowMap.cpp: culling must be off, since the cascade projections lack the Y flip.
    const uint32_t three_cascades = 0b111U;
    const GraphicsPipelineState clamp_on = PipelineBuilder()
                                             .setCullMode(vk::CullModeFlagBits::eNone)
                                             .setDepthClamp(true)
                                             .setRenderingFormats({}, kDepth)
                                             .setViewMask(three_cascades)
                                             .buildState();
    EXPECT_EQ(clamp_on.rasterizer_create_info.cullMode, vk::CullModeFlagBits::eNone);
    EXPECT_EQ(clamp_on.rasterizer_create_info.depthClampEnable, VK_TRUE);
    EXPECT_FALSE(clamp_on.use_color_blend_state);
    // Multiview: the pipeline names the same mask as the pass's vkCmdBeginRendering.
    EXPECT_EQ(clamp_on.rendering_create_info.viewMask, three_cascades);
    EXPECT_EQ(clamp_on.rendering_create_info.depthAttachmentFormat, kDepth);

    const GraphicsPipelineState clamp_off = PipelineBuilder()
                                              .setCullMode(vk::CullModeFlagBits::eNone)
                                              .setDepthClamp(false)
                                              .setRenderingFormats({}, kDepth)
                                              .buildState();
    EXPECT_EQ(clamp_off.rasterizer_create_info.depthClampEnable, VK_FALSE);

    const vk::GraphicsPipelineCreateInfo info =
      linkGraphicsPipelineCreateInfo(clamp_on, {}, vk::PipelineLayout(nullptr));
    EXPECT_EQ(info.pColorBlendState, nullptr);
}

TEST(PipelineBuilderUnit, MatchesSkyBoxRasterCallSite)
{
    // SkyBox.cpp's raster pipeline: on the far plane, it is level only where no surface wrote depth.
    const GraphicsPipelineState state = PipelineBuilder()
                                          .setVertexInput({}, {})
                                          .setCullMode(vk::CullModeFlagBits::eNone)
                                          .setDepthWrite(false)
                                          .setDepthCompareOp(Kataglyphis::kNearerOrLevel)
                                          .setRenderingFormats({ kColor }, kDepth)
                                          .buildState();

    EXPECT_EQ(state.rasterizer_create_info.cullMode, vk::CullModeFlagBits::eNone);
    EXPECT_EQ(state.depth_stencil_create_info.depthTestEnable, VK_TRUE);
    EXPECT_EQ(state.depth_stencil_create_info.depthWriteEnable, VK_FALSE);
    EXPECT_EQ(state.depth_stencil_create_info.depthCompareOp, vk::CompareOp::eGreaterOrEqual);
    ASSERT_EQ(state.color_states.size(), 1U);
    EXPECT_EQ(state.color_states[0].blendEnable, VK_FALSE);
    EXPECT_EQ(state.rendering_create_info.depthAttachmentFormat, kDepth);
}

TEST(PipelineBuilderUnit, MatchesParticleStageCallSite)
{
    const GraphicsPipelineState state = PipelineBuilder()
                                          .setTopology(vk::PrimitiveTopology::eTriangleStrip)
                                          .setCullMode(vk::CullModeFlagBits::eNone)
                                          .setDepthTest(false)
                                          .setDepthWrite(false)
                                          .setPremultipliedOver(true)
                                          .setRenderingFormats({ kColor })
                                          .buildState();
    EXPECT_EQ(state.input_assembly.topology, vk::PrimitiveTopology::eTriangleStrip);
    EXPECT_EQ(state.depth_stencil_create_info.depthTestEnable, VK_FALSE);
    ASSERT_EQ(state.color_states.size(), 1U);
    const vk::PipelineColorBlendAttachmentState &attachment = state.color_states[0];
    EXPECT_EQ(attachment.blendEnable, VK_TRUE);
    // colour = src + dst * (1 - src.a): alpha 0 adds light, alpha 1 covers.
    EXPECT_EQ(attachment.srcColorBlendFactor, vk::BlendFactor::eOne);
    EXPECT_EQ(attachment.dstColorBlendFactor, vk::BlendFactor::eOneMinusSrcAlpha);
    // The picture keeps its alpha.
    EXPECT_EQ(attachment.srcAlphaBlendFactor, vk::BlendFactor::eZero);
    EXPECT_EQ(attachment.dstAlphaBlendFactor, vk::BlendFactor::eOne);
}

// OutlinePass.cpp's line on an HDR surface's editor picture, which starts transparent and keeps the coverage.
TEST(PipelineBuilderUnit, PremultipliedOverAccumulatesCoverageWhenAsked)
{
    const GraphicsPipelineState state = PipelineBuilder()
                                          .setPremultipliedOver(true)
                                          .setCoverageAccumulation(true)
                                          .setRenderingFormats({ kColor })
                                          .buildState();
    ASSERT_EQ(state.color_states.size(), 1U);
    const vk::PipelineColorBlendAttachmentState &attachment = state.color_states[0];
    EXPECT_EQ(attachment.srcColorBlendFactor, vk::BlendFactor::eOne);
    EXPECT_EQ(attachment.srcAlphaBlendFactor, vk::BlendFactor::eOne);
    EXPECT_EQ(attachment.dstAlphaBlendFactor, vk::BlendFactor::eOneMinusSrcAlpha);
}

TEST(PipelineBuilderUnit, FillUncoveredKeepsCoveredPixelsAndWritesTheRest)
{
    // SkyBox.cpp's traced pipeline: ray tracing writes alpha 1 on a hit, 0 on a miss and glass's own share between.
    const GraphicsPipelineState state = PipelineBuilder()
                                          .setAlphaBlending(true)
                                          .setFillUncovered(true)
                                          .setDepthTest(false)
                                          .setDepthWrite(false)
                                          .setRenderingFormats({ kColor })
                                          .buildState();

    ASSERT_EQ(state.color_states.size(), 1U);
    const vk::PipelineColorBlendAttachmentState &attachment = state.color_states[0];
    EXPECT_EQ(attachment.blendEnable, VK_TRUE);
    // colour = src * (1 - dst.a) + dst: the source on a miss, the hit untouched, and glass is premultiplied.
    EXPECT_EQ(attachment.srcColorBlendFactor, vk::BlendFactor::eOneMinusDstAlpha);
    EXPECT_EQ(attachment.dstColorBlendFactor, vk::BlendFactor::eOne);
    // alpha = src.a, so the filled target is opaque everywhere.
    EXPECT_EQ(attachment.srcAlphaBlendFactor, vk::BlendFactor::eOne);
    EXPECT_EQ(attachment.dstAlphaBlendFactor, vk::BlendFactor::eZero);
    EXPECT_EQ(state.rendering_create_info.depthAttachmentFormat, vk::Format::eUndefined);
}

}// namespace
