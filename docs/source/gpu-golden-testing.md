# GPU golden testing

The `GoldenRender.*` and `Integration.*` suites in `Test/commit/VulkanEngine/` draw real frames on a GPU and check the
pixels. They catch what the CPU tests cannot: a broken render pass, barrier or device path.

| You want to | Read |
| --- | --- |
| Run them, or check a renderer change | this page |
| Write a new one, or know what one proves | [golden-tests-writing.md](golden-tests-writing.md) |
| Find a missing barrier, a bad read or a lost device | [gpu-validation.md](gpu-validation.md) |

## The verification loop for render/device changes

1. Build: `scripts/windows/Build-Windows-Container.ps1 -Configurations 'clangcl-debug'`. After a change to a `.ixx`
   interface or a header shared between modules, delete the build tree and add `-FreshContainer`; stale module files crash.
2. Run both suites on the host's GPU, [below](#running-them-on-the-host-gpu).
3. If the picture changes on purpose, also run the engine for ten seconds and search its output for validation errors.
4. If every test passes, the refactor draws the same frames.

<!-- golden-counts: defined=305 runnable=300 integration=92 total=392 excluded=3 -->

The line above this one is a marker that `BuildIntegrity.GoldenTestCountsInDocsMatchTheSuite` compares with the suite.

A shader change is cheaper: compile with `Build-SlangShaders.ps1` or `compile-slang-shaders.sh`, then run one golden. No C++
build is needed. The compiled shaders are not in git, so a fresh clone compiles them once
([shader build](shader-build-pipeline.md)).

## They skip without a GPU

The Windows container has no GPU, so the suites report *skipped* there. A green container build proves that the code builds
and the CPU tests pass, not that a frame is right. With `KATAGLYPHIS_REQUIRE_GPU=1` a missing GPU fails instead.

Every GPU test starts with `SKIP_WITHOUT_GPU()` from `GpuTestGuard.hpp`. One that opens its own device without a window uses
`SKIP_WITHOUT_HEADLESS_DEVICE`.

## Running them on the host GPU

General procedure: [Windows GPU test runs](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/windows-gpu-test-runs.md).
The container build puts the test program into the working tree. Start it from the repository root:

```bash
./build-clangcl-debug/commitTestSuite.exe --gtest_filter='GoldenRender.*:Integration.*'
```

