# What CI runs

What each workflow runs, when it runs, and where to look when one is red. The family's trigger
rules, tokens, concurrency groups and release mechanism are the hub's:
[`branch-and-release-strategy.md`](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/branch-and-release-strategy.md)
and [`ci-build-triggers.md`](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/ci-build-triggers.md).
Reading and fixing CI status from a shell with `gh`:
[`github-cli-pipeline-monitoring.md`](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/github-cli-pipeline-monitoring.md).

## Tiers

CI runs in the family's three tiers
([nightly](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/branch-and-release-strategy.md#nightly)).

- Tier 1, a PR into `main`/`develop` and a push to `develop`: the gates, the script suites,
  `clang-tests` and the build of `gcc`. `clang-tests` starts with the format check. It is the only build that runs
  the GPU suites and Kompute, and it has a warm cache. It runs the [quick tests](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/quick-and-full-tests.md).
  `scripts/nightly-tests.txt` names the slow ones. They wait for the night.
- Tier 2, `nightly.yml` at 01:47 UTC, only when `develop` moved: the full Linux x64 round with every test, the
  mutation gates, the code quality report and Windows x64. It publishes the docs site, and its
  `Nightly verdict` grades the commit.
- Tier 3, a release candidate on `develop`: `release.yml` runs every lane, riscv64 included, and `fuzz.yml`; a fuzz
  finding stops the release. A push to `main` runs them only when its commit has no candidate.
- CodeQL: `codeql.yml` runs on Sundays at 03:47 UTC and on every push to `main`. It analyses
  `actions` and `c-cpp`.

`reusable-linux.yml`'s `full-round` input picks the tier. `linux-x64.yml` passes `false` for a PR and
a `develop` push. A called run carries its caller's event, so `release.yml`'s push to `main` gets
`true`. `mutation-gates.yml` and `code-quality-report.yml` keep their push and PR triggers for the
hub's consumer-lanes gate, but their job skips there.

## Lanes and triggers

A push or PR runs Linux x64's tier 1 and the gates. The other four platform lanes run on request. A commit
message with `[ci windows]` runs both Windows lanes, `[ci arm64]` both arm64 ones and
`[ci riscv64]` the riscv64 lane (`on-request.yml`). A lane's badge shows only its runs started by
hand. Linux x64 skips a docs-only commit through `paths-ignore` (`'**.md'`, `docs/**`).

| Lane | Workflow | Trigger |
| --- | --- | --- |
| Lint gates, with Ruff and ty, PowerShell, the lockfile audit, the Renovate entry point and the submodule pins | `lint-gates.yml`: one `uses:` of the hub's reusable lane, then the script suites (`script-suites: true`) | always, docs-only commits included; no `paths-ignore` |
| Security audit (osv-scanner over `uv.lock`, every finding, report only) | `security-audit.yml`: one `uses:` of the hub's lane | Mondays 07:50 UTC, by hand |
| Code quality measurements (`quality-report.sh` against the newest develop record; a regression is reported, an incomplete run fails) | `code-quality-report.yml`, with `quality-report: true` | nightly, by hand |
| Mutation gates | `mutation-gates.yml`: one `uses:` of the hub's lane | nightly, by hand |
| Coverage-guided fuzzing from a kept corpus | `fuzz.yml`: the hub's lane | Tuesdays and Fridays 04:17 UTC, by hand, before a release |
| Linux x86_64 tier 1 (`clang-tests` with the quick tests, format check, `gcc` build) | `linux-x64.yml` → `reusable-linux.yml` | push to `develop` minus docs-only commits, PR |
| Linux x86_64 full round (every job, packages on a clean host, docs) | `linux-x64.yml` → `reusable-linux.yml` | nightly, release, by hand |
| Linux x86_64 GUI input sweep (`gui-sweep`: the debug build, then only `GuiInputSweepNeverCrashesOrLosesTheDevice` on llvmpipe) | `linux-x64.yml` | beside the full round, or alone by hand with `gui-sweep` |
| Linux x86_64 GPU-assisted validation (`gpu-av`: the debug build, then the goldens of `scripts/linux/gpu-av-goldens.txt` on llvmpipe, GPU-AV on; monthly every GPU test, those of `gpu-av-culling-tests.txt` without descriptor checks) | `linux-x64.yml` | Sundays 03:17 UTC and the 2nd of a month 03:47 UTC, or by hand with `gpu-av` or `gpu-av-all`; skips the lane's push jobs |
| Windows x64 ([below](#the-windows-x64-lane)) | `windows-x64.yml` → the hub's `container-ci-windows.yml` | nightly, on request or by hand |
| Linux ARM64 (no docs site: the docs steps need `runner == 'ubuntu-26.04'`) | `linux-arm64.yml` → `reusable-linux.yml` | on request or by hand |
| Linux riscv64 ([below](#the-riscv64-lane)) | `linux-riscv64.yml` → the hub's `container-ci-riscv64.yml` | on request or by hand; all GPU shards on the first Saturday of a month, two of them on the others, and on dispatch with `gpu-tests` |
| Windows ARM64 ([below](#the-windows-arm64-lane)) | `windows-arm64-cross.yml` → the hub's `container-ci-windows.yml` | on request or by hand |

- The lint gates and the pin check are workflows of their own, not jobs in a build lane. As jobs
  they inherited their host's `paths-ignore`, so a docs-only push got no secret scan and a gitlink
  moved beside a docs page got no pin check.
- To re-run a lane at the branch tip without a commit, dispatch its workflow (`workflow_dispatch`).
  That is also how a docs-only fix that a suite pins gets tested, since `paths-ignore` skips it.
- Workflow file and display names follow the family convention
  ([adopting § Workflow file names](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/adopting-in-a-new-project.md#workflow-file-names-and-display-names)).
  Keep the job ids when renaming a workflow: branch protection matches the check-run names.
- No lane has a hardware GPU. The Linux `clang-tests` job (both arches) runs the GPU suites and
  synchronization validation on llvmpipe, both Windows lanes on lavapipe on the runner
  ([`gpu-golden-testing.md`](gpu-golden-testing.md)).

## The release

Every push to `main` releases `VERSION.txt`'s version
([the hub's release](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/branch-and-release-strategy.md#the-release)).
It publishes the files that a green candidate of the same commit built on `develop`
([how](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/release-build-once.md)). Without a candidate
it runs every lane first.
`release.yml` calls the hub's
[`release-publish.yml`](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/branch-and-release-strategy.md#the-reusable-release-workflow)
twice: the version check before the lanes, and the job that collects every lane's packages with the
hub's `collect-release-assets.sh` and tags. Its `collect:` block holds this repo's options. Raise
`VERSION.txt` first. Then write its `CHANGELOG.md` section from `changelog.d/`, and build the candidate:

```bash
python3 third_party/ANTfrastructure/docs/scripts/changelog_entries.py join --version "$(cat VERSION.txt)"
gh workflow run release.yml --ref develop -f candidate=true
```

When it is green, the owner moves `main` to exactly that commit by fast-forward. The candidate publishes the
docs site. Only the lanes build it. `-f dry-run=true` runs the same lanes and keeps nothing for `main`.

## The job bodies are the hub's, at `@develop`

The workflows here are mostly wiring. The steps come from ANTfrastructure's composite actions
(`prepare-linux-ci-host`, `run-in-linux-container`, `compiler-cache-restore`,
`compiler-cache-save`, `clean-host-package-check`, `requested-lanes`, `run-pester-suite`,
`retry-disk-refusal`) and reusable workflows (`lint-gates.yml`,
`container-ci-windows.yml`, `container-ci-riscv64.yml`, `build-docs.yml`, `fuzz.yml`, `security-audit.yml`,
`code-quality-report.yml` and others), resolved at its `develop` branch; `main` lags it.

- There is no pin: a push to the hub's `develop` changes this repo's CI on the next run. That is
  why a change spanning both repos pushes ANTfrastructure first
  ([AGENTS.md § 2](../../AGENTS.md#2-what-antfrastructure-owns--links-only)).
- A lane failing in a step whose `uses:` points at ANTfrastructure is defined there: read that
  action or workflow.
- `retry-disk-refusal.yml` re-runs a job of the Linux x64, on-request, nightly or release run that
  `prepare-linux-ci-host` refused for disk, and nothing else
  ([the action](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/.github/actions/README.md#retry-disk-refusal)).

## The Linux jobs

`linux-x64.yml` and `linux-arm64.yml` both call `reusable-linux.yml`, so a fix to one lane reaches
the other. Every job pays 6-9 minutes of host prologue (disk cleanup and the image pull) before it
builds, so each architecture runs eight jobs. Tier 1 runs `clang-tests` and `gcc`
([§ Tiers](#tiers)):

- `clang-tests`: the clang debug build and ctest, in two jobs. Each builds the same tree and runs a share of the tests.
  The shares take equally long by the seconds in `scripts/nightly-tests.txt`
  ([how](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/quick-and-full-tests.md#share-the-tests-between-jobs)).
  The first job writes the cache, which holds OxidANT's crates too. The GPU suites run on llvmpipe under Xvfb
  (`run-ctest.sh --virtual-display`). Cores and free memory set how many run at a time. A GitHub runner takes four, and
  two in the full round. A skipped GPU test fails the run, and so does one that logs `SYNC-HAZARD` or `VUID-`
  (the hub's `--fail-on-log-pattern`).
  The GUI input sweep has its own job. This job alone runs `BuildIntegrity`, whose tests read sources and need
  one compiler; `StructLayout` asks the compiler, so every job runs it. This job alone builds `Src/KomputePlayground`
  ([below](#rust-and-kompute-in-the-linux-jobs)).
- `gcc`: the GCC build, its CPU tests and coverage (Codecov's `gcc` flag). Tier 1 runs the build
  alone: GCC refuses module setups that clang accepts. It builds there without ASan, UBSan and coverage,
  which only a test run reads. The full round builds with all three.
- `sanitizers`: ASan, then TSan. The fuzz seeds run in the ASan ctest. It empties the compiler-cache directory
  between the halves, so `X64-clang-asan` and `X64-clang-tsan` stay apart.
- `static-analysis`, in two jobs. `analysis` runs the clang-format check
  (`run-static-analysis-format.sh --only-format-check`), one `linux-debug-clang` build for coverage (Codecov's
  `clang` flag) and the analyzers, then the renderer pixel comparison. The scan-build step builds a tree of its own.
  `rust` runs the OxidANT tests and lints. One job for both came close to its limit of two hours. Cargo builds with line
  tables only and no incremental caches, as in OxidANT's own lane. Otherwise the build fills the runner's disk.
- `profiling`: the clang profiling build and its benchmarks, then the gcc ones.
- `release`: the release build and packages; the hub's `verify-elf-hardening.sh` checks the program in the .deb,
  the tarball and the AppImage. On x64 it also builds the docs site and the
  wasm demo ([below](#the-docs-site)).

Each part after the first runs whatever the one before did (`if: !cancelled()`) and checks its
own build's outcome, so a red step still names the check that failed. Dispatching `linux-x64.yml`
or `linux-arm64.yml` with `split-jobs` runs each merged job as a matrix of its parts
(`asan`/`tsan`, `clang`/`gcc`, and on x64 `release`/`docs`) through
the same steps. A push runs the merged jobs, whose matrix is the single part `all`.

- The two GCC builds of the full round pass `--mb-per-job 6500`, two jobs on a 16 GB runner: at the default 4000
  they ran three and the runner was killed in the engine's module units. Tier 1's lighter build passes 3500 and runs four.
- `compare-renderer-pixels.sh --require-frames` grades both renderers' Dinosaurs frames on llvmpipe.
  llvmpipe is always there, so a failed capture or a missing frame fails the step
  ([the two renderers' frames](gpu-golden-testing.md#the-two-renderers-frames-compared)).
- The arm64 GNU jobs stopping at configure with `Could NOT find X11 (missing: X11_X11_LIB)` is an
  image defect, not this repo's: the arm64 image's GCC prints no multiarch triplet, so CMake never
  searches `/usr/lib/aarch64-linux-gnu` (the hub's backlog CON8).

### The build on your machine

`prove-lane.sh` runs the tier 1 jobs of `linux-x64.yml` in the CI image and signs a receipt. GitHub finds it and skips the
build. On a busy machine it starts nothing. The hub describes it in
[Lane receipts](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/lane-receipts.md).

```bash
git merge origin/develop
bash third_party/ANTfrastructure/linux/scripts/prove-lane.sh --push
git push
```

A branch that changes `.github/` always builds on GitHub.

### Rust and Kompute in the Linux jobs

- **Tests.** The `static-analysis` job runs `scripts/linux/run-cargo-tests.sh` over the whole
  OxidANT workspace on both arches. The hub's `cargo_test.sh` runs `cargo test --all`, which
  overrides a `-p`. The script forwards its arguments, and CI passes `--no-fail-fast`, so a crashed test
  binary no longer hides the binaries after it. It runs under Xvfb with `KATAGLYPHIS_REQUIRE_GPU=1`, as OxidANT's own lane
  does, so a GPU test that finds no lavapipe fails instead of skipping. The variable's readers are
  the renderer's and `kataglyphis_gui`'s headless devices and the CLI's GUI test, which also needs
  `KATAGLYPHIS_REQUIRE_GST`.
- **arm64 vector width.** The script sets `LP_NATIVE_VECTOR_WIDTH=128` on arm64. The image's 256
  serves this repo's BVH builds, but LLVM's AArch64 JIT aborted OxidANT's renderer tests on it about
  one run in five (`LLVM ERROR: Do not know how to split this operator's operand!`).
- **Lints.** `scripts/linux/run-cargo-lints.sh` runs the hub's `cargo_fmt_clippy.sh`:
  `cargo fmt --all --check` plus `cargo clippy --all-targets -- -D warnings`, at OxidANT's own
  scope (`--workspace --locked`; OxidANT has no Cargo features). A pin OxidANT's lane passed
  therefore passes here, and an edit to any crate from this tree gets a test and lint signal before
  the submodule is pushed.
- **Kompute.** `clang-tests` configures with `-DKATAGLYPHIS_BUILD_KOMPUTE_PLAYGROUND=ON` and runs
  `KomputePlayground.ArrayMultiply` on llvmpipe with the other suites. Every other build leaves the
  option OFF, so none of them fetches Kompute's `fmt`. The playground exits 1 on any validation
  warning or error, sync hazards included: Kompute's own `VK_EXT_debug_report` callback logs them at
  debug level without the id the `SYNC-HAZARD|VUID-` scan needs. Kompute comes from the
  `third_party/KOMPUTE` submodule and keeps exceptions on: its headers throw, and the playground
  links neither `myproject_options` nor its `-fno-exceptions`. The SDK's `glslangValidator`
  compiles its GLSL shader into the build tree.

## The Windows x64 lane

`windows-x64.yml` is a thin caller of the hub's `container-ci-windows.yml`. Its container half is
`scripts/windows/Invoke-WindowsLane.ps1`, which a local container run executes too:

- `Build-Windows.ps1 -Configurations clangcl-debug,clangcl-profile,clangcl-release`, with the
  clang-format gate and the warning census (`-WarningCensus`).
- The CPU-only suites (the GPU suites excluded by name), `compileTestSuite.exe`, the perf suite
  (`perfTestSuite.exe` from the repo root, as ctest's `perf_suite_runs`), `fuzzTestSuite.exe` over its seeds
  (ten minutes at most), and the renderer timing and pixel comparisons in validation-only mode.
  A comparison exits 2 when it found nothing to check: a warning on a GPU-less runner, never a pass.
- Every check after the build runs, and the lane fails if any did.
- `-StageTests` leaves the Release commit suite in `dist/windows-x64-tests`, which the hub uploads.
- The `gpu-suites` job runs its GPU suites on lavapipe, in three parts at once (`Invoke-LavapipeTests.ps1 -Part`). Each
  part runs two tests at a time.
- `KATAGLYPHIS_VULKAN_VALIDATION` is set there and the layer is staged beside the suite.
- The hub then installs the MSI, the MSIX and the setup on the runner. Each must pass `--check_resources`
  ([the check](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/windows-installed-package-check.md)).
- The WebDAV credentials and `MSIX_CERT_PASSWORD` reach the container through the hub's
  `CONTAINER_SECRET_ENV` secret, as an `--env-file`; `Build-Windows.ps1` reads them from the
  environment. `KATAGLYPHIS_CI_HAS_GPU` comes from the repository variable through `container-env`.
- The product is `dist/windows-x64`: the portable bundle with its DLL closure (the hub's
  `New-PortableBundle` over `Get-ProductDllSearchPath`), the MSI, ZIP and NSIS installer, and the
  MSIX, which packs that bundle. It uploads as `BeschleunigerBallett-windows-x64`.
- `BuildIntegrity`'s three Windows-list tests read the lane script, not the workflow. The job's
  check-run name is `Build, test, package (x64) / build (amd64)`.
- `BM_RecordCommands*` needs a display and a Vulkan device, so on every lane it reports `skipped`
  through `SkipWithMessage`, which the perf gate does not count; a benchmark reporting
  `error_occurred` fails the lane.
- The `pester-tests` job runs `scripts/windows/tests/` with a pinned Pester 6.2.0, plus the hub's
  `Repo.GeneratedArtifacts.Tests.ps1` over the pathspecs in `scripts/windows/generated-artifacts.txt`
  and its `CMakePresets.Integrity.Tests.ps1` over the presets.
  A wildcard ending in `/` matches nothing in git: write `**/__pycache__/*`.
  `Compare-PerfBaseline.Tests.ps1` allocates its fixture with the hub's `New-TestDir` and releases
  it with `Remove-TestDir` in `AfterAll`; keep the cleanup suite-scoped.
- The hub's own Pester suites (`third_party/ANTfrastructure/windows/scripts/tests/Invoke-Tests.ps1`) fail without Pester >= 5:
  `Install-Module Pester -MinimumVersion 5.7 -Scope CurrentUser -Force -SkipPublisherCheck`. The
  hub's CI runs them too, so a break there shows without this repo's Windows lane.

Both Windows callers check out direct submodules only: the build reads OxidANT's checked-in
sources and needs none of ANTfrastructure's cyclic documentation submodules.

## The Windows ARM64 lane

The lane cross-builds on an amd64 runner, then runs on `windows-11-arm`. The image, the arch gate
over `dist/windows-arm64`, the upload and the run job are the hub's
([`windows-cross-builds.md` § Consumer cross lanes](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/windows-cross-builds.md#consumer-cross-lanes-container-ci-windowsyml)).

`Build-Windows.ps1 -TargetArch arm64 -Configurations clangcl-release,clangcl-profile,clangcl-debug -SkipPerfTests`
runs in the family image's arm64 bundle (`:winarm64`). On a cross build it:

- refuses every other configuration, since the presets pin x64;
- builds clangcl-profile only with `-SkipPerfTests` (its benchmarks cannot run on the amd64 host),
  into `build-clangcl-profile-arm64`, for `-StageTests` to stage `perfTestSuite.exe`;
- builds clangcl-debug into `build-clangcl-debug-arm64`, for `-StageTests` to stage the Debug (ASan)
  suite, and Release into `build-clangcl-release-arm64`;
- configures with the hub's `Get-CrossConfigureArgs -Corrosion -Vulkan`, so Corrosion targets
  aarch64 and FindVulkan takes Lib-ARM64/vulkan-1.lib (not in the tree) instead of the x64 `Lib`;
- writes `dist/windows-arm64`: the portable bundle (the install tree plus its DLL closure), the
  `aarch64` MSI and ZIP, and the arm64 MSIX (manifest token `__MSIX_ARCH__`).

On `windows-11-arm` the commit suite runs whole, in two halves:

- **Staged tests.** `-StageTests` builds the Release commit and fuzz suites with
  `KATAGLYPHIS_RELEASE_TESTS` and stages it in `dist\windows-arm64-tests` with compiled and
  local Slang sources, OxidANT's pinned sources at their canonical `third_party` path, and test
  models (`Dinosaurs` included, which two `ObjParseUnit` tests parse). The hub's run job runs
  `tests.json` through its `Invoke-StagedTests.ps1`: the CPU suites (the commit suite minus the
  GPU suites and the source-reading `BuildIntegrity.*` checks), `perfTestSuite.exe` as an
  `exitcode` entry, and the Debug (ASan) suite. Its `/MDd` CRT and `ucrtbased.dll` come from the
  runner's own VS and SDK, since neither is redistributable. Every gtest entry carries an empty
  `allowed_skips`, so a skipped test fails the run, named.
- **GPU suites.** This repo's `gpu-suites` job checks the repo out, puts the staged shaders in it
  and runs the Release suite's GPU suites on lavapipe plus the source-reading `BuildIntegrity.*`
  checks through `Invoke-LavapipeTests.ps1`. It is separate because the hub's job stops at 30
  minutes. Three parts run beside each other, as on x64. One job reached its limit of 150 minutes
  after 274 of 597 tests. Keep fresh per-test JSON and stdout/stderr under the ignored `logs/lavapipe/`; the lane
  uploads them on failure with any Windows crash dump (only when one exists) and fails the upload
  when the evidence files are missing.
- **Shader staging.** The cross build snapshots pinned OxidANT WGSL before compiling, clears mapped
  combined outputs, compares every new output to that snapshot, and stages them with both source
  trees. The ARM host compares all mapped outputs and sources by content, because downloaded
  artifact and checkout mtimes are unrelated. The local single-tree mtime guard stays active.
- **Loader.** The engine imports `vulkan-1.dll`, which a device gets from its GPU driver and the
  GPU-less runner lacks. So the run job borrows the Khronos loader from LunarG's arm64 runtime, pinned by
  hash; the bundle never ships it. `BeschleunigerBallett.exe --version` and `--check_resources` then run
  in the bundle and in the installed MSI, MSIX and setup.
- The hub's `Hardening.cmake` links `/CETCOMPAT` on x64 only.
- The image's runtime bundle as a whole (GStreamer, WebRTC, HailoRT, the Python wheels) is the
  hub's to gate, in its own `windows-arm64.yml`. An image defect the renderer never touches cannot
  turn this lane red.

## The riscv64 lane

Cross-built on amd64, tested under QEMU
([`riscv64-cross-test-lanes.md`](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/riscv64-cross-test-lanes.md)).
`linux-riscv64.yml` is one `uses:` of the hub's `container-ci-riscv64.yml`. Its container half,
`scripts/linux/run-riscv64-tests.sh`, calls `riscv64_cross_env`, precompiles the Slang shaders on
the host, builds the `linux-riscv64-cross` preset (Debug,
`Rust_CARGO_TARGET=riscv64gc-unknown-linux-gnu`) and runs ctest.

- **What a request runs:** the CPU tests, against the image's riscv64 Vulkan loader, GLFW and Rust
  cxx bridge (about 32 min end to end). The GUI input sweep is excluded everywhere and two goldens
  are disabled.
- **No sanitizers, coverage or cargo suite.** The cross clang has no riscv64 compiler-rt. So the preset
  turns ASan and UBSan off, and the fuzz suite runs its seeds in unit mode. OxidANT's own riscv64 lane
  tests its crates.
- **The Vulkan hook is off.** `source_vulkan_env` would source the x86_64 SDK's `setup-env.sh` and
  undo `riscv64_cross_env`'s `/opt/vulkan/active` paths.

### The GPU shards

Under QEMU a raster golden costs 11-24x its x64 time, a cloud golden 22-28x and a path-traced one
32-200x. One path-traced frame on the shadow rig takes up to about 190 s, and about 360 s on the
slowest runners. The GPU suites take about 200 runner hours. So they run in shards on a schedule,
never on a push.

- **Triggers.** A `schedule:` (Saturdays 01:43 UTC) or a dispatch with `gpu-tests` skips the CPU job
  and starts one job per shard, at most five at a time, so pull requests keep the other runners. The
  first Saturday of a month runs every shard, the others run `sample`: one raster shard and one of
  the rest, the next of each every week. A dispatch's `only-shards` takes names separated by commas,
  or `sample`, and an unknown name fails before any shard starts.
- **The list has one home:** `run-riscv64-tests.sh --list-gpu-shards` prints the matrix, and
  `RISCV64_GPU_SHARD` picks the shard inside the container. An unknown shard name stops before the
  build, and `ctest --no-tests=error` fails a shard whose filter matches nothing.
  `RISCV64_GPU_SHARD=all` is the serial lane (CPU suites, then every GPU test), for a local host.
- **The shards:**
  - `raster-1` to `raster-32`: every GPU test in no other shard; 180 min per test. They split by the
    seconds in `scripts/nightly-tests.txt`, as the x64 shares do. With eight shards, run 53231512586
    was cut off at 360 min. About a third of its tests were done.
  - `clouds`: the cloud goldens; 150 min per test.
  - one solo shard each, 300 min, for the heavy path-traced tests (eight of the ten
    `GoldenRender.PathTracing*`, `PathTracedMaskCardShowsItsCutout`,
    `PathTracedMetalCardReflectsTheSkyAndTheSun`, `AddedModelAppearsInPathTracing`,
    `ReloadedModelIsVisibleInPathTracing`). `RaytracingFrameSkipsTheRasterPass`, the costliest
    ray-traced one, has one too. So has `SsaoLeavesACornerTheLightThatRaysFind`: it casts its reference
    rays on the emulated CPU.
- **How a shard runs.** `Integration.` and `GoldenRender.` run serially (`-j1`) under `xvfb-run`
  with the `libkata_fp16_helpers.so` `LD_PRELOAD`, built from `scripts/riscv64/fp16_helpers.c`:
  riscv64 glibc lacks the fp16 conversion helpers llvmpipe's ORC JIT calls. The shard re-runs the
  script's `--gpu-ctest` branch, which runs ctest through the hub's `ctest_run_main` with
  `--fail-on-skipped "${CTEST_GPU_SUITES}"`, so a skipped GPU test fails the shard
  (`BuildIntegrity.LinuxGpuRunsFailOnASkippedGpuTest`). A shard log's `cannot be preloaded` lines
  are noise from that step's x86_64 tools; the riscv64 test loads the shim. The tests share one IBL bake
  through a fresh `build-riscv64/ibl-cache` ([§ One IBL bake per run](gpu-golden-testing.md#one-ibl-bake-per-run)).
- **Build and cache.** Each shard cross-builds for itself (23-33 min before ctest), because the
  hub's lane takes no build artifact. The shards restore the push lane's `riscv64-clang-debug`
  cache and, off a push, never save it. The CPU and GPU runs sit in different concurrency groups,
  so a push cannot cancel the scheduled run.
- **Sizing a ceiling.** A ceiling has to assume about 190 s a path-traced frame, so 300 min hold
  about 90 frames. The runner decides where in the range a run lands: a frame took 0.23-0.27 times
  that runner's own ninja build. A golden that path-traces many frames needs a solo shard or a light
  variant.

### The light variant

Four path-traced goldens render too many frames for the slowest runners, so on riscv64 they
accumulate a shorter history and keep their thresholds. `run-riscv64-tests.sh` exports
`KATAGLYPHIS_PT_GOLDEN_VARIANT=light` for the GPU suites and runs ctest with `-V`; each of the four
logs the variant it ran, and no other lane sets it.

| Shard | Frames, full → light |
| --- | --- |
| `PathTracedMaskCardShowsItsCutout` | 133 → 21 |
| `AddedModelAppearsInPathTracing` | 133 → 21 |
| `PathTracingPassesTheWhiteFurnaceTest` | 86 → 46 in the rig, plus 41 → 25 lone-card frames at 4 spp, and one-segment placement frames (2 in the rig, 4 on the card) |
| `PathTracingAntiAliasesGeometricEdges` | 87 → 57 |

The measurements behind each depth, with a negative control per test:
[`gpu-golden-testing.md` § The riscv64 light variant](gpu-golden-testing.md#the-riscv64-light-variant).

## The docs site

The x64 `release` job builds it, and the hub's `build-docs.yml` checks and publishes it. The job
generates the Doxygen XML, runs `scripts/linux/docs-build-web.sh`, which builds
[the WebGPU demo](webgpu_demo.md) too, and uploads `docs/build/html/` as the `bb-docs-site` artifact. `linux-x64.yml`'s `docs` job
(`needs: build-x64`, `if: !cancelled()`, so a red test elsewhere does not hold the site back) calls
`build-docs.yml` with `artifact: bb-docs-site` and `publish-timeout-minutes: 90`: the demo's large
`Colosseum-web.glb` does not finish in the default 30, and a cut-off upload saves no sync state.

- The hub adds its `.htaccess` and 404 page, and a dead internal link or anchor fails the job
  (`verify_site_links.py`).
- The nightly run of `develop` uploads it (`publish-on-schedule: true`). So does a release candidate, or any run
  started by hand on `develop` or `main` (`publish-on-dispatch: true`). A push to `main` that runs the lanes does too.
  Pull requests and other branches never upload. The `SERVER`, `USERNAME` and `PW` secrets map onto
  its `FTP_*`.
- `release.yml` downloads every artifact of its run; the hub's collector skips both uploads of the
  site (`*-docs-site`, `docs-site-*`).
- A docs-only commit publishes with the next nightly run.

The workflow and its inputs:
[`docs-sites.md`](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/docs-sites.md).
Building the site and the WebGPU demo locally:
[`documentation_workflow.md`](documentation_workflow.md).

## Lint gates

`lint-gates.yml` pulls no image and builds nothing (about 2 min). It catches what the rest of CI
cannot: `yaml.safe_load` proves a workflow is valid YAML, not valid Actions, and a bash quoting or
undefined-function bug only surfaces when that line runs, an hour into a gcc build.

- **`lint`** is one `uses:` of the hub's reusable lane, with `submodules: 'recursive'`. The gates' switches stand in the
  `[lint-gates]` table of `quality-report.toml`, which CI, the hooks and a run by hand all read. `agents-drift` holds
  `AGENTS.md` to the template's six sections. Section 1 names each `Src/` module. Section 5 names each workflow and the
  program. `workflow-conventions` enforces all four of the hub's conventions.
- The small checks run in the same job ([one lint job](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/one-lint-job.md)).
  A new HIGH or CRITICAL advisory in a lockfile, a wrong submodule pin or a broken Renovate entry point fails it.
  Ruff and ty only report.
- For PowerShell, `powershell-analyzer-strict: false` keeps the `$WebDavPassword` analyzer finding advisory, and
  `powershell-strict: false` only reports complexity. Parser and AST-trap failures stay fatal.

One command, the same one CI runs:

```bash
bash ./scripts/linux/run-in-container.sh bash ./scripts/linux/run-lint-gates.sh   # the always-on gates, then the ratchets
```

The wrapper hands this repo's root to the hub's `third_party/ANTfrastructure/linux/scripts/run-lint-gates.sh`, which owns the
gates, their pinned binaries and their contracts
([`code-quality-tooling.md`](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/code-quality-tooling.md#the-scan-root-contract)).
The always-on gates are shellcheck, shell line endings, actionlint with the CI image refs, gitleaks,
ruff, shared-config drift, consumer pins, README length, README badges, doc prose, pattern limits and
mutation staleness; with the ratchets the run reports 13 gates. All gates run even after one fails.

- **README badges** holds the README's badges to the workflows in both directions, switched on by
  `readme-badges.allow`. A new or renamed workflow needs its badge in the same change; the only
  exemption is a `workflow_call`-only workflow such as `reusable-linux.yml`.

- **Mutation staleness** runs the hub's `verify_mutations.py --stale-check` over
  `scripts/linux/tests/sponza-mutations.json`: a recipe whose find text no longer matches its
  target exactly once turns `Lint gates` red, not only the mutation lane.
- **`ratchets`** adds `doc-links`, `large-files`, `doc-dupes --against-hub` and the `--root`
  measurement gates (stdout-returns, masked assignments, trailing conditionals, comment size, code
  size, complexity, dead functions, shellcheck warnings). Their freeze files sit at the repo root
  (`comment-size.allow`, `dead-functions.allow`, `trailing-conditional.allow`,
  `shellcheck-warnings.allow`, `large-files.allow`, `doc-dupes-hub.allow`). Each is two-way: a new
  offender fails, and so does a frozen row whose offender is gone. `doc-links` has no freeze file.
  `large-files` grades the index (blob sizes), so `core.autocrlf` does not change what it reads
  and an unstaged deletion does not hide a file.
- **The doc-link gate reads the submodules**, so a fresh clone needs `git submodule update --init`
  first.
- **Hooks.** Opt a clone in once:

  ```bash
  git config core.hooksPath "$PWD/third_party/ANTfrastructure/shared/linux/templates/git-hooks"
  ```

  The path is absolute because a linked worktree without the hub finds no relative hooks directory;
  the wrapper warns about one. The commit hook runs the wrapper with `--staged` (the large-file
  check, a secret scan and the shell line-ending check of the staged blobs), the push hook in full. The push
  hook then runs the script suites (`scripts/linux/pre-push-checks.sh`,
  [the hub's rules](https://github.com/Kataglyphis/ANTfrastructure/blob/develop/docs/test-tiers.md#a-consumers-script-suites)).
  Without the hooks every local run warns `core.hooksPath is unset`, and running the wrapper before
  a push is on you.
