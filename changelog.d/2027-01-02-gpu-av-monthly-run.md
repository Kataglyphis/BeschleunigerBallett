# Fixed (2027-01-02, the first monthly GPU-AV run)

- The first run of every GPU test under GPU-AV had seven failures, none of them the renderer's. One test culls and met the
  layer's false descriptor error. In the six that trace through the compute BVH, llvmpipe crashes in the code of the
  descriptor checks. All seven run without those checks now, and `docs/source/gpu-validation.md` says which tests do.
