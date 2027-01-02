module;
#include <cstdint>

#include <array>
#include <span>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "common/Utilities.hpp"

module kataglyphis.vulkan.pipeline_builder;

import kataglyphis.vulkan.debug;

Kataglyphis::PipelineBuilder::PipelineBuilder() = default;

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setShaderStages(
  std::vector<vk::PipelineShaderStageCreateInfo> in_shader_stages)
{
    shader_stages = std::move(in_shader_stages);
    return *this;
}

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setVertexInput(
  std::vector<vk::VertexInputBindingDescription> bindings,
  std::vector<vk::VertexInputAttributeDescription> attributes)
{
    vertex_bindings = std::move(bindings);
    vertex_attributes = std::move(attributes);
    return *this;
}

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setCullMode(vk::CullModeFlags in_cull_mode)
{
    cull_mode = in_cull_mode;
    return *this;
}

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setAlphaBlending(bool enable)
{
    alpha_blending = enable;
    return *this;
}

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setCoverageAccumulation(bool enable)
{
    coverage_accumulation = enable;
    return *this;
}

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setFillUncovered(bool enable)
{
    fill_uncovered = enable;
    return *this;
}

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setPremultipliedOver(bool enable)
{
    premultiplied_over = enable;
    return *this;
}

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setRenderingFormats(
  std::vector<vk::Format> in_color_formats,
  vk::Format in_depth_format)
{
    color_formats = std::move(in_color_formats);
    depth_format = in_depth_format;
    return *this;
}

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setViewMask(uint32_t in_view_mask)
{
    view_mask = in_view_mask;
    return *this;
}

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setDepthTest(bool enable)
{
    depth_test = enable;
    return *this;
}

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setDepthWrite(bool enable)
{
    depth_write = enable;
    return *this;
}

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setDepthCompareOp(vk::CompareOp compare_op)
{
    depth_compare_op = compare_op;
    return *this;
}

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setDepthClamp(bool enable)
{
    depth_clamp = enable;
    return *this;
}

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setDynamicCulling(bool enable)
{
    dynamic_culling = enable;
    return *this;
}

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setSampleCount(vk::SampleCountFlagBits samples)
{
    sample_count = samples;
    return *this;
}

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setDynamicDepthBias(bool enable)
{
    dynamic_depth_bias = enable;
    return *this;
}

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setTopology(vk::PrimitiveTopology in_topology)
{
    topology = in_topology;
    return *this;
}

Kataglyphis::PipelineBuilder &Kataglyphis::PipelineBuilder::setDebugName(const char *name)
{
    debug_name = name;
    return *this;
}

namespace Kataglyphis {
namespace {
    void fillVertexInput(GraphicsPipelineState &state,
      const std::vector<vk::VertexInputBindingDescription> &vertex_bindings,
      const std::vector<vk::VertexInputAttributeDescription> &vertex_attributes,
      vk::PrimitiveTopology topology)
    {
        state.vertex_input_create_info.vertexBindingDescriptionCount = static_cast<uint32_t>(vertex_bindings.size());
        state.vertex_input_create_info.pVertexBindingDescriptions =
          vertex_bindings.empty() ? nullptr : vertex_bindings.data();
        state.vertex_input_create_info.vertexAttributeDescriptionCount =
          static_cast<uint32_t>(vertex_attributes.size());
        state.vertex_input_create_info.pVertexAttributeDescriptions =
          vertex_attributes.empty() ? nullptr : vertex_attributes.data();

        state.input_assembly.topology = topology;
        state.input_assembly.primitiveRestartEnable = VK_FALSE;
    }

