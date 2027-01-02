# Changed (2027-01-02, the long path-traced tests draw less on riscv64)

- Nine path-traced tests take fewer samples and frames under QEMU, where the full ones ran into the five-hour limit. The limits
  they check are the same. Each was tried on five random streams and with deliberate faults
  ([table](../docs/source/gpu-golden-testing.md#the-riscv64-light-variant)).
- In every lane, warm-up frames before a path-traced test no longer trace paths, apart from the first.
- The denoiser test draws a sixteenth of the pixels with the same 512 samples. It still catches both faults that were
  tried, and it takes 30 seconds instead of 435.
