# Debug views, the wireframe and GPU memory

The Renderer tab's DEBUG section replaces the lit picture by one value of the surfaces, or by their edges. The profiler's
Memory tab shows what the renderer holds on the GPU. Both renderers have both, with the same rows and texts.

## The views

| View | What a pixel shows |
| --- | --- |
| Base colour, Emission, Dielectric reflectance | the linear colour, sRGB-encoded, so 0.25 is code 137 |
| Normal | the world-space normal, -1 to 1 as 0 to 255 |
| Roughness, Metallic, Occlusion | the value as stored: 128 is 0.5 |
| Depth | white at the camera, black at the scene's far end |
| Shadow cascades | red, green and blue from the camera on, grey where no map reaches |
| Wireframe | green edges over grey faces |

- The background is black in every view.
- `debug_view_color` (OxidANT's `debug_view.slang`) picks the value. Both raster paths call it through
  `scene_debug.slang`, with the surface as the G-buffer hands it over, so they show the same codes.
- `drawnSettings` (`RenderSettings.ixx`) is the one place that switches off what a view must not show: the traced modes,
  clouds, fog, SSAO, bloom, auto exposure, temporal AA, FXAA and the dither. The settings themselves keep their values.
- Post encodes the value and does nothing else to it (`DISPLAY_PLAIN`): no exposure, no tonemapper, no colour table.
- The adapted exposure waits: its clock goes on without a step, so Off shows the picture as it was.
- The names, the hover texts and the depth's reach come over the bridge (`renderer/DebugView.hpp`).

## The wireframe

- `WireframePass` draws a line list. `wireframeEdges` makes it out of each mesh's index buffer, each edge once, when the
  view is first picked for a scene. A scene change drops the edges.
- The faces are drawn first, with a depth bias that grows with their slope (`setFaceDepthBias`). Without it a floor seen
  from low down hides its own edges.
- A `BLEND` surface has edges but no faces, so what lies behind glass shows.
- The lines are one pixel wide, test the depth and write none. They follow the pose of a skinned mesh, because they read
  the vertex buffer that the faces read.

## The Memory tab

`VulkanRenderer::readMemoryUse` asks VMA (`vmaGetHeapBudgets`) once a second.

| Row | What it counts |
| --- | --- |
| In use | the bytes of this renderer's allocations |
| Reserved from the driver | the blocks they lie in |
| Pass targets | the images the passes draw into (`sceneTargetFootprint`) |
| Of the card's budget | what the driver counts for the program on the card, out of what it leaves the program |

The last row needs `VK_EXT_memory_budget`. Without it the tab says that the driver tells no budget. Rust's tab lists its
largest labels too; VMA's allocations here have no labels.

## The tests

- `GoldenRender.EveryDebugViewShowsTheStatedCodeOnBothRasterPaths` draws a card whose every value differs from the
  others and states each code.
- `GoldenRender.NoEffectBendsADebugView` switches every effect on under every tonemapper and compares the bytes.
- `GoldenRender.TheWireframeDrawsTheEdgesAndLeavesTheFaces` and `GoldenRender.ASlantedFaceDoesNotHideItsOwnEdges` look
  for the edges at their stated places.
- `Integration.TheMemoryReadingIsTheAllocatorsOwn` compares the reading with `vmaCalculateStatistics`.
