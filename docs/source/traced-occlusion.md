# Traced shadows and ambient occlusion

The deferred path can find the sun's shadow and the ambient occlusion by rays. Both are off by default and need hardware
ray tracing (ray query). SHADOWS has the row "Shadows" (Maps or Traced), POST the rows "AO" (GTAO or Traced) and "Rays".
Where the picks cannot work the editor greys them and says why. A device whose traced modes walk a compute BVH has no ray
query, so it keeps the maps and SSAO.

| Pick | Replaces | Keeps |
| --- | --- | --- |
| Traced shadows | the cascades and the contact shadows on opaque and MASK surfaces | the cascades for BLEND surfaces and the fog, and every point and spot light's own map |
| Traced AO | SSAO's horizons | "SSAO" as its strength and "SSAO radius" as its reach |

Materials with a clear coat, a sheen or a stretched highlight keep both: deferred draws them a second time with forward's
shader, which reads the cascades and SSAO. So SSAO runs beside the rays while the scene has one.

## What a frame does

`TracedOcclusionStage` records between the G-buffer and the lighting, in eight compute steps:

1. **Rays.** `Resources/ShadersSlang/raytracing/ray_query_occlusion.slang` starts from the G-buffer's depth. Each pixel casts
   one ray to a point on the sun's disk and one into the sky above its surface ("Rays" casts up to eight of each). A MASK
   texel that is cut out lets the ray through. A sky ray that meets something hides light by the distance, with SSAO's own
   falloff.
2. **Join.** The pixel finds its surface in the last frame and goes on with that frame's mean.
3. **Filter.** Five passes average 25 pixels each along the surface, each reaching twice as far as the one before.
4. **Settle.** The last pass draws an edge back to the pixel's own mean.

The lighting then reads two numbers a pixel: how much of the sun and how much of the sky is open.

A sun with "Sun size" 0 has hard shadows without noise, so no step filters them. Traced shadows go by the sun's size even
with "Soft edges" off, which steers the maps' filter alone.

## What is shared

OxidANT's `traced_occlusion.slang` holds the rays, the packing and how many samples a pixel keeps, behind
`IOcclusionScene`: one function that says whether a ray is blocked and one that finds the nearest hit. Steps 2 to 4 are
OxidANT's `occlusion_passes.slang`, which knows nothing of ray query. The WebGPU renderer uses both over its own BVH, and
its profiler has the same scope.

The filter is the path tracer's (`denoise.slang`): the same surfaces, moments and passes. Its kernels
(`denoise_passes.slang`) are not reused. They keep three full colours a pixel and start a mean over when the camera moves.
Here a pixel holds two grey numbers, gets a new sample in every frame, and the G-buffer already has its depth. That is 56
bytes a pixel for both shares.

## How long a sample counts

| When | Samples a pixel keeps |
| --- | --- |
| The view stands still | 255 |
| The camera moves | 64 |
| 32 frames after the scene or the sun changed | 8 |

So a shadow whose caster left is gone after about half a second at 60 frames a second, and a scene that moves all the time
shows more noise. A screenshot draws at least 32 frames of its own.

A frame that traces shares also brings the acceleration structures of posed meshes up to date, as a traced mode does.

## What the tests show

All of them need ray query and run on llvmpipe in the container.

- `AShadowsEdgeSpreadsOverTheSunsDiskInEveryMode`: the penumbra has the closed form's width at two heights and three sizes.
- `TracedShadowsAreTheMapsAwayFromTheEdge`: umbra and open ground equal the maps'.
- `TracedAoLeavesACornerTheLightThatRaysFind`: a corner keeps the light that a reference cast on the CPU finds.
- `MaskCardCastsItsCutoutIntoTracedShadows`, `PlacesCastTheTracedShadowsOfTheirCopies`: cut-outs and instances cast.
- `AStillViewsTracedShadowSettles`, `AMovedCastersTracedShadowLeavesItsPlace`: samples add up, and old ones leave.
- `AScreenshotsTracedShadowIsSteadyAndKeepsTheScreensSamples`: a shot is as steady as the screen, whose samples stay.
- `TracedPicksChangeOnlyTheDeferredPathAndOnlyWhileOn`: every other picture keeps its bytes.
- `TracedShadowsAndAoAreFreeOfSyncHazards`: synchronization validation over every pick, moves, a screenshot and a new
  swapchain.

The GPU timing's scope is `TracedOcclusion`, nested in `Main`.

## What it costs

The [GPU sweep](gpu-golden-testing.md#what-a-switch-costs-on-your-gpu) on an RTX 2080 at 1920x1080, in ms:

| Scene | Shadow maps | SSAO | Traced shadows | Traced shadows and AO |
| --- | --- | --- | --- | --- |
| Sponza, seen from outside | 0.01 | 0.07 | 0.95 | 2.21 |
| LanternMarket | 0.14 | 0.27 | 1.15 | 6.35 |
| Dinosaurs | 0.19 | 0.14 | 0.95 | 2.10 |

The maps are still drawn beside them. Both picks stay off by default. Pictures from a moving camera showed no trails.
