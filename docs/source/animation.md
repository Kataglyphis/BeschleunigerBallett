# Animation

How a glTF clip moves the Vulkan engine's scene: its nodes, skins, morph targets and punctual lights. OxidANT's Rust
keeps the clock and samples the pose for both renderers. This engine moves the vertices in one compute pass, which
every raster pass, the shadows and both traced modes then read.

## Who does what

| Step | Where |
| --- | --- |
| The clock: playing, speed, starting over past the end | OxidANT's `render_core::playback`, through `advancedClock` (`Src/GraphicsEngineVulkan/scene/animation/AnimationClock.ixx`). `App` steps it once a frame |
| The pose: node matrices, joints, morph weights, lights | OxidANT's `kataglyphis_assets::animator`, which the WebGPU renderer plays too |
| What this engine needs of a pose: matrices and weights per moved mesh, its box, its winding | OxidANT's `kataglyphis_assets::rig`, through the bridge's `SceneAnimator` and `ModelAnimator` |
| The vertices | `Resources/ShadersSlang/compute/pose_vertices.slang` over the shared `vertex_pose.slang`, recorded by `PosePass` |
| The traced modes, [traced shadows and AO](traced-occlusion.md) | `ASManager::recordPoseUpdate`: the posed meshes' BLAS, then the TLAS, both updated in place |

The Model tab's ANIMATION section lists the file's clips with their lengths and steers the clock: a press on a clip
starts it from its beginning, the switch holds the pose, Time and Speed are sliders. A loaded scene starts its first
clip at speed 1. One clock poses every model of the scene; a model without that clip stays as its file has it.

## What a load keeps

- `flat.rs` bakes a mesh into the scene's space only when no clip moves it. A mesh on a moved node, with a skin whose
  joints move, or with driven morph weights becomes a *rig part*. The rig parts are the model's last meshes.
- `ModelRig` uploads their unposed vertices and morph deltas beside the vertex buffers, which start at the file's pose.
- A file without a clip has no rig and costs nothing here. Neither does a pose that repeats the last one, as every
  frame of a held clip does.
- The pass reads and writes by buffer address. A device without buffer device addresses keeps the file's pose, and the
  log says so.

## A posed frame

1. `Scene::pose` asks each model's animator for the pose. It takes the meshes' boxes, which culling and the shadow
   cascades read, their windings and the lights.
2. The `pose` stage runs before every other stage. It writes the matrices and the non-zero morph weights into the
   frame's mapped buffers and dispatches once per rig part.
   Each vertex's last position goes into the rig's `lastPositions` first, for the
   [motion picture](post-processing.md#temporal-anti-aliasing).
3. The path tracer starts its mean over, since the samples so far show another pose. Hold the clip to let it settle.

**A traced frame updates the acceleration structures, a raster frame does not.** `BlasParts.hpp` gives a model one BLAS
for its still meshes (and one per [run of places](model-loading.md#a-mesh-with-several-places)), compacted once, and one for its rig parts, built with `eAllowUpdate` and never compacted. A raster
frame leaves the second one behind, and the next traced frame catches up with one update, whatever was posed between
them. Nothing is built anew, and nothing waits for the GPU.

**A pose can mirror a mesh.** A node scaled by a negative number turns its triangles' winding over. Raster flips the
draw's front face, and `traced_hit.slang` reads `ObjectDescription::winding`. The frame in which a winding changes
takes the full scene refresh, because the object descriptions change. Where a clip mirrors only some of a skin's joints,
no winding holds for the mesh (`MeshWinding::Unsure`). Raster then draws both sides, and the shared `shows_front` takes
the side from the normal in every mode, as in the WebGPU renderer.

## Tests

`Test/commit/VulkanEngine/`:

- `ModelAnimatorUnit` poses the fixture's vertices on the CPU as the shader does: at the file's pose they are the
  uploaded ones, and at every pose they lie in their mesh's box. `AnimationClockUnit`, `BlasPartsUnit` and
  `PoseDispatchUnit` cover the clock, the BLAS split and the dispatch plan.
- `GoldenRender.AnAnimatedSceneDrawsAsTheFileStoredAtThatPoseInEveryMode` draws a posed scene beside a still file that
  stores the same pose, in all four modes. OxidANT's `animation.rs` holds the WebGPU renderer to the same check.
- `GoldenRender.AMeshAClipMirrorsKeepsItsFrontFacesInEveryMode`,
  `GoldenRender.AJointAClipMirrorsKeepsItsFrontFacesInEveryMode`, `GoldenRender.TwoAnimatedModelsEachTakeTheirOwnPose`,
  `GoldenRender.OnlyATracedFrameUpdatesThePosedMeshsBlas` and
  `GoldenRender.APoseRestartsThePathTracedMeanAndAHeldOneConverges` pin the rules above.
- `Integration.TheModelTabListsTheClipsAndSteersTheirClock` clicks through the ANIMATION section.

The shared fixture is `third_party/OxidANT/crates/assets/tests/assets/moving_parts.gltf`: a sliding cube, a skinned bar, a
morphing cube and a lamp, each moved by one clip, before a floor and a wall that stand still.
