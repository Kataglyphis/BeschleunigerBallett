# Levels of detail

How the raster paths draw a far mesh with fewer triangles. The Renderer tab's "LEVELS OF DETAIL" turns it on. It is off
by default, as in the Rust renderer: [the gain](#what-it-costs) is small and a load takes longer. The rule, the switch's text and the levels themselves are
OxidANT's, so both renderers draw the same triangles.

## Where the levels come from

A scene gets its levels while it loads, and only if the switch is on then: load it again after switching it on. The
switch is part of [your own defaults](getting_started.md#your-own-defaults-and-undo), which the start-up scene follows. OxidANT's
`third_party/OxidANT/crates/assets/src/qem.rs` collapses edges until 1/2, 1/4, 1/8 and 1/16 of the triangles are left. A
mesh of fewer than 32 triangles gets none, and a level that saves less than a fifth of the one before is left out. A
million triangles take seconds.

| Mesh | Levels |
| --- | --- |
| Still, drawn once or at several places | Up to four, one set for all places |
| Posed by a clip, a skin or morph targets | None: the pose pass writes the whole mesh only |

Each level comes with its error, a length in the mesh's own units. It says how far the level's surface strays from the
whole mesh's, and how far a texture, a normal, a colour or a material shifts on it.

## Which level is drawn

`third_party/OxidANT/crates/render_core/src/lod.rs` takes the coarsest level whose error covers at most one pixel of the
scene's picture. It measures from the camera to the nearest point of the mesh's box, and takes the largest scale of the
model and the place. A turn of the camera changes no level, and neither does temporal AA's jitter.

- A place of a shared mesh has a level of its own. Neighbours at the same level share one instanced draw.
- With [occlusion culling](occlusion-culling.md) the CPU picks the level of each record, and the GPU then decides which
  records to draw.
- One view serves all passes of a frame: SSAO's prepass, the forward or G-buffer pass, deferred's second draw of
  clearcoat and sheen, the glass, the transparent meshes, the wireframe and the
  [motion picture](post-processing.md#temporal-anti-aliasing). They must draw the same triangles.
- The shadow maps, the ray-tracing structures and the path tracer's BVH keep every triangle.

## In the buffers

A mesh's vertex, index and material-id buffers hold the whole mesh first and its levels behind it. A draw takes a
`MeshSlice`: where its indices start, how many there are, and where its triangles start in the material ids. The last one
goes to the shader (`PushConstantRasterizer::firstTriangle`, `CulledDraw::first_triangle`), as `SV_PrimitiveID` starts at
0 in every draw. The levels of a mesh together take about as much memory as the mesh.

## Limits

- Rays that start on a level's surface, for traced shadows or AO over a raster frame, meet the whole mesh. The two lie up
  to a pixel apart.
- A mesh without normals gets one per triangle. Its levels then shade differently, so they set in far away or never.
- The error is a length and bounds no brightness. On a strongly waved, lit test sheet a level changed some 380 of 65,536
  pixels by more than 40 of 255 when it set in; on a gently waved one, none.

`GoldenRender.AFarMeshIsDrawnWithFewerTrianglesAndMovesNoEdgeByAPixel` holds each level against the whole mesh at the
distance where the level sets in.

## What it costs

The [GPU sweep](gpu-golden-testing.md#what-a-switch-costs-on-your-gpu) on an RTX 2080 at 1920x1080, in ms a frame:

| Scene | Triangles, whole and with levels | Forward | Deferred |
| --- | --- | --- | --- |
| Sponza, seen from outside | 230,831 and 184,896 | 0.54 to 0.51 | 0.36 to 0.35 |
| Sponza from afar | 230,831 and 105,548 | | 0.27 to 0.22 |
| LanternMarket | 116,950 and 65,102 | 5.19 to 5.05 | 2.11 to 2.11 |
| LanternMarket from afar | 137,386 and 32,962 | | 0.49 to 0.47 |
| Dinosaurs | 298,058 and 290,378 | 0.85 to 0.74 | 0.63 to 0.60 |

No scene got slower.
