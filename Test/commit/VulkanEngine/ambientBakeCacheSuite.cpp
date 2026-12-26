// The IBL bake's disk cache: its key, format and saving on the CPU, and a cached bake loading the bytes a bake drew.

#include "GpuTestGuard.hpp"
#include "ScopedEnvVar.hpp"
#include "ScopedTempDir.hpp"
#include "common/Utilities.hpp"
#include "scene/sky_box/AmbientBakeCache.hpp"
#include "shared/util/CacheFile.hpp"
#include <gtest/gtest.h>
#include <vulkan/vulkan.hpp>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

import kataglyphis.vulkan.ambient_maps;
import kataglyphis.vulkan.computed_sky;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.instance;
import kataglyphis.vulkan.sky_box;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.window;

namespace {

using Kataglyphis::AmbientBakeCacheStatus;
using Kataglyphis::AmbientBakeKey;
using Kataglyphis::Shared::readCacheFile;
using Kataglyphis::Shared::writeCacheFile;
using Kataglyphis::TestSupport::ScopedEnvVar;
using Kataglyphis::TestSupport::ScopedTempDir;

AmbientBakeKey sampleKey()
{
    AmbientBakeKey key;
    key.skyboxFacesHash = 0x1234'5678'9abc'def0ULL;
    key.skyboxFaceSize = 512;
    key.skyboxFormat = 43;
    key.shaderHash = 0x0fed'cba9'8765'4321ULL;
    key.vendorId = 0x10005;
    key.deviceId = 7;
    key.driverVersion = 3;
    for (std::size_t i = 0; i < key.pipelineCacheUuid.size(); ++i) {
        key.pipelineCacheUuid[i] = static_cast<std::uint8_t>(i + 1);
    }
    key.cubeFormat = 97;
    key.lutFormat = 83;
    key.environmentSize = 128;
    key.environmentMips = 5;
    key.irradianceSize = 32;
    key.prefilterSize = 128;
    key.prefilterMips = 5;
    key.prefilterSamples = 256;
    key.brdfLutSize = 256;
    key.bakeRevision = 1;
    return key;
}

std::vector<std::byte> samplePayload(std::size_t size)
{
    std::vector<std::byte> payload(size);
    for (std::size_t i = 0; i < size; ++i) { payload[i] = static_cast<std::byte>((i * 31U + 7U) & 0xFFU); }
    return payload;
}

std::vector<std::filesystem::path> filesIn(const std::filesystem::path &directory)
{
    std::vector<std::filesystem::path> files;
    std::error_code error;
    for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
        files.push_back(it->path());
    }
    return files;
}

void writeBytes(const std::filesystem::path &path, std::span<const std::byte> bytes)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

}// namespace

TEST(AmbientBakeCacheUnit, FnvMatchesItsPublishedVectors)
{
    EXPECT_EQ(Kataglyphis::fnv1a64({}), 0xcbf29ce484222325ULL);
    const std::array<std::byte, 1> a = { std::byte{ 'a' } };
    EXPECT_EQ(Kataglyphis::fnv1a64(a), 0xaf63dc4c8601ec8cULL);
}

