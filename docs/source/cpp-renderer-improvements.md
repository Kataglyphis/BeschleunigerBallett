# Changing the C++ renderer

How to change `Src/GraphicsEngineVulkan` safely. What changed and when stands in
[`CHANGELOG.md`](../../CHANGELOG.md) and the git history.

<!-- commit-suite-test-count: 1459 -->

The marker above is the number of tests in `Test/commit/VulkanEngine/`. `BuildIntegrity` fails until it is right, so change it
together with a new test.

1. Change one thing per commit.
2. Add a test that fails without the change ([Writing golden tests](golden-tests-writing.md)).
3. Run the [verification loop](gpu-golden-testing.md#the-verification-loop-for-renderdevice-changes).
4. After touching barriers, passes or frames in flight, run the
   [synchronization validation](gpu-validation.md#synchronization-validation).
5. For speed, compare two timing dumps from the same build and host ([pass budgets](gpu-golden-testing.md#gpu-pass-budgets)).
6. Add an entry to `CHANGELOG.md`.

Before you fix something a list or comment claims, check that it is still true. Before you trust a test, check what it
compared on the day it was written.

## In progress

Nothing.

## Queued

Nothing. Open work stands in [`BACKLOG.md`](../../BACKLOG.md).