    // The viewport and scissor are set per command buffer, so the state carries neither.
    void fillViewportAndDynamicStates(GraphicsPipelineState &state, bool dynamic_culling, bool dynamic_depth_bias)
    {
        state.viewport_state_create_info.viewportCount = 1;
        state.viewport_state_create_info.pViewports = nullptr;
        state.viewport_state_create_info.scissorCount = 1;
        state.viewport_state_create_info.pScissors = nullptr;

        // Dynamic culling is opt-in, so only the passes that cull per draw pay for vkCmdSetCullMode/vkCmdSetFrontFace.
        state.dynamic_states = { vk::DynamicState::eViewport, vk::DynamicState::eScissor };
        if (dynamic_culling) {
            state.dynamic_states.push_back(vk::DynamicState::eCullMode);
            state.dynamic_states.push_back(vk::DynamicState::eFrontFace);
        }
        if (dynamic_depth_bias) {
            state.dynamic_states.push_back(vk::DynamicState::eDepthBiasEnable);
            state.dynamic_states.push_back(vk::DynamicState::eDepthBias);
        }
        state.dynamic_state_create_info.dynamicStateCount = static_cast<uint32_t>(state.dynamic_states.size());
        state.dynamic_state_create_info.pDynamicStates = state.dynamic_states.data();
    }

    // Fill-uncovered takes precedence over alpha blending, which it replaces.
    vk::PipelineColorBlendAttachmentState colorBlendAttachment(bool fill_uncovered,
      bool premultiplied_over,
      bool alpha_blending,
      bool coverage_accumulation)
    {
        vk::PipelineColorBlendAttachmentState color_state;
        color_state.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG
                                     | vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
        if (fill_uncovered) {
            color_state.blendEnable = VK_TRUE;
            color_state.srcColorBlendFactor = vk::BlendFactor::eOneMinusDstAlpha;
            color_state.dstColorBlendFactor = vk::BlendFactor::eOne;
            color_state.colorBlendOp = vk::BlendOp::eAdd;
            color_state.srcAlphaBlendFactor = vk::BlendFactor::eOne;
            color_state.dstAlphaBlendFactor = vk::BlendFactor::eZero;
            color_state.alphaBlendOp = vk::BlendOp::eAdd;
        } else if (premultiplied_over) {
            color_state.blendEnable = VK_TRUE;
            color_state.srcColorBlendFactor = vk::BlendFactor::eOne;
            color_state.dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
            color_state.colorBlendOp = vk::BlendOp::eAdd;
            color_state.srcAlphaBlendFactor = coverage_accumulation ? vk::BlendFactor::eOne : vk::BlendFactor::eZero;
            color_state.dstAlphaBlendFactor =
              coverage_accumulation ? vk::BlendFactor::eOneMinusSrcAlpha : vk::BlendFactor::eOne;
            color_state.alphaBlendOp = vk::BlendOp::eAdd;
        } else if (alpha_blending) {
            color_state.blendEnable = VK_TRUE;
            color_state.srcColorBlendFactor = vk::BlendFactor::eSrcAlpha;
            color_state.dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
            color_state.colorBlendOp = vk::BlendOp::eAdd;
            color_state.srcAlphaBlendFactor = vk::BlendFactor::eOne;
            color_state.dstAlphaBlendFactor =
              coverage_accumulation ? vk::BlendFactor::eOneMinusSrcAlpha : vk::BlendFactor::eZero;
            color_state.alphaBlendOp = vk::BlendOp::eAdd;
        } else {
            color_state.blendEnable = VK_FALSE;
        }
        return color_state;
    }
}// namespace
}// namespace Kataglyphis

