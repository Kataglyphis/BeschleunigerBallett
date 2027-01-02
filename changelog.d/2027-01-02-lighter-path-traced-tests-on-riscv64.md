# Changed (2027-01-02, the long path-traced tests draw less on riscv64)

- Nine path-traced tests take fewer samples and frames under QEMU, where the full ones ran into the five-hour limit. The limits
  they check are the same. Each was tried on five random streams and with deliberate faults
  ([table](../docs/source/gpu-golden-testing.md#the-riscv64-light-variant)).
- In every lane, warm-up frames before a path-traced test no longer trace paths, apart from the first.
- The denoiser test draws a sixteenth of the pixels with the same 512 samples. Its errors are the same, it still catches both
  faults, and it takes 30 seconds instead of 435.

# Fixed (2027-01-02, the sun test sees a path tracer without the sun)

- `PathTracingRespondsToTheDirectionalLight` passed with a path tracer blind to the sun, because the ground under a photo sky
  follows the sun by itself. Its limit rises from 0.005 to 0.3, between the 0.027 of such a fault and the normal 0.748.
