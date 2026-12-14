module;

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "scene/sky_box/AmbientBakeCache.hpp"

export module kataglyphis.vulkan.ambient_maps;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.descriptor_set_group;

export namespace Kataglyphis {

// The Rust renderer's sizes (OxidANT render/ibl.rs), so both renderers light a scene from the same bake.
inline constexpr uint32_t kAmbientEnvironmentSize = 128;
inline constexpr uint32_t kAmbientEnvironmentMips = 5;
inline constexpr uint32_t kAmbientIrradianceSize = 32;
inline constexpr uint32_t kAmbientPrefilterSize = 128;
// Roughness levels in the prefiltered cube: roughness = mip / (mips - 1).
inline constexpr uint32_t kAmbientPrefilterMips = 5;
inline constexpr uint32_t kAmbientPrefilterSamples = 256;
inline constexpr uint32_t kAmbientBrdfLutSize = 256;

// Every draw one bake records: the table, the environment twice around the sun search, the irradiance, the prefilter.
inline constexpr uint32_t kAmbientBakeDraws = 1 + 2 * 6 * kAmbientEnvironmentMips + 1 + 6 + 6 * kAmbientPrefilterMips;

// OxidANT's ibl.slang IblParams.
struct AmbientBakeParams
{
    std::array<float, 4> faceRoughnessSamplesMip{};
    std::array<float, 4> sourceResolution{};
};

// The split-sum maps baked from the drawn skybox's cube without its sun, which the directional Sun alone supplies.
class AmbientMaps
{
  public:
    AmbientMaps();

    AmbientMaps(const AmbientMaps &) = delete;
    AmbientMaps &operator=(const AmbientMaps &) = delete;

    // Creates the maps, zeroed and sampleable, and the bake pipelines; only bake() fills them.
    void init(const std::shared_ptr<VulkanDevice> &device, vk::CommandPool commandPool);

    // Bakes every cube from skybox, faceSize texels a face, turned by skyYaw, or loads a cached bake of those inputs.
    bool bake(Texture &skybox,
      uint32_t faceSize,
      float skyYaw,
      std::optional<std::uint64_t> skyboxFacesHash = std::nullopt);

    // F5: new pipelines from the recompiled ibl.slang, then a bake with them.
    void shaderHotReload(Texture &skybox,
      uint32_t faceSize,
      float skyYaw,
      std::optional<std::uint64_t> skyboxFacesHash = std::nullopt);

    // The key bake() files these inputs under; nothing without a cache folder, a faces hash or a shader hash.
    [[nodiscard]] std::optional<AmbientBakeKey> cacheKey(const Texture &skybox,
      uint32_t faceSize,
      float skyYaw,
      std::optional<std::uint64_t> skyboxFacesHash) const;

    // Every map's bytes in the cache's layout, read back from the GPU; nothing when the copy did not submit.
    [[nodiscard]] std::optional<std::vector<std::byte>> readBack();

    [[nodiscard]] bool baked() const { return bakedOnce; }
    // The last bake() uploaded a cached file instead of drawing.
    [[nodiscard]] bool loadedFromCache() const { return fromCache; }
    // The maps exist and are sampleable, baked or not, so set 0 can name them before the first bake.
    [[nodiscard]] bool ready() const { return mapsCreated; }
    [[nodiscard]] float prefilteredTopMip() const { return static_cast<float>(kAmbientPrefilterMips - 1); }

    Texture &getIrradiance() { return irradiance; }
    Texture &getPrefiltered() { return prefiltered; }
    Texture &getBrdfLut() { return brdfLut; }

    void cleanUp();

    ~AmbientMaps();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };
    vk::CommandPool commandPool{};

    Texture environment;
    // OxidANT's fs_find_sun result: the sun's direction, then the ring that replaces it.
    Texture sunMask;
    Texture irradiance;
    Texture prefiltered;
    Texture brdfLut;
    vk::Sampler bakeSampler{};

    VulkanBuffer params;
    vk::DeviceSize paramsStride{ 0 };
    DescriptorSetGroup descriptors;
    vk::PipelineLayout pipelineLayout{};
    vk::Pipeline skyboxToCube{};
    vk::Pipeline findSun{};
    vk::Pipeline downsample{};
    vk::Pipeline irradianceFilter{};
    vk::Pipeline prefilter{};
    vk::Pipeline brdfTable{};

    bool mapsCreated{ false };
    bool bakedOnce{ false };
    bool fromCache{ false };
    std::optional<std::filesystem::path> cacheDirectory{};
    // The loaded SPIR-V's hash; none without a cache folder or when a file could not be read.
    std::optional<std::uint64_t> shaderHash{};

    void createMaps();
    // Moves every map out of UNDEFINED, so a bake that never runs or bails leaves zeros the shaders may bind.
    bool clearMaps();
    void createPipelines();
    // Every pipeline but the table's, whose teardown takes the shared layout with it.
    void destroyFilterPipelines();
    // Records and submits the passes; bake() wraps it with the cache.
    bool drawBake(Texture &skybox, uint32_t faceSize, float skyYaw);
    bool loadFromCache(const AmbientBakeKey &key);
    void storeInCache(const AmbientBakeKey &key);
    bool upload(std::span<const std::byte> payload);
    // The cached maps in the payload's order: environment, sun mask, irradiance, prefiltered, BRDF table.
    std::array<vk::Image, 5> cachedImages();
};

}// namespace Kataglyphis
