# Async model loading

How a load leaves the frame loop responsive, and how one file becomes per-mesh draws. The loader itself is on [Model loading](model-loading.md).

## The async parse/upload split

The parse is device-free and dominates load time (2802 ms of a 2818 ms load on
the bundled 27 MB `dinosaurs.obj`), so it runs off the render thread:

1. `AsyncModelParse` (`Src/GraphicsEngineVulkan/scene/AsyncModelParse.ixx`) runs `parseCpu` on a worker
   thread against a fresh device-free `GltfLoader{}`.
2. When the worker finishes, `Scene::pollModelLoad` (`Src/GraphicsEngineVulkan/scene/Scene.cpp`) hands
   the worker's loader to a **device-owning** uploader via `adoptParsed` and
   calls `uploadParsed`, the only ~15 ms the frame loop pays.

Every texture is decoded by then, PSD and PIC included, so the device thread only copies.
`uploadParsed` records the model's textures, its materials and every mesh's vertex, index and
material-id buffers into one command buffer through an `UploadBatch` (`Src/GraphicsEngineVulkan/scene/Texture.ixx`): a
staging ring, one host-visible buffer of the upload's size up to 64 MiB, filled front to back.
A model pays one submit per fill instead of one per texture and four per mesh (`Colosseum-gltf`'s
760 MB about 12 instead of 69 for the textures alone;
`Integration.AModelsTexturesUploadThroughOneStagingRingSubmit`,
`Integration.AModelsMeshesUploadInTheSubmitItsTexturesTake`, which counts every single-use submit
through `CommandBufferManager::singleUseSubmitCount`). A failed submit empties the textures it
held, each slot getting the default texture, and leaves the buffers unwritten.

**No fill waits for the GPU.** Every scene load uploads through the renderer's `UploadQueue`
(`Src/GraphicsEngineVulkan/vulkan_base/UploadQueue.ixx`). It submits a fill without a fence and keeps its ring and command
buffers until a timeline semaphore reports its copies done. The next fill takes another ring. At
most two rings are in flight, so only a load past two fills waits, for the oldest one's copies. If
that wait ends without them, as on a lost device, the fill takes a ring past the bound.

The fills copy on a transfer-only queue family where the device has one, else on a compute one
without graphics (`pickUploadFamily`, `Src/GraphicsEngineVulkan/vulkan_base/UploadRoute.ixx`). Each fill then releases its
images and buffers to the graphics family. A graphics-queue submit waits on the copies' timeline and
acquires them, so every later graphics command reads the finished fill, the BLAS build included.
Each queue signals a timeline of its own. The acquire is recorded before the copies are submitted,
so a failed acquire submits nothing. Every call whose failure a fill reports takes vulkan.hpp's
count-and-pointer overload, or `endCommandBuffer` (`Src/GraphicsEngineVulkan/common/ResultReturningCalls.hpp`), since the
enhanced overloads assert on a failure under `VULKAN_HPP_NO_EXCEPTIONS`. The startup log names the route and both queue families
(`uploadRouteLine`). On one family, llvmpipe's, a fill runs on the graphics queue
and ends in one barrier that hands its copies to every later command. `Model::cleanUp` waits for a
fill that has not landed (`UploadTicket`). A loader given no queue, as the tests' own, still waits
for each fill on the graphics queue.

Tests:

- `Integration.AModelUploadSubmitsWithoutTheCpuWaitingForTheGpu`: no fence or GPU wait in an upload.
- `Integration.AFillHandedOverInASubmitOfItsOwnDrawsAsAFenceWaitedFillDoes`: the two-submit
  hand-over, split on llvmpipe's one queue too, draws as a fence-waited fill.
- `Integration.FillsPastTheRingReuseItsBytesOnlyOnceTheirCopiesEnd`: reads back what reused rings wrote.
- `Integration.AFillWhoseRingWaitEndsEarlyTakesANewRingInsteadOfWaitingAgain` and
  `Integration.AFillWhoseVulkanCallFailsReportsItAndLeavesNothingPending`: the failure paths above,
  each driven by a dispatcher entry that returns a failure.
- `Integration.TheStartupLogNamesTheUploadRouteAndBothQueueFamilies`: the route line.

