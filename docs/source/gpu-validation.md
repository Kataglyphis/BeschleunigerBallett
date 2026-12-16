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

Shaders read materials, vertices and indices through raw addresses, which no bounds check covers. With GPU-assisted
validation the layer checks each read and reports one outside every buffer as
`VUID-RuntimeSpirv-PhysicalStorageBuffer64-11819`. It does not see a read that lands in a neighbouring buffer.

The `gpu-av` job runs it on Sundays and on request over the tests in `scripts/linux/gpu-av-goldens.txt`. It doubles their time.
Locally:

```bash
VK_KHRONOS_VALIDATION_GPUAV_ENABLE=1 VK_KHRONOS_VALIDATION_GPUAV_SAFE_MODE=1 \
  bash ./scripts/linux/run-ctest.sh --virtual-display --build-dir build --build-type Debug \
  -- --tests-from-file ../scripts/linux/gpu-av-goldens.txt --timeout 3600 --no-tests=error
```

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

### Known issue: path tracing on the large dinosaur mesh

On an RX 9070 XT, path tracing this mesh once lost the device. The cause is fixed and the tests pass on llvmpipe; the
confirmation on that card is open in [`BACKLOG.md`](../../BACKLOG.md). To leave the three tests out there:

```bash
--gtest_filter='GoldenRender.*:Integration.*:-GoldenRender.PathTracingAccumulatesAndConverges:GoldenRender.GuiInputSweepNeverCrashesOrLosesTheDevice:Integration.RenderModesSelectableInGui'
```
