# Changed (2027-01-02, the switches timed on a GPU)

- Occlusion culling treats each place of a mesh by itself up to 4096 places, before up to 1024.
- The docs say what levels of detail, occlusion culling, traced shadows and AO, lamp draws and particles cost on an RTX 2080.
  Every default stays as it was.
- The memory reading counts the reflections' pictures at the size the driver gives them.
- A test moves the running program to every adapter and back. It passed between an RTX 2080 and llvmpipe.