**A finished load drains nothing.** The upload waits for nothing, and the device is not drained either:
`pollModelLoad` moves a replace's old models to `takeReplacedModels`, and `finishModelLoad` hands
them, the old object-description and punctual-light buffers, the punctual shadow cubes a changed
shadowed-light count reallocated (`PunctualShadowMaps::takeRetired`) and the BLAS and TLAS the
rebuild replaced (`ASManager::takeRetired`) to the renderer's `FrameRetireQueue`
(`Src/GraphicsEngineVulkan/renderer/FrameRetireQueue.hpp`). Each frame submit is numbered. A retired resource waits for the
last frame submitted before it, and is released once an in-flight fence covering that frame has
signaled (a fence signal covers every earlier submit on the queue). Every image's descriptor sets
still name the replaced resources until its last frame is done, so the refresh only marks them
stale, and `record_commands` rewrites an image's object-description, texture and ray-tracing
bindings before it records (`Integration.AReplacedModelOutlivesTheFramesInFlightThatDrewIt`, once
with the rig's cubes kept and once with them reallocated).

So `adoptParsed` must move every field `uploadParsed` reads, `meshRanges`
included. Miss one and the async path silently loads different geometry than
the synchronous one.

```mermaid
flowchart LR
    subgraph worker["Worker thread (no device)"]
        P["parseCpu(path)\nflat arrays + meshRanges"]
    end
    subgraph main["Render thread (owns device)"]
        Poll["Scene::pollModelLoad\nwhen worker isFinished()"]
        A["uploader.adoptParsed(move)\ntakes the arrays, no copy"]
        U["uploader.uploadParsed()\nbuffers, textures, one Mesh per range"]
        Add["Scene::add_model\none ObjectDescription per mesh"]
    end
    Start["AsyncModelParse.start(path)"] --> P
    P -->|arrays moved| Poll --> A --> U --> Add
```

**What the startup load reads**, Rust's chain: the command line's `[model]` (`App::run`'s
`AppOptions`, from absl's positional argument in `Main.cpp`), else `KATAGLYPHIS_MODEL_OVERRIDE`,
else the build's default. A given file that is missing, not a file or no `.gltf`, `.glb` or `.obj`
is logged, and the chain goes on without it. The status bar shows the same notes in amber until a
load starts. That is Rust's `Notice::Hint`, built by `startupNotice`. It names a missing model file.
An override that names no file is still tried, with no fallback. A missing default scene gets Rust's fetch hint.

The status bar shows a load in flight, then a failed one. While a parse runs, the line reads
`Loading <file stem>  ·  parsing`, muted, ahead of any notice (`Scene::pendingModelLoadPath`). The
viewport chip shows the same line on an amber dot, over a sweeping bar. Before the upload both read
`uploading`. The upload holds up the frame it runs in, so a parsed model waits two frames for that text
to reach the screen (`holdUploadForItsNotice`). With the editor hidden it does not wait. A
load that fails leaves `Could not load <file stem>: <reason>` in red until the next load starts
(`Scene::takeModelLoadFailure`). The reason is OxidANT's parse error, else `it holds no triangles`
or `the upload failed`. A dropped file that is no model fails the same way. A failed startup load keeps
the startup notes when it has them, since Rust never opens a model they call missing. Both texts are
OxidANT's `render_core::load_notice`, through the bridge. C++ has no fetch stage to show.

**A dropped file replaces the scene through the same split.** `Window`'s drop callback queues the
paths. The renderer takes the last model of a drop and `Scene::beginModelReplaceAsync` parses it on
the worker while the old scene draws. A drop while a parse runs, the startup load's or an earlier
drop's, waits for it to end (`queuedModelReplace`, the newest winning) instead of joining it on the
frame thread, and then supersedes it. `pollModelLoad` uploads the result first, then retires the
old models behind the frames in flight, so a drop that does not parse or upload keeps the scene. A command-line
or dropped file below `Resources/Models` goes by the path the library lists
(`sceneConfig::libraryPathFor`), so the library marks its row. Any other keeps its absolute path.
The loaders take narrow paths, the ANSI code page on Windows, so a name that code page cannot hold
is skipped with a warning. **The editor's library pick loads the same way** (since C7,
`handleModelReloadRequest`): a pick during a parse waits as a drop does, never joining it on the
frame thread (`Integration.ALibraryPickDuringAParseWaitsWithoutBlockingTheFrame`), the old scene
draws until the pick lands (`Integration.ALibraryPickKeepsTheSceneDrawingUntilItsModelLands`), and a
replace that does not load keeps it (`SceneAsyncLoad.AFailedReplaceKeepsTheSceneItWouldReplace`, and
the renderer keeps drawing it: `Integration.ALibraryPickThatFailsToLoadKeepsTheSceneDrawing`, which
lists a broken file through `sceneConfig::addModelRowForTesting`, since the scan is cached per
process). The synchronous `reloadModel`, which emptied the scene first, is gone. `addModel` stays
synchronous: a drain, the load, the refresh.

## One file, many meshes

A `Model` holds `std::vector<Mesh>` (`Src/GraphicsEngineVulkan/scene/Model.ixx`). One file becomes a
multi-mesh model through a per-mesh **`MeshRange`**, a slice of the flat arrays:

```
struct MeshRange {
    vertexBase, vertexCount, indexStart, indexCount, triStart, triCount, doubleSided, alphaBlended
};
```

`doubleSided` carries glTF `material.doubleSided` per range, so `uploadParsed`
hands it to `add_new_mesh` and the raster pass can disable back-face culling
for that mesh alone. `alphaBlended` carries `alphaMode` `BLEND` the same way
(`Mesh::isAlphaBlended`): the opaque forward and deferred draws skip the mesh,
and `collectBlendDraws` (`Src/GraphicsEngineVulkan/renderer/MeshDrawRecorder.cpp`) draws it after them,
farthest first by the squared distance from the eye to its world-bounds centre,
through `buildTransparentScenePipeline` (src-alpha blending that accumulates
coverage, depth test on, depth writes off). Deferred shades it forward after
the lighting pass, against the geometry pass's depth. An OBJ is never
double-sided. Its `d` below 1 or `Tr` above 0 blends.

The type lives in its own module, `kataglyphis.vulkan.mesh_range`
(`Src/GraphicsEngineVulkan/scene/MeshRange.ixx`), `export import`ed by `GltfLoader`. It exports
`MeshRange` and the two pieces the upload uses: `meshRangeFits`, which decides
whether a range gets its mesh or an empty one, and `rebaseIndices`.

`parseCpu` records one range per sub-object and keeps the flat arrays intact
(the `ObjParseUnit`/`GltfParseUnit` tests assert on the flat getters);
`GltfLoader::uploadParsed` hands `add_new_mesh` subspans of the bridge's arrays
(`addMeshesForRangesInPlace`), and `Mesh` re-bases the indices while it writes
them into the staging memory. A sub-object is:

- **glTF** — one **primitive**. Primitives already parse into disjoint
  contiguous vertex ranges, so the range is recorded directly.
- **OBJ** — one **`usemtl` run**, ended by its `o`/`g` group or its
  material. The range gets only the vertices its triangles use, so a vertex
  two runs share is stored once per run.

A single-primitive glTF or single-run OBJ yields exactly one range
spanning everything.

## A move to another device

The Renderer tab's **Use** builds the renderer again on another adapter. `RendererHost`
(`Src/GraphicsEngineVulkan/app/RendererHost.cpp`) owns the `VulkanRenderer` and replaces it as a whole. No class has a
second, recreating path through its resources.

Three owners hold the device: the renderer, the scene's models and the editor's ImGui backend. The window, the camera,
the settings and the editor's own state belong to `App::run`, so they stay.

1. `VulkanDevice::createOn` makes the new device and its surface, on the instance both share. The old renderer draws on.
2. `Scene::prepareRestore` parses the models' files on workers, for what the new device needs (`LoadTarget`: its block
   formats, and the BVH where a compute pass traces). The scene keeps no copy of what it uploaded.