// A field the serialization forgets would let two different bakes share one file.
TEST(AmbientBakeCacheUnit, EveryInputOfTheBakeChangesTheKey)
{
    const AmbientBakeKey base = sampleKey();
    const std::vector<std::byte> baseBytes = Kataglyphis::serializeAmbientBakeKey(base);
    EXPECT_EQ(baseBytes.size(), Kataglyphis::kAmbientBakeKeyBytes);
    const std::filesystem::path basePath = Kataglyphis::ambientBakeCachePath("cache", base);

    const std::vector<std::pair<const char *, std::function<void(AmbientBakeKey &)>>> changes = {
        { "skyboxFacesHash", [](AmbientBakeKey &k) { k.skyboxFacesHash ^= 1U; } },
        { "skyboxFaceSize", [](AmbientBakeKey &k) { k.skyboxFaceSize = 256; } },
        { "skyboxFormat", [](AmbientBakeKey &k) { k.skyboxFormat = 37; } },
        { "shaderHash", [](AmbientBakeKey &k) { k.shaderHash ^= 1ULL << 63U; } },
        { "vendorId", [](AmbientBakeKey &k) { k.vendorId = 0x1002; } },
        { "deviceId", [](AmbientBakeKey &k) { k.deviceId = 8; } },
        { "driverVersion", [](AmbientBakeKey &k) { k.driverVersion = 4; } },
        { "pipelineCacheUuid", [](AmbientBakeKey &k) { k.pipelineCacheUuid[15] = 0xFF; } },
        { "cubeFormat", [](AmbientBakeKey &k) { k.cubeFormat = 109; } },
        { "lutFormat", [](AmbientBakeKey &k) { k.lutFormat = 103; } },
        { "environmentSize", [](AmbientBakeKey &k) { k.environmentSize = 64; } },
        { "environmentMips", [](AmbientBakeKey &k) { k.environmentMips = 4; } },
        { "irradianceSize", [](AmbientBakeKey &k) { k.irradianceSize = 16; } },
        { "prefilterSize", [](AmbientBakeKey &k) { k.prefilterSize = 64; } },
        { "prefilterMips", [](AmbientBakeKey &k) { k.prefilterMips = 4; } },
        { "prefilterSamples", [](AmbientBakeKey &k) { k.prefilterSamples = 128; } },
        { "brdfLutSize", [](AmbientBakeKey &k) { k.brdfLutSize = 128; } },
        { "bakeRevision", [](AmbientBakeKey &k) { k.bakeRevision = 2; } },
    };
    for (const auto &[field, change] : changes) {
        AmbientBakeKey changed = base;
        change(changed);
        EXPECT_NE(Kataglyphis::serializeAmbientBakeKey(changed), baseBytes) << field << " is not part of the key";
        EXPECT_NE(Kataglyphis::ambientBakeCachePath("cache", changed), basePath) << field << " shares the file name";
    }
}

TEST(AmbientBakeCacheUnit, AnEncodedFileDecodesToItsPayloadUnlessTruncatedOrPadded)
{
    const AmbientBakeKey key = sampleKey();
    const std::vector<std::byte> payload = samplePayload(1000);
    const std::vector<std::byte> file = Kataglyphis::encodeAmbientBakeCache(key, payload);
    const Kataglyphis::AmbientBakeCacheLoad whole = Kataglyphis::decodeAmbientBakeCache(file, key, payload.size());
    ASSERT_EQ(whole.status, AmbientBakeCacheStatus::Loaded) << whole.reason;
    EXPECT_EQ(whole.payload, payload);

    for (const std::size_t length : { std::size_t{ 0 },
           std::size_t{ 7 },
           std::size_t{ 16 },
           std::size_t{ 40 },
           file.size() - payload.size(),
           file.size() - 1 }) {
        const auto load = Kataglyphis::decodeAmbientBakeCache(std::span(file).first(length), key, payload.size());
        EXPECT_EQ(load.status, AmbientBakeCacheStatus::Rejected) << "a file cut to " << length << " bytes loaded";
        EXPECT_FALSE(load.reason.empty());
    }
    std::vector<std::byte> padded = file;
    padded.push_back(std::byte{ 0 });
    EXPECT_EQ(
      Kataglyphis::decodeAmbientBakeCache(padded, key, payload.size()).status, AmbientBakeCacheStatus::Rejected);
}

// Every byte of the file is either checked against the key or covered by the checksum.
TEST(AmbientBakeCacheUnit, AnyFlippedByteIsRejected)
{
    const AmbientBakeKey key = sampleKey();
    const std::vector<std::byte> payload = samplePayload(64);
    const std::vector<std::byte> file = Kataglyphis::encodeAmbientBakeCache(key, payload);
    for (std::size_t at = 0; at < file.size(); ++at) {
        std::vector<std::byte> corrupt = file;
        corrupt[at] ^= std::byte{ 0x01 };
        EXPECT_EQ(
          Kataglyphis::decodeAmbientBakeCache(corrupt, key, payload.size()).status, AmbientBakeCacheStatus::Rejected)
          << "flipping byte " << at << " of " << file.size() << " still loaded";
    }
}

