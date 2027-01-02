# Changed (2027-01-02, the GCC build of a pull request uses all four cores)

- A pull request builds under GCC without sanitizers and coverage, because no test runs after that build. The smaller files
  let four compile at a time instead of two ([CI](../docs/source/ci.md#the-linux-jobs)). The nightly round builds with all of them.
