// Host mirror of the path-tracing push constants; SharedStructOffsetsMatchTheCompiledSpirv pins its layout.
#pragma once
#include "common/HostDeviceGlmAliases.hpp"
namespace Kataglyphis::VulkanRendererInternals {

struct PushConstantPathTracing
{
    vec4 clearColor;
    uint width;
    uint height;
    // The dispatch's tile of the frame (PathTracingDispatch.hpp's plan), in pixels.
    uint tile_x;
    uint tile_y;
    uint tile_width;
    uint tile_height;
    // The first of this dispatch's samples among the frame's; only the frame's first chunk probes the clouds' depth.
    uint first_sample;
    // Samples this dispatch adds to each pixel of its tile.
    uint samples;
    // Samples each pixel held before this dispatch; 0 discards the history. Plus the sample's index, it seeds the RNG.
    uint accumulated;
    // GUI-driven quality: the bounce cap.
    uint max_bounces;
    // Furnace mode's white surface (clearColor.w > 0.5): a dielectric at metallic 0, a white metal at 1.
    float furnace_metallic;
    float furnace_roughness;
    // Nonzero when the clouds or the debug lines read this frame's traced depth; otherwise its extra ray is skipped.
    uint keeps_depth;
    // drawn_sky.slang's mode: a camera ray that misses sees the cube map, the disabled sky's navy or the computed sky.
    float sky_mode;
    // The photo sky's yaw about up: a camera miss turns its cube map lookup by it.
    float skybox_yaw;
    // The brightest a sample may be, hdr_safe.slang's clamp_sample; 0 turns the firefly clamp off.
    float clamp_sample;
    // Depth of field, thin_lens.slang's: a radius of 0 is a pinhole.
    float lens_radius;
    float focus_distance;
    // 0 without the denoiser, else 1 + the samples of the views before: a kept view's numbers go on from theirs.
    uint denoise;
    // sky_table.slang's cells a side of a cube face; 0 leaves the sky to the bounces.
    uint sky_table_edge;
    // The places of glowing meshes that emitters.slang draws from; 0 leaves their light to the bounces.
    uint emitter_places;
};

}// namespace Kataglyphis::VulkanRendererInternals