TEST(AmbientBakeCacheUnit, AnotherVersionKeyOrSizeIsRejectedWithItsReason)
{
    const AmbientBakeKey key = sampleKey();
    const std::vector<std::byte> payload = samplePayload(100);
    std::vector<std::byte> file = Kataglyphis::encodeAmbientBakeCache(key, payload);

    AmbientBakeKey other = key;
    other.skyboxFacesHash ^= 1U;
    const auto wrongKey = Kataglyphis::decodeAmbientBakeCache(file, other, payload.size());
    EXPECT_EQ(wrongKey.status, AmbientBakeCacheStatus::Rejected);
    EXPECT_NE(wrongKey.reason.find("key"), std::string::npos) << wrongKey.reason;

    const auto wrongSize = Kataglyphis::decodeAmbientBakeCache(file, key, payload.size() + 8);
    EXPECT_EQ(wrongSize.status, AmbientBakeCacheStatus::Rejected);
    EXPECT_NE(wrongSize.reason.find("payload"), std::string::npos) << wrongSize.reason;

    // The version is the little-endian word after the eight magic bytes.
    file[8] = static_cast<std::byte>(Kataglyphis::kAmbientBakeCacheFormatVersion + 1U);
    const auto wrongVersion = Kataglyphis::decodeAmbientBakeCache(file, key, payload.size());
    EXPECT_EQ(wrongVersion.status, AmbientBakeCacheStatus::Rejected);
    EXPECT_NE(wrongVersion.reason.find("version"), std::string::npos) << wrongVersion.reason;
}

TEST(AmbientBakeCacheUnit, AWrittenFileReadsBackAndATruncatedOneIsRejected)
{
    const ScopedTempDir temp("ibl-cache-unit");
    ASSERT_FALSE(temp.path().empty());
    const std::filesystem::path directory = temp.path() / "nested" / "cache";
    const AmbientBakeKey key = sampleKey();
    const std::vector<std::byte> payload = samplePayload(4096);

    EXPECT_EQ(
      Kataglyphis::readAmbientBakeCache(directory, key, payload.size()).status, AmbientBakeCacheStatus::Missing);
    const Kataglyphis::AmbientBakeCacheWrite write = Kataglyphis::writeAmbientBakeCache(directory, key, payload);
    ASSERT_TRUE(write.written) << write.reason;
    // A second writer of the same key replaces the file whole, as a parallel test process would.
    ASSERT_TRUE(Kataglyphis::writeAmbientBakeCache(directory, key, payload).written);
    const std::vector<std::filesystem::path> files = filesIn(directory);
    ASSERT_EQ(files.size(), 1U) << "a temporary file was left beside the cache file";
    EXPECT_EQ(files.front(), Kataglyphis::ambientBakeCachePath(directory, key));

    const Kataglyphis::AmbientBakeCacheLoad load = Kataglyphis::readAmbientBakeCache(directory, key, payload.size());
    ASSERT_EQ(load.status, AmbientBakeCacheStatus::Loaded) << load.reason;
    EXPECT_EQ(load.payload, payload);

    AmbientBakeKey other = key;
    other.skyboxFaceSize = 1024;
    EXPECT_EQ(
      Kataglyphis::readAmbientBakeCache(directory, other, payload.size()).status, AmbientBakeCacheStatus::Missing);

    const std::vector<std::byte> file = Kataglyphis::encodeAmbientBakeCache(key, payload);
    writeBytes(Kataglyphis::ambientBakeCachePath(directory, key), std::span(file).first(file.size() / 2));
    const Kataglyphis::AmbientBakeCacheLoad torn = Kataglyphis::readAmbientBakeCache(directory, key, payload.size());
    EXPECT_EQ(torn.status, AmbientBakeCacheStatus::Rejected);
    EXPECT_TRUE(torn.payload.empty());
    EXPECT_FALSE(torn.file.empty());
}

// CI runs GPU tests in pairs over one folder; Windows may refuse a rename over an open file, never leave half a one.
TEST(AmbientBakeCacheUnit, TwoWritersAtOnceNeverShowAReaderHalfAFile)
{
    const ScopedTempDir temp("ibl-cache-writers");
    ASSERT_FALSE(temp.path().empty());
    const AmbientBakeKey key = sampleKey();
    const std::vector<std::byte> payload = samplePayload(std::size_t{ 1 } << 20U);
    std::atomic<int> written = 0;
    const auto write = [&] {
        for (int round = 0; round < 20; ++round) {
            if (Kataglyphis::writeAmbientBakeCache(temp.path(), key, payload).written) { ++written; }
        }
    };
    std::thread first(write);
    std::thread second(write);
    for (int round = 0; round < 40; ++round) {
        const auto seen = Kataglyphis::readAmbientBakeCache(temp.path(), key, payload.size());
        EXPECT_NE(seen.status, AmbientBakeCacheStatus::Rejected) << seen.reason;
    }
    first.join();
    second.join();
    EXPECT_GT(written.load(), 0);
    const auto kept = Kataglyphis::readAmbientBakeCache(temp.path(), key, payload.size());
    ASSERT_EQ(kept.status, AmbientBakeCacheStatus::Loaded) << kept.reason;
    EXPECT_EQ(kept.payload, payload);
    EXPECT_EQ(filesIn(temp.path()).size(), 1U) << "a temporary file was left beside the cache file";
}

