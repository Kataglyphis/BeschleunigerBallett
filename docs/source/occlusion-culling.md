# Occlusion culling

How the raster paths skip meshes that nearer surfaces hide. The Renderer tab's "Occlusion" turns it on; it is off by
default. The path tracer and the ray-traced mode do not use it.

## One frame

1. **What the last frame showed.** `occlusion_cull.slang`'s `early_main` lists the meshes the last frame found visible and
   the frustum still holds. The raster pass draws them.
2. **The pyramid.** `hi_z_build.slang` halves that depth down to one texel (`HiZPyramid`). Each texel keeps the farthest
   depth under it, which is the smallest, as the depth is reversed.
3. **The rest.** `late_main` tests the box of every mesh against the pyramid. What is visible and was not drawn yet is
   drawn over the first half's depth.

So a mesh that comes out from behind a wall is there in the same frame. A mesh whose box is unknown or reaches behind the
eye is always drawn. After a load, nothing counts as shown, and the second half of that frame draws everything in view.

| Raster path | The two halves | Afterwards |
| --- | --- | --- |
| Forward | Two rendering scopes of the forward pass | The sky and the transparent meshes |
| Forward with SSAO or contact shadows | Two scopes of the depth prepass | The forward pass draws both halves' meshes, in the scene's order |
| Forward with MSAA | Two scopes of the forward pass, which resolves at the end of the second | As without MSAA |
| Forward with SSAO and MSAA | Two scopes of the depth prepass, then two of the forward pass | As without MSAA |
| Deferred | Two scopes of the G-buffer pass | SSAO and the lighting |

With MSAA a mesh can show in one sample of a pixel alone, so the pyramid's first level takes the farthest of the four
(`hi_z_samples_main`). The samples then have to outlive a rendering scope, so on a tile-based GPU their colour takes
memory that it does not take without culling.

SSAO's prepass keeps one sample a pixel, which can hide what one of four shows. One result for both passes would lose
such a mesh, so with SSAO and MSAA a frame culls twice from the same view. The prepass culls by its own depth. The forward
pass begins with all that the prepass drew, builds the pyramid anew from its four samples, and `rest_main` lists what only
they show. That is drawn over the first half. A mesh that both depths hide costs neither pass a vertex.

The box test is OxidANT's `box_cull.slang`, which its own culling shares, and has
[test vectors](shader-sharing.md). Which level to read, how large each level is and how the draws are laid out is
`render_core::occlusion`, across the bridge.

## The draws

One indirect call draws neighbouring meshes that need the same cull mode and front face. They keep the scene's order,
because the last draw wins a depth tie. A call has one vertex and one index buffer, so `OcclusionCuller` copies the
meshes into a pair of its own. While the switch is on, the scene's geometry is in memory twice. Meshes past the device's
`maxBufferSize` or `maxMemoryAllocationSize` stay with the CPU. When the copy does not fit into the free device memory at
all, the CPU draws the whole scene, the log says how much is missing, and the draws come back once there is room.

An indirect draw has no push constants of its own. Its first instance is the number of its `CulledDraw` record, which
holds the model matrix and the object index, and the push constants carry the records' address. The shader reads
`SV_VulkanInstanceID`, as `SV_InstanceID` would need `shaderDrawParameters`.

A record is a mesh at one place. A mesh with several ([instancing](model-loading.md)) has one copy of its geometry and a
record a place, which names the place's matrix, so a wall hides some of them and not the others. Mirrored places turn the
front face over and are calls of their own. A record also says which [level of detail](levels-of-detail.md) it draws.
The CPU writes it again when the camera's distance asks for another.

| Device | Draws with |
| --- | --- |
| `drawIndirectCount`, `multiDrawIndirect`, `drawIndirectFirstInstance` | `vkCmdDrawIndexedIndirectCount` |
| Without `drawIndirectCount` | `vkCmdDrawIndexedIndirect` over every record; a hidden one has no instance |
| Without one of the other two, without texture arrays a shader can index, or with a 24-bit depth buffer | The CPU's path; the switch is grey |

`KATAGLYPHIS_NO_DRAW_COUNT=1` and `KATAGLYPHIS_NO_INDIRECT_DRAWS=1` make a device with all of it take the lower rows.
`KATAGLYPHIS_CULLED_BUFFER_BYTES` and `KATAGLYPHIS_CULLED_GEOMETRY_BYTES` lower what one merged buffer and both together
may take.

A record costs more than one more place in an instanced draw. A mesh with more than 4096 places therefore stays with the
CPU, and each run of its places in the frustum is one draw. `KATAGLYPHIS_CULLED_PLACES` sets another number, and
`GoldenRender.DISABLED_PlacesSweepTimesRecordsAgainstAnInstancedDraw` times both ways.

## What the CPU still draws

- **Transparent meshes**, sorted back to front after the sky.
- **Meshes that a clip poses**, whose vertices change every frame. They are drawn in the first half and hide others.
- **Shadow casters**, culled by the light's frusta.

## Limits

- Two surfaces at the same depth: the last draw wins. In the frame in which one of the two becomes visible it is drawn
  after the other, whatever the scene's order. The next frame has the order back.
- The numbers under the switch and in the profiler's Visibility tab are the GPU's, one swapchain cycle old. They leave
  out what the CPU draws and what SSAO's prepass draws.
- A scene whose meshes hide little pays for the pyramid and gets nothing back.

## What it costs

The [GPU sweep](gpu-golden-testing.md#what-a-switch-costs-on-your-gpu) on an RTX 2080 at 1920x1080, in ms a frame:

| Scene | Forward | Deferred |
| --- | --- | --- |
| Sponza, seen from outside | 0.54 to 0.50 | 0.36 to 0.37 |
| LanternMarket | 5.19 to 5.33 | 2.11 to 2.20 |
| Dinosaurs | 0.85 to 0.93 | 0.63 to 0.71 |

So it stays off by default. It pays where a mesh with many places is hidden. The same card drew 4096 places of 1536
vertices each:

| The places are | Instanced | A record each |
| --- | --- | --- |
| In sight | 1.28 ms | 1.31 ms |
| Hidden | 1.33 ms | 0.24 ms |

Over all sizes a record each cost at most 8 % more in sight. That is why the limit is 4096, the most that was timed.
