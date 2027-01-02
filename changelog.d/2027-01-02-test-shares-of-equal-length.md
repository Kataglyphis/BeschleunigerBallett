# Changed (2027-01-02, a pull request waits less for its tests)

- The two test jobs of a pull request take equally long now. Every second test gave one of them 147 minutes of tests and the
  other 65 ([CI](../docs/source/ci.md#the-linux-jobs)).
- The tests that read the sources are built with `-O2` under clang. One of them took up to six minutes before.
- The debug build takes OxidANT's crates from the compiler cache, and compiles its shaders side by side.