From another folder it cannot find the shaders and crashes in `vkCreateShaderModule`. The scenes must be there too
([Scenes](getting_started.md#scenes)).

### On a Linux host with an NVIDIA GPU, in the image

```bash
nerdctl run --rm --user 0:0 --device nvidia.com/gpu=all \
  -e VK_ICD_FILENAMES=/etc/vulkan/icd.d/nvidia_icd.json \
  -e ASAN_OPTIONS=protect_shadow_gap=0:detect_leaks=0 \
  -v "$PWD:/workspace" -w /workspace ghcr.io/kataglyphis/kataglyphis_beschleuniger:latest-amd64 \
  bash -lc "bash ./scripts/linux/run-ctest.sh --virtual-display --build-dir build -- -R '^(GoldenRender|Integration)\.'"
```

- `nvidia-ctk cdi generate` writes the device description once per host.
- `VK_ICD_FILENAMES` hides the CPU device, so a pass can only come from the GPU.
- The ASan build needs both options: the driver uses ASan's address range and leaks a little at exit.

### What a switch costs on your GPU

Three disabled tests time the switches. They print medians and compare no picture:

| Test | Times |
| --- | --- |
| `GoldenRender.DISABLED_SwitchSweepTimesEachOpenDefaultOnThisDevice` | SSAO, levels of detail, occlusion culling, traced shadows and AO |
| `GoldenRender.DISABLED_TracedSweepTimesBothTraversalsAndTheLampDraws` | both traced modes over both traversals, the particles |
| `GoldenRender.DISABLED_PlacesSweepTimesRecordsAgainstAnInstancedDraw` | a culled record against an instanced place |

Run them with `--gtest_also_run_disabled_tests`, in a build without sanitizers if you can.

- A driver slows a card that is half idle. So `ClockBallast.hpp` adds a load to each frame.
- The first two tests fail if that load's time moves by more than 5 %.

On an RTX 2080 the forward path's SSAO prepass pays for itself. LanternMarket took 5.19 ms without SSAO. With it, it took
4.14 ms. Sponza took 0.54 and 0.55 ms. The shadow cubes took 0.05 ms of LanternMarket's frame.

## Known issue: path tracing on the large dinosaur mesh

On an RX 9070 XT, path tracing this mesh once lost the device. The cause is fixed and the tests pass on llvmpipe; the
confirmation on that card is open in [`BACKLOG.md`](../../BACKLOG.md). To leave the three tests out there:

```bash
--gtest_filter='GoldenRender.*:Integration.*:-GoldenRender.PathTracingAccumulatesAndConverges:GoldenRender.GuiInputSweepNeverCrashesOrLosesTheDevice:Integration.RenderModesSelectableInGui'
```

## Linux CI runs them on llvmpipe

The family image has llvmpipe, a Vulkan device on the CPU with ray tracing. The `clang-tests` job runs the suites on x64
and arm64, about 55 minutes on a runner. The same locally:

```bash
bash ./scripts/linux/run-ctest.sh --virtual-display --build-dir build --build-type Debug
```

`--virtual-display` must come first. It starts Xvfb, requires a GPU, switches on synchronization validation, and fails the
run on any skipped golden. A test that cannot run there must be excluded by name.

- **A pull request leaves out the slow goldens** that `scripts/nightly-tests.txt` names
  ([the rule](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/quick-and-full-tests.md)). The nightly run and a release run them all.
  The slowest, `GuiInputSweepNeverCrashesOrLosesTheDevice`, has the job `gui-sweep`. A new golden over 20 s belongs on the list.
- Xvfb needs `-noreset`. Without it a window that opens during its reset fails with `GLFW Error 65550`.
- The vector width stays 256 (`LP_NATIVE_VECTOR_WIDTH`, set by the image). At arm64's native 128 bits this Mesa crashes while
  it builds acceleration structures.
- Only llvmpipe is loaded (`VK_LOADER_DRIVERS_SELECT`), since other drivers on a runner leak while they search for a card. The
  suite carries its own suppressions for libX11's leaks in `lsanSuppressions.cpp`.
- llvmpipe is not a graphics card. After a render or device change, run the loop above on a real one.

## Windows CI runs them on lavapipe

`scripts/windows/Invoke-LavapipeTests.ps1` runs the Release suite on the runner, outside the container, for x64 and arm64. It
installs lavapipe and the Vulkan loader at the hub's versions, checked by SHA-256, and starts each test in its own process. A
failure, a skip or no pass fails the step.

- Two tests run at a time, as on Linux, and share the cores. `-Jobs 1` runs one.
- A test prints its output whole when it ends. It may take 3000 s, twice the limit on Linux.
- Tests that raise a window or take the cursor run alone and first. `$aloneTests` names them, and a Pester case checks it.
- **Logs** of each test lie in `logs/lavapipe/<run>/`. They are uploaded after a failure.
- **A crash** prints `kataglyphis-crash:` lines with the frames and writes a minidump, uploaded with the program and its PDB.
  `llvm-symbolizer --obj=commitTestSuite.exe` names a frame.
- The driver is registered in the registry, because an elevated process ignores `VK_DRIVER_FILES`.
- The harness pins the scene and the camera. Release and Debug builds otherwise open different ones.
- The script enlarges the runner's desktop, since Windows shrinks a window that does not fit. It never does so on a
  workstation.

## The riscv64 light variant

Under QEMU one path-traced frame takes minutes. `scripts/linux/run-riscv64-tests.sh` therefore sets
`KATAGLYPHIS_PT_GOLDEN_VARIANT=light`, and four tests gather fewer frames. Every other lane runs `full`.

| Test | Frames, full and light |
| --- | --- |
| `PathTracedMaskCardShowsItsCutout` | 60 and 8 |
| `AddedModelAppearsInPathTracing` | 60 and 8 |
| `PathTracingPassesTheWhiteFurnaceTest` | 8 and 4 per card, 80 and 40 for the rig |
| `PathTracingAntiAliasesGeometricEdges` | 80 and 25 |

The limits are the same for both. Each was set so that the light variant passes on five random streams and still fails when
the property is broken. Check both again before you change a frame count. To run them on your machine:

```bash
KATAGLYPHIS_PT_GOLDEN_VARIANT=light bash ./scripts/linux/run-ctest.sh --virtual-display \
  --build-dir build -- -V -R '^GoldenRender\.(PathTracedMaskCardShowsItsCutout|AddedModelAppearsInPathTracing|PathTracingPassesTheWhiteFurnaceTest|PathTracingAntiAliasesGeometricEdges)$'
```

## One IBL bake per run

Each GPU test is its own process and would bake the sky's light maps again, up to two minutes under QEMU.
`KATAGLYPHIS_IBL_CACHE_DIR` names a folder where the first bake is kept and the others load it. The key covers every input, and
a damaged file is ignored. The CI scripts give each run a fresh folder; without the variable every test bakes.

## The two renderers' frames, compared

The C++ and the Rust renderer draw the same scene from the same view. Each frame needs enough contrast, lit pixels and grey
levels, and the Rust mean brightness must lie within 10 % of the C++ one. `GoldenMetrics.hpp` holds that verdict. The Linux
script then compares pixel by pixel (`RendererFrameVerdict.hpp`). At most 5 % may differ by over 24 levels. In
`difference.png` red marks a brighter Rust pixel and blue a brighter C++ one.

`--mode forward|deferred|raytraced|pathtraced` picks how both draw. CI runs `forward`. Path-traced frames hold 64 samples
per pixel. On lavapipe at most 0.01 % of Dinosaurs' pixels differ in any mode.

`--view FILE#NAME` (`-View` on Windows) draws both frames from a
[saved view](getting_started.md#saved-views-and-flights) instead: its camera and its sun. The mode stays the script's.
A relative path counts from the repository root. The golden takes the view from `KATAGLYPHIS_FRAME_VIEW`, as
`GoldenRender.DISABLED_DumpsFrameToPng` does.

| Where | How |
| --- | --- |
| Linux CI, both architectures | `scripts/linux/compare-renderer-pixels.sh --require-frames` |
| Windows | `Compare-RendererPixels.ps1` (`-SkipCpp`, `-SkipRust`, `-ValidationOnly`) |

Exit code 0 is a pass, 1 a failed check, and 2 no frame at all, which is never a pass. CI uploads both pictures as
`renderer-frames-<arch>`. On arm64 the Rust half runs at 128-bit vectors and without Mesa's shader cache
([why](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/linux-cross-failures.md#llvmpipe-segfaults-at-one-vector-width-on-a-shader-cache-another-width-wrote)).

**The Rust suite alone:** `KATAGLYPHIS_REQUIRE_GPU=1 cargo test -p kataglyphis_webgpu_renderer`. Without the variable a test
without a GPU counts as `ok`.

## GPU pass budgets

`scripts/windows/Test-GpuTimingBudget.ps1 -HostProfile <name> [-Workload <name>]` compares a timing dump
(`KATAGLYPHIS_GPU_TIMING_JSON`) with `Test/perf/baselines/gpu-timing-budgets.json`. CI never judges it.

| Workload | Draws |
| --- | --- |
| `frame` (default) | The scene without auto exposure, bloom and SSAO |
| `post-chain` | The same with all of them |

- Each pass has a limit in milliseconds and a share of the frame. The share still names the slow pass when the whole host is slow.
- Exit code 1 is over budget or a missing pass, 2 a dump without measurements.
- A new host adds its entry from five dumps after a warm-up run. Each entry names its build: ASan makes llvmpipe's vertex work
  several times slower, so a Debug entry says nothing about a Profile build.

## Shared Slang kernels against one vector file

`Integration.SharedSlangKernelsMeetTheirVectors` runs OxidANT's test vectors
(`third_party/OxidANT/shaders/tests/vectors/*.json`) through the C++ engine and compares every number with its reference. A new
vector file needs no change here. Fewer than three files fail the test, and a kernel must use a local size of 1x1x1.