Kataglyphis::GraphicsPipelineState Kataglyphis::PipelineBuilder::buildState() const
{
    GraphicsPipelineState state;
    fillVertexInput(state, vertex_bindings, vertex_attributes, topology);
    fillViewportAndDynamicStates(state, dynamic_culling, dynamic_depth_bias);

    state.rasterizer_create_info.depthClampEnable = depth_clamp ? VK_TRUE : VK_FALSE;
    state.rasterizer_create_info.rasterizerDiscardEnable = VK_FALSE;
    state.rasterizer_create_info.polygonMode = vk::PolygonMode::eFill;
    state.rasterizer_create_info.lineWidth = 1.0F;
    state.rasterizer_create_info.cullMode = cull_mode;
    state.rasterizer_create_info.frontFace = kFrontFace;
    state.rasterizer_create_info.depthBiasEnable = VK_FALSE;

    state.multisample_create_info.sampleShadingEnable = VK_FALSE;
    state.multisample_create_info.rasterizationSamples = sample_count;

    state.depth_stencil_create_info.depthTestEnable = depth_test ? VK_TRUE : VK_FALSE;
    state.depth_stencil_create_info.depthWriteEnable = depth_write ? VK_TRUE : VK_FALSE;
    state.depth_stencil_create_info.depthCompareOp = depth_compare_op;
    state.depth_stencil_create_info.depthBoundsTestEnable = VK_FALSE;
    state.depth_stencil_create_info.stencilTestEnable = VK_FALSE;

    const vk::PipelineColorBlendAttachmentState color_state =
      colorBlendAttachment(fill_uncovered, premultiplied_over, alpha_blending, coverage_accumulation);

    state.color_states.assign(color_formats.size(), color_state);

    state.color_blending.logicOpEnable = VK_FALSE;
    state.color_blending.attachmentCount = static_cast<uint32_t>(state.color_states.size());
    state.color_blending.pAttachments = state.color_states.data();
    // A depth-only pass has nothing to blend, so it passes no pColorBlendState at all.
    state.use_color_blend_state = !color_formats.empty();

    state.color_formats = color_formats;
    state.rendering_create_info.viewMask = view_mask;
    state.rendering_create_info.colorAttachmentCount = static_cast<uint32_t>(state.color_formats.size());
    state.rendering_create_info.pColorAttachmentFormats =
      state.color_formats.empty() ? nullptr : state.color_formats.data();
    state.rendering_create_info.depthAttachmentFormat = depth_format;
    state.rendering_create_info.stencilAttachmentFormat = vk::Format::eUndefined;

    return state;
}

vk::GraphicsPipelineCreateInfo Kataglyphis::linkGraphicsPipelineCreateInfo(const GraphicsPipelineState &state,
  std::span<const vk::PipelineShaderStageCreateInfo> stages,
  vk::PipelineLayout layout)
{
    vk::GraphicsPipelineCreateInfo graphics_pipeline_create_info;
    graphics_pipeline_create_info.pNext = &state.rendering_create_info;
    graphics_pipeline_create_info.stageCount = static_cast<uint32_t>(stages.size());
    graphics_pipeline_create_info.pStages = stages.data();
    graphics_pipeline_create_info.pVertexInputState = &state.vertex_input_create_info;
    graphics_pipeline_create_info.pInputAssemblyState = &state.input_assembly;
    graphics_pipeline_create_info.pViewportState = &state.viewport_state_create_info;
    graphics_pipeline_create_info.pDynamicState = &state.dynamic_state_create_info;
    graphics_pipeline_create_info.pRasterizationState = &state.rasterizer_create_info;
    graphics_pipeline_create_info.pMultisampleState = &state.multisample_create_info;
    graphics_pipeline_create_info.pDepthStencilState = &state.depth_stencil_create_info;
    graphics_pipeline_create_info.pColorBlendState = state.use_color_blend_state ? &state.color_blending : nullptr;
    graphics_pipeline_create_info.layout = layout;
    graphics_pipeline_create_info.renderPass = nullptr;
    graphics_pipeline_create_info.subpass = 0;
    graphics_pipeline_create_info.basePipelineHandle = nullptr;
    graphics_pipeline_create_info.basePipelineIndex = -1;
    return graphics_pipeline_create_info;
}

vk::Pipeline Kataglyphis::PipelineBuilder::build(vk::Device device,
  vk::PipelineLayout pipeline_layout,
  vk::PipelineCache pipeline_cache,
  const char *error_message) const
{
    const GraphicsPipelineState state = buildState();
    const vk::GraphicsPipelineCreateInfo graphics_pipeline_create_info =
      linkGraphicsPipelineCreateInfo(state, shader_stages, pipeline_layout);

    const vk::Pipeline pipeline =
      vkCheck(device.createGraphicsPipelines(pipeline_cache, graphics_pipeline_create_info), error_message).front();
    if (debug_name != nullptr) { debug::nameObject(device, pipeline, debug_name); }
    return pipeline;
}
