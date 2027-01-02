# Changed (2027-01-02, a scene may bring more than 128 textures)

- The texture arrays are as long as the device allows, up to 4096 slots. They stopped at 128, and every model past
  that showed wrong textures. A device without `descriptorBindingPartiallyBound` keeps the 128.
- No texture index reaches an unwritten slot, whatever the models bring.
