# Changed (2026-12-31, the Rust renderer tests have a job of their own)

- In the full round the Rust renderer's tests and lints run beside the static analysis, no longer after it. The one job took
  108 to 113 of its 120 minutes, and a cold compiler cache cancelled it.
- Those Rust builds keep line tables only and no incremental caches. OxidANT has grown, and its full debug build filled the
  runner's disk.
