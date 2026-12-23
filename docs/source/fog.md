# Height fog

How both renderers draw fog that lies over the scene's bottom and shows the sun's shafts. The formulas are OxidANT's:
`third_party/OxidANT/shaders/common/fog.slang` for every pass of both renderers, and `render_core::fog`, which makes the
numbers those passes read from the editor's settings.

## What the settings mean

The Sky tab's FOG section is off by default. Its three sliders are measured in the scene's own size, the diagonal of its
box, so one setting looks alike in a toy and in an arena.

| Slider | Default | Meaning |
| --- | --- | --- |
| Density | 0.40 | The share of what stands one scene's size away that the fog hides at the ground |
| Height | 0.20 | How high the fog reaches before it thins by e, in sizes of the scene |
| Glow | 0.60 | How much brighter the fog is towards the sun than away from it (`phase_HG`'s g) |

The box is the one the files give, under the Model tab's transform (`sceneRestBounds`). The posed meshes' box would let
the fog breathe with a clip.

## What the eye sees

Air is as dense as at the base up to there and thins with height above it. It hides what stands behind it and sends the
light of the sky and the sun on to the eye, scattered once:

`color * left + (sky + sun * phase * lit) * (1 - left)`

- `left` has a closed form along any ray, so there is no march.
- `sky` is the mean of the two colours that light the clouds from above and below. The Ambient slider leaves it alone.
- `lit` is the share of the fog on the way that the sun reaches: 1 without a shadow.

Every pass that draws into the scene calls the same `fogged`: the forward and the deferred lighting, unlit surfaces, glass,
the sky, and the ray-generation shader. Alpha blending of fogged glass over a fogged background is exact.

## The sun's shafts

`FogStage` keeps `lit` in a volume of 160 by 96 by 64 texels over the whole view. The `fog_volume` stage fills it from the
cascades and the clouds' shadow before the main stage, one thread a column, with four shadow lookups a slice. The volume
is made for the first frame that needs it and then kept; until then the passes bind one texel that they never read.

- It reaches as far as the last cascade. The sun counts as reaching all the fog past it.
- Its frame is the camera's without temporal anti-aliasing's jitter, or the shafts would waver.
- A ray-traced frame in fog draws the cascades too, for the volume alone. Its surfaces go on taking their shadows from rays.
- The path tracer has no volume. Each path draws one point of the fog on its way from the eye and sends a shadow ray to
  the sun from there. The mean starts over when the fog changes.

## Limits

- The clouds are drawn over the fog.
- Only the sun and the sky light the fog; point and spot lights do not.
- The sky's light is not shadowed, so a closed room is as foggy as the open.
- The path tracer puts fog before what the eye sees, not before what a mirror or a bounce sees.
- Right before sunlit ground the fog glows 1 to 7 % too little, and up to a third in a thin, dense layer seen from far
  above. The volume's slices go on under the ground, into its shadow.

## Tests

- OxidANT's `fog` vectors hold every function to a Python model on both targets
  (`Integration.SharedSlangKernelsMeetTheirVectors`).
- `GoldenRender.UnshadowedFogHasItsClosedFormInEveryMode` sums the air along each pixel's ray in steps and compares a
  wall and the sky with it, in all four modes.
- `GoldenRender.GlassInFogShowsTheFogBeforeAndBehindIt` does the same for glass in both raster paths.
- `GoldenRender.TheSunsShaftsStandWhereThePathTracersRaysFindThem` compares the volume's shafts with the path tracer's,
  away from the cards' edges.
- `GoldenRender.TheFogStaysWhereItIsWhileAClipPlays` and `GoldenRender.FogVolumesAreFreeOfSyncHazards` pin the box and
  the barriers.
