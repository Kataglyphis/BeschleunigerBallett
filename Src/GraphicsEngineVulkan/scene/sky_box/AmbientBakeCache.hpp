#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Kataglyphis {

// Each GPU test is its own process and bakes the same sky again; CI names a per-job folder here so one bake serves all.
inline constexpr const char *kAmbientBakeCacheVariable = "KATAGLYPHIS_IBL_CACHE_DIR";

// Raised when the file layout changes, so an old file is refused rather than misread.
inline constexpr std::uint32_t kAmbientBakeCacheFormatVersion = 2;

// Every input one bake reads, widest first: no padding, so a new field changes sizeof (asserted below).
struct AmbientBakeKey
{
    std::uint64_t skyboxFacesHash = 0;
    std::uint64_t shaderHash = 0;
    // 64 bits only so the fields fill the struct: a tail of padding would hide a new field from the assert below.
    std::uint64_t bakeRevision = 0;
    std::uint32_t skyboxFaceSize = 0;
    std::uint32_t skyboxFormat = 0;
    std::uint32_t vendorId = 0;
    std::uint32_t deviceId = 0;
    std::uint32_t driverVersion = 0;
    std::array<std::uint8_t, 16> pipelineCacheUuid{};
    std::uint32_t cubeFormat = 0;
    std::uint32_t lutFormat = 0;
    std::uint32_t environmentSize = 0;
    std::uint32_t environmentMips = 0;
    std::uint32_t irradianceSize = 0;
    std::uint32_t prefilterSize = 0;
    std::uint32_t prefilterMips = 0;
    std::uint32_t prefilterSamples = 0;
    std::uint32_t brdfLutSize = 0;
};

// The serialized key's length; a field added to AmbientBakeKey must raise it, or the cache would ignore that input.
inline constexpr std::size_t kAmbientBakeKeyBytes = 8 + 4 + 4 + 8 + 4 + 4 + 4 + 16 + 4 * 9 + 8;
// A new field grows the struct and fails here; AmbientBakeCacheUnit then holds the serializer to the raised length.
static_assert(sizeof(AmbientBakeKey) == kAmbientBakeKeyBytes,
  "serialize the new AmbientBakeKey field, then raise this");

enum class AmbientBakeCacheStatus : std::uint8_t {
    Loaded,
    Missing,
    Rejected,
};

struct AmbientBakeCacheLoad
{
    AmbientBakeCacheStatus status = AmbientBakeCacheStatus::Missing;
    std::vector<std::byte> payload;
    // Why a file was refused; empty when it loaded or was absent.
    std::string reason;
    // The file's path as UTF-8, for the log line.
    std::string file;
};

struct AmbientBakeCacheWrite
{
    bool written = false;
    std::string reason;
    std::string file;
};

// 64-bit FNV-1a, continued from `hash`, so several spans can feed one value.
[[nodiscard]] auto fnv1a64(std::span<const std::byte> bytes, std::uint64_t hash = 0xcbf29ce484222325ULL)
  -> std::uint64_t;

// The six uploaded faces' bytes, each faceBytes long, in upload order.
[[nodiscard]] auto hashCubeFaces(std::span<const unsigned char *const, 6> faces, std::size_t faceBytes)
  -> std::uint64_t;

// Every file's name and bytes; nothing when one cannot be read, so an unreadable shader never shares a key.
[[nodiscard]] auto hashFiles(std::span<const std::filesystem::path> files) -> std::optional<std::uint64_t>;

// The key's fields in a fixed little-endian order, kAmbientBakeKeyBytes long.
[[nodiscard]] auto serializeAmbientBakeKey(const AmbientBakeKey &key) -> std::vector<std::byte>;

[[nodiscard]] auto ambientBakeCachePath(const std::filesystem::path &directory, const AmbientBakeKey &key)
  -> std::filesystem::path;

// The file: magic, format version, the whole key, the payload's length and checksum, the payload.
[[nodiscard]] auto encodeAmbientBakeCache(const AmbientBakeKey &key, std::span<const std::byte> payload)
  -> std::vector<std::byte>;

// Loaded only when every header field, the key, the length and the checksum match; anything else is Rejected.
[[nodiscard]] auto decodeAmbientBakeCache(std::span<const std::byte> file,
  const AmbientBakeKey &key,
  std::size_t payloadBytes) -> AmbientBakeCacheLoad;

[[nodiscard]] auto readAmbientBakeCache(const std::filesystem::path &directory,
  const AmbientBakeKey &key,
  std::size_t payloadBytes) -> AmbientBakeCacheLoad;

// A temporary file renamed over the final name, so a parallel reader sees the old file or the whole new one.
[[nodiscard]] auto writeAmbientBakeCache(const std::filesystem::path &directory,
  const AmbientBakeKey &key,
  std::span<const std::byte> payload) -> AmbientBakeCacheWrite;

// The folder kAmbientBakeCacheVariable names; nothing when it is unset or empty, which bakes as before.
[[nodiscard]] auto ambientBakeCacheDirectory() -> std::optional<std::filesystem::path>;

}// namespace Kataglyphis
