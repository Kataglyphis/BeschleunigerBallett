# Writing golden tests

How to write a test that looks at pixels and can really fail. Running them: [GPU golden testing](gpu-golden-testing.md).

## Before it compiles

1. Put it into the `goldenRender*Suite.cpp` file of its subject. The renderer import stays in the test file, and
   `GoldenRenderHarness.hpp` is its last include, because GCC refuses an include after an import.
2. Do not add a file: one that imports the renderer needs gigabytes of memory in a GCC build.
3. Raise the `golden-counts` marker in [GPU golden testing](gpu-golden-testing.md).
4. Add its row to `Test/parity-ledger.json`: the OxidANT test that covers the same, or the reason there is none (`gap:`,
   `Vulkan only:`, `C++ only:`).

`BuildIntegrity` fails until the marker and the row are right.

## Writing a new golden test — cautions learned the hard way

- **Prove it red.** Break the property on purpose, see the test fail, restore it. Several tests turned out to check nothing.
- **Numbers that match to the last digit after a change** mean that the change never reached the GPU. Usually the compiled
  shader is old, or a copied file kept its date.
- **Look at the pictures.** `GoldenRender.DISABLED_DumpsFrameToPng` writes the frame, the control and an enlarged difference
  (`--gtest_also_run_disabled_tests`, `KATAGLYPHIS_FRAME_DUMP=out`; `KATAGLYPHIS_FRAME_DUMP_WITH_UI=1` shows the editor).
- **Compare with a control in the same run,** once with the effect off and once unchanged for the noise. A count says how much
  changed, only the shape says whether it was the effect.
- **Count pixels rather than average them** when the effect is small. A skeleton covers 3 % of the frame.
- **For brightness read the HDR target** (`capture_hdr_frame`). The tone mapping squeezes everything above 1 into the last few
  levels of the picture.
- **Start a validation counter after the harness and before the frames it judges.** The layer reports one message ten times and then
  stays silent.
- **Drive the editor with input,** through `ImGuiInputDriver`. Writing the shared variables skips the click and the focus.
- **The harness switches off** the editor, FXAA, temporal AA and VSync. A test that needs one turns it on itself. The
  integration suites keep the defaults.

## Shadow and post oracles

What each test proves beyond "something changed":

| Test | Proves |
| --- | --- |
| `ShadowFootprintMatchesTheAnalyticCaster` | The shadow lies where a ray per pixel predicts it, for several lights, cameras and a moved model |
| `WidestPcfLeavesLitGroundLit` | The widest filter of a hard sun and of the widest one does not darken lit ground |
| `AShadowsEdgeSpreadsOverTheSunsDiskInEveryMode` | At every point of a straight shadow edge, each mode leaves the share of the sun's disk still in view there |
| `TracedShadowsAreTheMapsAwayFromTheEdge` | Rays and shadow maps find the same umbra and the same open ground |
| `PostEncodesEachHdrTexelThroughAcesAndSrgb` | Every pixel is the ACES and sRGB value of its HDR texel |
| `TheSkyLightsShadowedGroundInEveryRasterAndRayTracedFrame` | Shadowed ground gets blue sky light in proportion to *Ambient*, equal in every mode |
| `AMirrorInTheSunsShadowReflectsTheSkyAndNoSun` | A mirror in the shadow shows the sky without a sun |
| `AMirrorFacingThePhotoSunReflectsTheSkyAroundIt` | The photo's sun is not counted twice |
| `ThePhotoSunIsDrawnWhereTheLightIs` | The photo sky turns with the light |
| `APhotoSkyStandsOverASunlitGroundInEveryMode` | Under a photo, a side takes half of the light off the ground and an underside all of it |
| `SkyFillsTheHdrTargetInEveryMode` | Every mode draws the sky into the HDR target |
| `WithoutSkyboxFacesTheSkyIsTheAnalyticGradient` | A missing sky picture gives the gradient sky, not black |
| `UnshadowedFogHasItsClosedFormInEveryMode` | Fog hides a wall and the sky as much as the air summed along each ray says |
| `ACoatAndASheenAddTheirOwnLobesUnderTheSunInEveryMode` | Coated and woven cards send what OxidANT's `layered_brdf` vectors give, and without their layers something else |
| `AStretchedHighlightFollowsItsRotationInEveryMode` | The same for anisotropy, turned and with a mirrored tangent frame |
| `LayersInAUniformSkyReturnTheirAlbedoInEveryMode` | A layer takes from the base and its glow what it reflects; a coat keeps the vertex normal |
| `DeferredDrawsLayeredSurfacesAsForwardDoes` | Deferred's second draw of layered meshes shows them exactly where they are in front |
| `PathTracingPassesTheWhiteFurnaceTest` | A white surface neither loses nor gains light |
| `PathTracingAntiAliasesGeometricEdges` | Edges blend; it reads the slab's top against the sky, the only edge without another gradient |
| `FxaaSmoothsTheRasterStaircaseAndLeavesFlatRegionsAlone` | FXAA changes edges and nothing else |
| `TemporalAaReachesAnEdgesExactCoverageInEveryMode` | A still picture's edge pixels hold each side's exact share |

The exact limits stand in each test. They sit between the measured value and the value with the property broken. When you
move one, measure both again.

## The PCF radius bound, measured

`MAX_PCF_RADIUS` is 5, the default radius 2. Since each shadow sample is compared at the depth of the surface under it, no
radius darkens lit ground, and only the cost limits the radius: from 0 to 5 the main pass takes about eleven times as long.
OxidANT's `forward_lighting.slang` uses the same bound. The sweep measures a hard sun, as the harness sets it; under a sun
with a size the radius only sets the narrowest disk and costs nothing. To measure again:

```bash
xvfb-run -a commitTestSuite --gtest_also_run_disabled_tests \
  --gtest_filter=GoldenRender.DISABLED_PcfRadiusSweepMeasuresTheShadowRig
```
