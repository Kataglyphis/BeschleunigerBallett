# Changed (2026-12-31, tests and builds follow the machine)

- `run-ctest.sh` runs as many tests at a time as cores and free memory allow. A GitHub runner keeps its four, and two in the
  full round; a 32-thread machine runs about 30 and 16.
- A pull request of the owner skips the x64 build when a signed local run proved the same files
  ([CI](../docs/source/ci.md#the-build-on-your-machine)).
- Each change writes its changelog entry as a file in `changelog.d/`, so pull requests no longer conflict in this file.
