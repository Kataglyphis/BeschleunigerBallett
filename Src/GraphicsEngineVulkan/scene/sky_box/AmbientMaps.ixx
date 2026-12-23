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
// The computed sky's: the environment once, as its table holds no sun to leave out, and no table of the BRDF.
inline constexpr uint32_t kComputedSkyBakeDraws = 6 * kAmbientEnvironmentMips + 6 + 6 * kAmbientPrefilterMips;

// OxidANT's ibl.slang IblParams.
struct AmbientBakeParams
{
    std::array<float, 4> faceRoughnessSamplesMip{};
    std::array<float, 4> sourceResolution{};
};

// What one sky lights a scene with, besides the BRDF's table, which every sky shares.
struct AmbientCubes
{
    Texture environment;
    Texture irradiance;
    Texture prefiltered;
};

// The split-sum maps of the skybox's cube and of the computed sky, without the sun, which the directional Sun supplies.
class AmbientMaps
{
  public:
    AmbientMaps();

    AmbientMaps(const AmbientMaps &) = delete;
    AmbientMaps &operator=(const AmbientMaps &) = delete;

    // Creates the maps, zeroed and sampleable, and the bake pipelines; only bake() fills them.
    void init(const std::shared_ptr<VulkanDevice> &device, vk::CommandPool commandPool);

    // Bakes or loads skybox's maps in its faces' own frame; SceneUBO::iblParams.z turns what is read under the sun.
    bool bake(Texture &skybox, uint32_t faceSize, std::optional<std::uint64_t> skyboxFacesHash = std::nullopt);

    // Records the computed sky's bake, its sun towards +X, into a frame; skyTable is the same view in every bake.
    void recordComputedSkyBake(vk::CommandBuffer commandBuffer, vk::ImageView skyTable);
    // Not before the photo's bake, which draws the BRDF table that both skies light by.
    [[nodiscard]] bool canBakeComputedSky() const { return bakedOnce && static_cast<bool>(skyTableToCube); }

    // F5: new pipelines from the recompiled ibl.slang, then a bake with them; the computed sky's is the caller's to record.
    void
      shaderHotReload(Texture &skybox, uint32_t faceSize, std::optional<std::uint64_t> skyboxFacesHash = std::nullopt);

    // The key bake() files these inputs under; nothing without a cache folder, a faces hash or a shader hash.
    [[nodiscard]] std::optional<AmbientBakeKey>
      cacheKey(const Texture &skybox, uint32_t faceSize, std::optional<std::uint64_t> skyboxFacesHash) const;

    // Every map's bytes in the cache's layout, read back from the GPU; nothing when the copy did not submit.
    [[nodiscard]] std::optional<std::vector<std::byte>> readBack();

    [[nodiscard]] bool baked() const { return bakedOnce; }
    // The last bake() uploaded a cached file instead of drawing.
    [[nodiscard]] bool loadedFromCache() const { return fromCache; }
    // The maps exist and are sampleable, baked or not, so set 0 can name them before the first bake.
    [[nodiscard]] bool ready() const { return mapsCreated; }
    [[nodiscard]] float prefilteredTopMip() const { return static_cast<float>(kAmbientPrefilterMips - 1); }

    AmbientCubes &getSkyboxCubes() { return photo; }
    AmbientCubes &getComputedSkyCubes() { return computed; }
    Texture &getBrdfLut() { return brdfLut; }

    void cleanUp();

    ~AmbientMaps();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };
    vk::CommandPool commandPool{};

    AmbientCubes photo;
    AmbientCubes computed;
    // OxidANT's fs_find_sun result: the sun's direction, then the ring that replaces it.
    Texture sunMask;
    Texture brdfLut;
    vk::Sampler bakeSampler{};

    VulkanBuffer params;
    vk::DeviceSize paramsStride{ 0 };
    DescriptorSetGroup descriptors;
    vk::PipelineLayout pipelineLayout{};
    vk::Pipeline skyboxToCube{};
    vk::Pipeline skyTableToCube{};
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

    // What a draw reads besides its parameters; a pass leaves unbound what its shader never names.
    struct BakeSource
    {
        vk::ImageView cube{};
        vk::ImageView sunMask{};
        vk::ImageView skyTable{};
    };
    // Barriers, then one fullscreen draw into target; without a pipeline the barriers alone.
    struct BakeStep
    {
        std::vector<vk::ImageMemoryBarrier2> barriers{};
        vk::Pipeline pipeline{};
        vk::ImageView target{};
        vk::Extent2D extent{};
        uint32_t set{ 0 };
    };
    // A bake in order; planning alone writes sets, so a plan can be recorded again while an earlier frame runs it.
    struct BakePlan
    {
        uint32_t nextSet{ 0 };
        std::vector<BakeStep> steps{};
        std::vector<vk::ImageView> views{};
    };
    // Kept from the first bake to the next shader reload.
    BakePlan computedPlan;

    static void planBarriers(BakePlan &plan, std::vector<vk::ImageMemoryBarrier2> barriers);
    void planDraw(BakePlan &plan,
      vk::Pipeline pipeline,
      vk::ImageView target,
      vk::Extent2D extent,
      const BakeSource &source,
      const AmbientBakeParams &values);
    // One draw a face of target's mip, the face in values' first field.
    void planFaces(BakePlan &plan,
      vk::Pipeline pipeline,
      Texture &target,
      uint32_t mip,
      uint32_t size,
      const BakeSource &source,
      AmbientBakeParams values);
    // The environment's mips from its first, each from the one above, and all of them sampled after.
    void planMips(BakePlan &plan, Texture &environment);
    // The irradiance and the prefiltered mips from the environment, sampled after.
    void planFilters(BakePlan &plan, AmbientCubes &cubes);
    void recordPlan(vk::CommandBuffer commandBuffer, const BakePlan &plan) const;
    void dropPlan(BakePlan &plan);

    void createMaps();
    // Moves every map out of UNDEFINED, so a bake that never runs or bails leaves zeros the shaders may bind.
    bool clearMaps();
    void createPipelines();
    // Every pipeline but the table's, whose teardown takes the shared layout with it.
    void destroyFilterPipelines();
    // Plans, records and submits the passes; bake() wraps it with the cache.
    bool drawBake(Texture &skybox, uint32_t faceSize);
    bool loadFromCache(const AmbientBakeKey &key);
    void storeInCache(const AmbientBakeKey &key);
    bool upload(std::span<const std::byte> payload);
    // The cached maps in the payload's order: environment, sun mask, irradiance, prefiltered, BRDF table.
    std::array<vk::Image, 5> cachedImages();
};

}// namespace Kataglyphis