3. The old renderer goes. `GUI::detachRenderer` and `Scene::releaseDevice` let go of the old device. The scene notes each
   model's place and its baked sky visibility. The host keeps the saved views and the flight for the next renderer.
4. The new swapchain and the new renderer are made. The first frame uploads the models (`Scene::pollRestore`). No load
   has landed then, so the camera, the clip and the inspector are not reset.
5. The old device goes last. Until step 4 is through it is the way back.

A refusal in step 1 or 2 changes nothing. A window that gives no swapchain in step 4 brings the old adapter back. If that
fails too, the program restarts on the old adapter. A failed `vkCheck` while the new renderer is built also restarts it
(`Src/GraphicsEngineVulkan/common/FatalHandler.hpp`), since it ends the process.

`VULKAN_HPP_DEFAULT_DISPATCHER` holds one device's functions at a time. With two devices alive, call
`VulkanDevice::makeCurrent` before using or destroying one.

A new renderer starts its means anew: temporal anti-aliasing, the path tracer's samples, the traced shadows and AO, and the
adapted exposure. Stages from `addRenderStage` do not come along; the program adds none.

`Test/commit/VulkanEngine/adapterSwitchSuite.cpp` moves to the same adapter, since CI lists one. The picture afterwards
equals the one before to the bit, and each refusal is injected.
