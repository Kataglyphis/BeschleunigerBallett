# Particles

Both renderers draw the same sparks and smoke. OxidANT holds everything that decides how they look: the Slang in
`third_party/OxidANT/shaders/particles/`, and in `render_core::particles` the settings, their ranges, the births and the
clock. The C++ engine reads the latter through `third_party/OxidANT/crates/cxx_bridge/src/particles.rs`. How the kernels
work stands in OxidANT's [`particles.md`](../../third_party/OxidANT/crates/webgpu_renderer/docs/particles.md).

## The settings

The Model tab has a PARTICLES section. "Add sparks" and "Add smoke" put an emitter where the camera looks, as large as a
fifth of the way there. A scene holds up to four. Without one there is no pass and no buffer.

- Emitters belong to the scene. Another scene takes them away, and neither the user's defaults nor undo keep them.
- The switch in the header holds every particle where it is. "Step particles" then moves them on by a sixtieth of a second.
- "Restart particles" begins with the first birth again.

`RenderSettings::particles` holds all of it (`Src/GraphicsEngineVulkan/renderer/Particles.hpp`).

## A frame

`ParticleStage` records after temporal anti-aliasing and before the exposure:

1. **Step.** `cs_simulate` moves the living, lets the dead go and fills the places of the new ones.
2. **Sort.** `cs_sort` and `cs_sort_local` put them in order, the farthest first.
3. **Draw.** One indirect draw lays a sprite for each over the picture. The fragment reads the scene's depth for the soft
   edges, so the pass has no depth attachment.

The picture is the output's size under temporal anti-aliasing and the scene's otherwise. All frames in flight share one
set of buffers, because each step starts from the one before. Barriers keep them apart.

A frame's time is what the app's clock gained since the last frame that reached the GPU. A frame that is dropped loses
nothing: the next one takes its births too. A screenshot takes no time.

## Limits

- The traced modes draw them over their picture. No ray meets them, so they cast no shadow and show in no mirror.
- Glass is not in the depth they read, so they show in front of a pane that covers them.
- Without temporal anti-aliasing the clouds are laid over them, because post adds the clouds.
- A debug view shows none, and their clock waits.

## Tests

- `ParticleUnit` holds the bridge: the places, the presets, and the steps of dropped and kept frames.
- `GoldenRender.ParticlesMeetThePictureByTheirFormulasInEveryMode` compares every pixel with the blobs' closed form: both
  raster paths, MSAA, half the size, temporal anti-aliasing and both traced modes.
- `GoldenRender.ParticlesAreFreeOfSyncHazards` runs the same modes under synchronization validation.
- The flight paths and the count of the living are tested in OxidANT, on the same kernels:
  `third_party/OxidANT/crates/webgpu_renderer/tests/particles.rs`.

## What they cost

Four full budgets are 65,536 particles. On an RTX 2080 at 1920x1080 the `Particles` scope took:

| The emitters are | Time |
| --- | --- |
| Behind the camera | 0.18 ms |
| 8 m away | 21 ms |
| 4 m away | 18 ms |
| 0.8 m away | 70 ms |

So the step and the sort are cheap, and the sprites that cover each other are not. The presets take 1024 sparks or 256
puffs.