// A crash leaves the disk as it is at that moment, so no byte may go into the old file: a hard link keeps it in sight.
TEST(CacheFileUnit, ACrashWhileSavingLeavesTheOldFileWhole)
{
    const ScopedTempDir temp("cache-file-save");
    ASSERT_FALSE(temp.path().empty());
    const std::filesystem::path file = temp.path() / "cache" / "pipeline.cache";
    ASSERT_EQ(writeCacheFile(file, samplePayload(4096)), "");
    const std::optional<std::vector<char>> before = readCacheFile(file, 4096);
    ASSERT_TRUE(before.has_value());
    const std::filesystem::path link = temp.path() / "the-old-file";
    std::error_code error;
    std::filesystem::create_hard_link(file, link, error);
    ASSERT_FALSE(error) << error.message();

    ASSERT_EQ(writeCacheFile(file, samplePayload(100)), "");
    EXPECT_EQ(readCacheFile(file, 4096).value_or(std::vector<char>{}).size(), 100U);
    EXPECT_EQ(readCacheFile(link, 4096), before) << "the save wrote into the old file";
    EXPECT_EQ(filesIn(file.parent_path()), std::vector{ file }) << "a temporary file was left beside the cache file";

    // A folder in the file's place refuses the rename: the save says so and takes its temporary file with it.
    const std::filesystem::path blocked = temp.path() / "blocked" / "pipeline.cache";
    std::filesystem::create_directories(blocked, error);
    ASSERT_FALSE(error) << error.message();
    EXPECT_NE(writeCacheFile(blocked, samplePayload(100)), "");
    EXPECT_EQ(filesIn(blocked.parent_path()), std::vector{ blocked });
}

// A damaged file must not fill the memory of a start, whatever its size says.
TEST(CacheFileUnit, AFileOverTheLimitIsNotRead)
{
    const ScopedTempDir temp("cache-file-limit");
    ASSERT_FALSE(temp.path().empty());
    const std::filesystem::path file = temp.path() / "pipeline.cache";
    EXPECT_FALSE(readCacheFile(file, 64).has_value()) << "there is no file yet";
    writeBytes(file, samplePayload(64));
    EXPECT_EQ(readCacheFile(file, 64).value_or(std::vector<char>{}).size(), 64U);
    EXPECT_FALSE(readCacheFile(file, 63).has_value());
}

TEST(AmbientBakeCacheUnit, TheFolderComesFromTheEnvironmentAndEmptyMeansNone)
{
    {
        const ScopedEnvVar unset(Kataglyphis::kAmbientBakeCacheVariable, "");
        EXPECT_FALSE(Kataglyphis::ambientBakeCacheDirectory().has_value());
    }
    const ScopedEnvVar set(Kataglyphis::kAmbientBakeCacheVariable, "some/cache");
    const auto directory = Kataglyphis::ambientBakeCacheDirectory();
    ASSERT_TRUE(directory.has_value());
    EXPECT_EQ(*directory, std::filesystem::path("some/cache"));
}

TEST(AmbientBakeCacheUnit, ShaderHashesFollowTheBytesAndRefuseAMissingFile)
{
    const ScopedTempDir temp("ibl-cache-shaders");
    ASSERT_FALSE(temp.path().empty());
    const std::filesystem::path shader = temp.path() / "ibl.fs_irradiance.spv";
    writeBytes(shader, samplePayload(64));
    const std::array<std::filesystem::path, 1> files = { shader };
    const std::optional<std::uint64_t> before = Kataglyphis::hashFiles(files);
    ASSERT_TRUE(before.has_value());
    writeBytes(shader, samplePayload(65));
    const std::optional<std::uint64_t> after = Kataglyphis::hashFiles(files);
    ASSERT_TRUE(after.has_value());
    EXPECT_NE(*before, *after);

    const std::array<std::filesystem::path, 2> missing = { shader, temp.path() / "no-such.spv" };
    EXPECT_FALSE(Kataglyphis::hashFiles(missing).has_value());
}

