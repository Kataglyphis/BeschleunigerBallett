# GPU validation and device loss

Errors that no picture shows: a missing barrier, a read outside a buffer, a lost device.

## Synchronization validation

The Vulkan layer reports two GPU commands that touch the same memory without a barrier between them. Run it after touching
render passes, barriers or frames in flight:

```powershell
pwsh -ExecutionPolicy Bypass -File .\scripts\windows\Invoke-SyncValidation.ps1
```

It runs the golden suite and fails on a line with `SYNC-HAZARD` or `VUID-`. The layer comes from `-VulkanSdkBin`, `VULKAN_SDK` or
the newest SDK under `C:\VulkanSDK`.

- **CI does the same** on Linux and Windows, on both architectures, and reads the log of every test.
- **Two checks are off by default in the layer,** and our runs switch them on: `syncval_load_op_after_store_op_validation` and
  `syncval_shader_accesses_heuristic`. Without them it misses a load after a store, and shader reads through descriptors.
- **When you search for hazards,** raise `VK_KHRONOS_VALIDATION_DUPLICATE_MESSAGE_LIMIT`. All hazards of a kind share one message,
  and after ten the layer is silent.
- **Frames in flight share one set of scene targets.** The first barrier of each writer orders them, so its source scope must
  never be empty ([the targets](post-processing.md#the-scene-targets)).

### GPU-assisted validation of buffer-device-address reads

Shaders read materials, vertices and indices through raw addresses, and `pose_vertices.slang` writes the posed vertices
through one. No bounds check covers them. With GPU-assisted validation the layer checks each access and reports one
outside every buffer as `VUID-RuntimeSpirv-PhysicalStorageBuffer64-11819`. It does not see one that lands in a
neighbouring buffer. So a Debug build leaves 513 bytes without a buffer behind every allocation (`VMA_DEBUG_MARGIN`).
A read one past a mesh's last material falls in there and is reported. Release builds have no gap.

The gap is an odd number of bytes on purpose. VMA takes a free range as long as the gap for a gap and never merges it.
With 256 bytes the memory of a device that freed everything still looked used, and VMA aborted the program at its end.

The `gpu-av` job runs it on Sundays over the tests in `scripts/linux/gpu-av-goldens.txt`, and on the second of each month
over every GPU test. It doubles their time. By hand: `gpu-av` or `gpu-av-all` when you start `linux-x64.yml`.
Locally:

```bash
VK_KHRONOS_VALIDATION_GPUAV_ENABLE=1 VK_KHRONOS_VALIDATION_GPUAV_SAFE_MODE=1 \
VK_KHRONOS_VALIDATION_GPUAV_POST_PROCESS_DESCRIPTOR_INDEXING=0 VK_KHRONOS_VALIDATION_GPUAV_VALIDATE_TRACE_RAY=0 \
  bash ./scripts/linux/run-ctest.sh --virtual-display --build-dir build --build-type Debug \
  -- --tests-from-file ../scripts/linux/gpu-av-goldens.txt --timeout 3600 --no-tests=error
```

Two of the layer's checks are off there. With the CI image's Mesa 26.2.4 and Vulkan SDK 1.4.363.1, llvmpipe crashes in the
code they add to a shader. `VALIDATE_TRACE_RAY` does it to every traced frame, and `POST_PROCESS_DESCRIPTOR_INDEXING`
together with `DESCRIPTOR_CHECKS` to a raster one. The checks of buffer addresses and descriptors stay on. The
cause is llvmpipe's: in a loop that no invocation runs any more, it still reads through a buffer address
([Mesa issue 16728](https://gitlab.freedesktop.org/mesa/mesa/-/issues/16728)). Turn both on again when the image's Mesa has
the fix. `VALIDATE_TRACE_RAY` also needs `DESCRIPTOR_CHECKS`: without it the layer itself reads through a null address.

The monthly run has a second step for the tests in `scripts/linux/gpu-av-no-descriptor-checks.txt`. It also sets
`VK_KHRONOS_VALIDATION_GPUAV_DESCRIPTOR_CHECKS=0`. Two kinds of test belong in that list:

- A test that draws with occlusion culling. The layer reports a false
  `VUID-vkCmdDrawIndexedIndirectCount-storageBuffers-06936` there. It keeps one record of the bound descriptor sets for the
  whole command buffer. A draw after the culling dispatch is then measured against the dispatch's buffers.
- A test that traces paths through the compute BVH. llvmpipe crashes in the code that the checks add to that shader.

On a graphics card: `Invoke-SyncValidation.ps1 -GpuAssisted`, with the same names in `-GtestFilter`, joined by `:`.

## A failed Vulkan call in the frame

Vulkan-Hpp runs without exceptions here, and its convenient overloads of `end()`, `reset()`, `waitIdle()`,
`acquireNextImageKHR()` and others stop the program on an error. Where the renderer handles the error, use
`ResultReturningCalls.hpp` or the pointer overload. `BuildIntegrity.CheckedVulkanCallsTakeTheOverloadThatReturnsTheirResult`
checks the source.

A frame whose command buffer fails is dropped, and the next one draws. Sixty dropped in a row end the run. To test such a
path, let one call fail with `ScopedDispatchFault.hpp`.

## Device loss: breadcrumbs and fault info

After `VK_ERROR_DEVICE_LOST` the log holds one block that says how far each frame came:

```text
Device loss breadcrumbs from VK_AMD_buffer_marker, each image's last submitted frame, oldest first:
  frame 812 (image 1): completed
  frame 813 (image 2): last completed none, first unfinished 'main > pathtracing' (started)
  frame 814 (image 0): not started
Device loss fault info: <the driver's description>
```

| The device offers | The block shows |
| --- | --- |
| `VK_AMD_buffer_marker` or `VK_NV_device_diagnostic_checkpoints` | The first pass that did not finish |
| `VK_EXT_device_fault` | The driver's reason and the address |
| None of them, as llvmpipe | The passes of each last frame |

The startup line `Device-loss diagnostics:` says what is on. The names are the frame's debug labels, so a new pass needs a
`ScopedCmdLabel`. Every idle wait goes through `waitForDeviceIdleOrEndRun`, and a test fails on a dropped result.

The program then builds the device again on the same adapter, once: the scene, the camera and the settings stay, as in
[a move to another device](async-model-loading.md#a-move-to-another-device). The status bar says that it happened. A second
loss within 600 frames, or a device that cannot be built, ends the run as a failure. The Rust viewer ends at the first
loss. `Integration.ALostDeviceIsBuiltAgainOnceAndASecondLossEndsTheRun` simulates both.

The device loss once seen on an RX 9070 XT and the filter that leaves its three tests out are in
[GPU golden testing](gpu-golden-testing.md#known-issue-path-tracing-on-the-large-dinosaur-mesh).
