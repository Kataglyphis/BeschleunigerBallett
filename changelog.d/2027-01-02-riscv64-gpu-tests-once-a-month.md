# Changed (2027-01-02, the riscv64 GPU tests run once a month)

- All riscv64 GPU tests run on the first Saturday of a month; the other Saturdays run two of the shards, other ones each
  week. At most five jobs run at a time, so pull requests keep the other runners ([CI](../docs/source/ci.md#the-gpu-shards)).
- The raster tests split into 32 shards of similar length instead of eight, which GitHub had cut off at six hours.