namespace {

// A window's surface on an instance, the device on it and a pool: what SkyBox and AmbientMaps need, no renderer.
struct BakeDevice
{
    std::unique_ptr<Kataglyphis::Frontend::Window> window = std::make_unique<Kataglyphis::Frontend::Window>(320, 240);
    std::shared_ptr<Kataglyphis::VulkanInstance> instance = std::make_shared<Kataglyphis::VulkanInstance>();
    std::shared_ptr<Kataglyphis::VulkanDevice> device;
    vk::CommandPool pool{};

    BakeDevice()
    {
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        Kataglyphis::vkCheck(
          glfwCreateWindowSurface(instance->getVulkanInstance(), window->get_window(), nullptr, &surface),
          "Failed to create a surface!");
        device = std::make_shared<Kataglyphis::VulkanDevice>(instance, vk::SurfaceKHR(surface));
        vk::CommandPoolCreateInfo pool_info{};
        pool_info.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
        pool_info.queueFamilyIndex = device->getGraphicsQueueFamily();
        pool =
          Kataglyphis::vkCheck(device->getLogicalDevice().createCommandPool(pool_info), "Failed to create a pool!");
    }
    BakeDevice(const BakeDevice &) = delete;
    BakeDevice &operator=(const BakeDevice &) = delete;
    ~BakeDevice()
    {
        if (pool) { device->getLogicalDevice().destroyCommandPool(pool); }
    }
};

// The key bake() files under holds the arguments it was given, so a wrongly filled field cannot share a file.
void expectTheKeyCarriesTheBakesInputs(const Kataglyphis::AmbientMaps &maps,
  const Kataglyphis::Texture &cube,
  std::uint32_t faceSize,
  std::uint64_t facesHash,
  const Kataglyphis::VulkanDevice &device)
{
    const std::optional<AmbientBakeKey> key = maps.cacheKey(cube, faceSize, facesHash);
    ASSERT_TRUE(key.has_value()) << "no key with a cache folder, a faces hash and the IBL SPIR-V";
    EXPECT_EQ(key->skyboxFacesHash, facesHash);
    EXPECT_EQ(key->skyboxFaceSize, faceSize);
    EXPECT_EQ(key->skyboxFormat, static_cast<std::uint32_t>(cube.getFormat()));
    EXPECT_NE(key->shaderHash, 0U);
    const vk::PhysicalDeviceProperties properties = device.getPhysicalDevice().getProperties();
    EXPECT_EQ(key->vendorId, properties.vendorID);
    EXPECT_EQ(key->deviceId, properties.deviceID);
    EXPECT_EQ(key->driverVersion, properties.driverVersion);
    EXPECT_TRUE(
      std::equal(key->pipelineCacheUuid.begin(), key->pipelineCacheUuid.end(), properties.pipelineCacheUUID.begin()));
    EXPECT_EQ(key->cubeFormat, static_cast<std::uint32_t>(vk::Format::eR16G16B16A16Sfloat));
    EXPECT_EQ(key->lutFormat, static_cast<std::uint32_t>(vk::Format::eR16G16Sfloat));
    EXPECT_EQ(key->environmentSize, Kataglyphis::kAmbientEnvironmentSize);
    EXPECT_EQ(key->environmentMips, Kataglyphis::kAmbientEnvironmentMips);
    EXPECT_EQ(key->irradianceSize, Kataglyphis::kAmbientIrradianceSize);
    EXPECT_EQ(key->prefilterSize, Kataglyphis::kAmbientPrefilterSize);
    EXPECT_EQ(key->prefilterMips, Kataglyphis::kAmbientPrefilterMips);
    EXPECT_EQ(key->prefilterSamples, Kataglyphis::kAmbientPrefilterSamples);
    EXPECT_EQ(key->brdfLutSize, Kataglyphis::kAmbientBrdfLutSize);

    const std::vector<std::byte> bytes = Kataglyphis::serializeAmbientBakeKey(*key);
    const auto serialized = [&](std::uint32_t size, std::uint64_t hash) {
        const std::optional<AmbientBakeKey> other = maps.cacheKey(cube, size, hash);
        return other ? Kataglyphis::serializeAmbientBakeKey(*other) : std::vector<std::byte>{};
    };
    EXPECT_NE(serialized(faceSize / 2, facesHash), bytes) << "the face size is not part of the key";
    EXPECT_NE(serialized(faceSize, facesHash ^ 1U), bytes) << "the faces' hash is not part of the key";
    EXPECT_FALSE(maps.cacheKey(cube, faceSize, std::nullopt).has_value()) << "unhashed faces got a key";
}

// From the module's sizes, not the cache's table: a map, mip or layer the table left out shows as a short payload.
std::size_t everyMapsBytes()
{
    constexpr std::size_t kCubeTexel = 8;
    constexpr std::size_t kLutTexel = 4;
    const auto cubeChain = [](std::size_t size, std::uint32_t mips) {
        std::size_t total = 0;
        for (std::uint32_t mip = 0; mip < mips; ++mip) {
            const std::size_t edge = std::max<std::size_t>(size >> mip, 1);
            total += edge * edge * 6 * kCubeTexel;
        }
        return total;
    };
    const std::size_t lut = std::size_t{ Kataglyphis::kAmbientBrdfLutSize } * Kataglyphis::kAmbientBrdfLutSize;
    return cubeChain(Kataglyphis::kAmbientEnvironmentSize, Kataglyphis::kAmbientEnvironmentMips) + 2 * 1 * kCubeTexel
           + cubeChain(Kataglyphis::kAmbientIrradianceSize, 1)
           + cubeChain(Kataglyphis::kAmbientPrefilterSize, Kataglyphis::kAmbientPrefilterMips) + lut * kLutTexel;
}

}// namespace

// The cache stores what the GPU drew and uploads it back, so a loaded bake equals a drawn one byte for byte.
TEST(Integration, ACachedIblBakeLoadsTheBytesTheBakeDrew)
{
    SKIP_WITHOUT_GPU();

    const ScopedTempDir cache("ibl-bake-cache");
    ASSERT_FALSE(cache.path().empty());
    const std::string folder = cache.path().string();
    const ScopedEnvVar use_cache(Kataglyphis::kAmbientBakeCacheVariable, folder.c_str());

    const BakeDevice gpu;
    // The sky pass's set names the computed sky's table, drawn or not.
    Kataglyphis::ComputedSky computed_sky;
    computed_sky.init(gpu.device, gpu.pool, 1);
    Kataglyphis::SkyBox sky;
    sky.init(gpu.device, gpu.pool, 1, computed_sky.getTableView());
    Kataglyphis::Texture *cube = sky.getCubeMapTexture();
    ASSERT_NE(cube, nullptr);
    ASSERT_TRUE(sky.getCubeFacesHash().has_value()) << "SkyBox hashed no faces with the cache folder set";

    std::optional<std::vector<std::byte>> drawn;
    {
        Kataglyphis::AmbientMaps first;
        first.init(gpu.device, gpu.pool);
        expectTheKeyCarriesTheBakesInputs(first, *cube, sky.getCubeFaceSize(), *sky.getCubeFacesHash(), *gpu.device);
        EXPECT_FALSE(first.canBakeComputedSky()) << "the computed sky would light by an empty BRDF table";
        ASSERT_TRUE(first.bake(*cube, sky.getCubeFaceSize(), sky.getCubeFacesHash()));
        EXPECT_TRUE(first.canBakeComputedSky());
        EXPECT_FALSE(first.loadedFromCache()) << "an empty folder served a bake";
        drawn = first.readBack();
    }
    ASSERT_TRUE(drawn.has_value()) << "the drawn maps could not be read back";
    EXPECT_EQ(drawn->size(), everyMapsBytes()) << "the cache does not cover every mip and layer of the five maps";
    EXPECT_TRUE(std::any_of(drawn->begin(), drawn->end(), [](std::byte b) { return b != std::byte{ 0 }; }))
      << "the bake left every map zero, so the comparison below measures nothing";
    EXPECT_EQ(filesIn(cache.path()).size(), 1U) << "the bake was not kept, or left a temporary file";

    std::optional<std::vector<std::byte>> loaded;
    {
        Kataglyphis::AmbientMaps second;
        second.init(gpu.device, gpu.pool);
        ASSERT_TRUE(second.bake(*cube, sky.getCubeFaceSize(), sky.getCubeFacesHash()));
        EXPECT_TRUE(second.loadedFromCache()) << "the second bake drew again instead of loading the first";
        EXPECT_TRUE(second.baked());
        loaded = second.readBack();
    }
    ASSERT_TRUE(loaded.has_value()) << "the loaded maps could not be read back";
    ASSERT_EQ(loaded->size(), drawn->size());
    const auto mismatch = std::mismatch(drawn->begin(), drawn->end(), loaded->begin());
    EXPECT_TRUE(mismatch.first == drawn->end())
      << "the loaded maps differ from the drawn ones at byte " << (mismatch.first - drawn->begin());
}
