#include "scene/sky_box/AmbientBakeCache.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#include "common/EnvironmentVariable.hpp"
#include "shared/util/file_read.hpp"
// The header, not the utf8_path module: GCC 16 mangled its vector-iterator == twice beside textual includes.
#include "shared/util/utf8_path.hpp"

namespace Kataglyphis {

namespace {
    constexpr std::array<char, 8> kMagic = { 'K', 'B', 'I', 'B', 'L', 'C', '\r', '\n' };
    // Magic, format version, key length, then after the key the payload's length and checksum.
    constexpr std::size_t kHeaderBytes = kMagic.size() + 4 + 4;
    constexpr std::size_t kTrailerBytes = 8 + 8;
    constexpr std::uint64_t kFnvPrime = 0x100000001b3ULL;

    void putU32(std::vector<std::byte> &out, std::uint32_t value)
    {
        for (int shift = 0; shift < 32; shift += 8) { out.push_back(static_cast<std::byte>((value >> shift) & 0xFFU)); }
    }

    void putU64(std::vector<std::byte> &out, std::uint64_t value)
    {
        for (int shift = 0; shift < 64; shift += 8) { out.push_back(static_cast<std::byte>((value >> shift) & 0xFFU)); }
    }

    std::uint64_t getLittleEndian(std::span<const std::byte> bytes)
    {
        std::uint64_t value = 0;
        for (std::size_t i = bytes.size(); i > 0; --i) {
            value = (value << 8U) | std::to_integer<std::uint64_t>(bytes[i - 1]);
        }
        return value;
    }

    AmbientBakeCacheLoad rejected(std::string reason)
    {
        AmbientBakeCacheLoad load;
        load.status = AmbientBakeCacheStatus::Rejected;
        load.reason = std::move(reason);
        return load;
    }

    // The process, the thread and the clock: two processes writing one key never share a temporary file.
    std::string temporarySuffix()
    {
#ifdef _WIN32
        const auto process = static_cast<long long>(_getpid());
#else
        const auto process = static_cast<long long>(getpid());
#endif
        const std::size_t threadHash = std::hash<std::thread::id>{}(std::this_thread::get_id());
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        return ".tmp-" + std::to_string(process) + "-" + std::to_string(threadHash) + "-" + std::to_string(now);
    }
}// namespace

auto fnv1a64(std::span<const std::byte> bytes, std::uint64_t hash) -> std::uint64_t
{
    for (const std::byte byte : bytes) {
        hash ^= std::to_integer<std::uint64_t>(byte);
        hash *= kFnvPrime;
    }
    return hash;
}

auto hashCubeFaces(std::span<const unsigned char *const, 6> faces, std::size_t faceBytes) -> std::uint64_t
{
    std::uint64_t hash = fnv1a64({});
    for (const unsigned char *face : faces) {
        hash = fnv1a64(std::as_bytes(std::span<const unsigned char>(face, faceBytes)), hash);
    }
    return hash;
}

auto hashFiles(std::span<const std::filesystem::path> files) -> std::optional<std::uint64_t>
{
    std::uint64_t hash = fnv1a64({});
    for (const std::filesystem::path &file : files) {
        const std::optional<std::vector<char>> bytes = antfrastructure::file_read::read_bytes(file);
        if (!bytes || bytes->empty()) { return std::nullopt; }
        const std::string name = antfrastructure::utf8_paths::utf8_text(file.filename());
        hash = fnv1a64(std::as_bytes(std::span<const char>(name.data(), name.size())), hash);
        hash = fnv1a64(std::as_bytes(std::span<const char>(bytes->data(), bytes->size())), hash);
    }
    return hash;
}

auto serializeAmbientBakeKey(const AmbientBakeKey &key) -> std::vector<std::byte>
{
    std::vector<std::byte> out;
    out.reserve(kAmbientBakeKeyBytes);
    putU64(out, key.skyboxFacesHash);
    putU32(out, key.skyboxFaceSize);
    putU32(out, key.skyboxFormat);
    putU32(out, std::bit_cast<std::uint32_t>(key.skyYaw));
    putU64(out, key.shaderHash);
    putU32(out, key.vendorId);
    putU32(out, key.deviceId);
    putU32(out, key.driverVersion);
    for (const std::uint8_t byte : key.pipelineCacheUuid) { out.push_back(static_cast<std::byte>(byte)); }
    for (const std::uint32_t value : { key.cubeFormat,
           key.lutFormat,
           key.environmentSize,
           key.environmentMips,
           key.irradianceSize,
           key.prefilterSize,
           key.prefilterMips,
           key.prefilterSamples,
           key.brdfLutSize,
           key.bakeRevision }) {
        putU32(out, value);
    }
    return out;
}

auto ambientBakeCachePath(const std::filesystem::path &directory, const AmbientBakeKey &key) -> std::filesystem::path
{
    const std::uint64_t hash = fnv1a64(serializeAmbientBakeKey(key));
    std::array<char, 17> hex{};
    static constexpr std::array<char, 16> kDigits = {
        '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'
    };
    for (std::size_t i = 0; i < 16; ++i) { hex[15 - i] = kDigits[(hash >> (4 * i)) & 0xFU]; }
    return directory / ("ibl-" + std::string(hex.data(), 16) + ".bin");
}

auto encodeAmbientBakeCache(const AmbientBakeKey &key, std::span<const std::byte> payload) -> std::vector<std::byte>
{
    const std::vector<std::byte> keyBytes = serializeAmbientBakeKey(key);
    std::vector<std::byte> out;
    out.reserve(kHeaderBytes + keyBytes.size() + kTrailerBytes + payload.size());
    for (const char c : kMagic) { out.push_back(static_cast<std::byte>(c)); }
    putU32(out, kAmbientBakeCacheFormatVersion);
    putU32(out, static_cast<std::uint32_t>(keyBytes.size()));
    out.insert(out.end(), keyBytes.begin(), keyBytes.end());
    putU64(out, static_cast<std::uint64_t>(payload.size()));
    putU64(out, fnv1a64(payload));
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

auto decodeAmbientBakeCache(std::span<const std::byte> file, const AmbientBakeKey &key, std::size_t payloadBytes)
  -> AmbientBakeCacheLoad
{
    if (file.size() < kHeaderBytes) { return rejected("shorter than its header"); }
    if (!std::equal(kMagic.begin(), kMagic.end(), file.begin(), [](char expected, std::byte actual) {
            return static_cast<std::byte>(expected) == actual;
        })) {
        return rejected("not an IBL cache file");
    }
    const std::uint64_t version = getLittleEndian(file.subspan(kMagic.size(), 4));
    if (version != kAmbientBakeCacheFormatVersion) {
        return rejected(
          "format version " + std::to_string(version) + ", expected " + std::to_string(kAmbientBakeCacheFormatVersion));
    }
    const std::vector<std::byte> expectedKey = serializeAmbientBakeKey(key);
    const std::uint64_t keyLength = getLittleEndian(file.subspan(kMagic.size() + 4, 4));
    if (keyLength != expectedKey.size()) { return rejected("a key of another length"); }
    if (file.size() < kHeaderBytes + expectedKey.size() + kTrailerBytes) { return rejected("truncated in its key"); }
    const std::span<const std::byte> storedKey = file.subspan(kHeaderBytes, expectedKey.size());
    if (!std::equal(storedKey.begin(), storedKey.end(), expectedKey.begin(), expectedKey.end())) {
        return rejected("the key of another bake");
    }
    const std::size_t trailer = kHeaderBytes + expectedKey.size();
    const std::uint64_t length = getLittleEndian(file.subspan(trailer, 8));
    if (length != payloadBytes) {
        return rejected("a payload of " + std::to_string(length) + " bytes, expected " + std::to_string(payloadBytes));
    }
    const std::span<const std::byte> payload = file.subspan(trailer + kTrailerBytes);
    if (payload.size() != payloadBytes) {
        return rejected("truncated or padded: " + std::to_string(payload.size()) + " payload bytes, expected "
                        + std::to_string(payloadBytes));
    }
    if (getLittleEndian(file.subspan(trailer + 8, 8)) != fnv1a64(payload)) {
        return rejected("its checksum does not match");
    }
    AmbientBakeCacheLoad load;
    load.status = AmbientBakeCacheStatus::Loaded;
    load.payload.assign(payload.begin(), payload.end());
    return load;
}

auto readAmbientBakeCache(const std::filesystem::path &directory, const AmbientBakeKey &key, std::size_t payloadBytes)
  -> AmbientBakeCacheLoad
{
    const std::filesystem::path path = ambientBakeCachePath(directory, key);
    const std::string file = antfrastructure::utf8_paths::utf8_text(path);
    if (!antfrastructure::file_read::file_exists(path)) {
        AmbientBakeCacheLoad missing;
        missing.file = file;
        return missing;
    }
    const std::optional<std::vector<char>> bytes = antfrastructure::file_read::read_bytes(path);
    AmbientBakeCacheLoad load =
      bytes ? decodeAmbientBakeCache(std::as_bytes(std::span<const char>(*bytes)), key, payloadBytes)
            : rejected("unreadable");
    load.file = file;
    return load;
}

auto writeAmbientBakeCache(const std::filesystem::path &directory,
  const AmbientBakeKey &key,
  std::span<const std::byte> payload) -> AmbientBakeCacheWrite
{
    const std::filesystem::path path = ambientBakeCachePath(directory, key);
    AmbientBakeCacheWrite write;
    write.file = antfrastructure::utf8_paths::utf8_text(path);
    std::error_code error;
    (void)std::filesystem::create_directories(directory, error);
    if (error) {
        write.reason = "cannot create its folder: " + error.message();
        return write;
    }

    std::filesystem::path temporary = path;
    temporary += temporarySuffix();
    const std::vector<std::byte> bytes = encodeAmbientBakeCache(key, payload);
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.close();
        if (!out) {
            (void)std::filesystem::remove(temporary, error);
            write.reason = "cannot write its temporary file";
            return write;
        }
    }
    std::filesystem::rename(temporary, path, error);
    if (error) {
        write.reason = "cannot rename its temporary file: " + error.message();
        std::error_code ignored;
        (void)std::filesystem::remove(temporary, ignored);
        return write;
    }
    write.written = true;
    return write;
}

auto ambientBakeCacheDirectory() -> std::optional<std::filesystem::path>
{
    const std::optional<std::string> value = environmentVariable(kAmbientBakeCacheVariable);
    if (!value || value->empty()) { return std::nullopt; }
    return std::filesystem::path(*value);
}

}// namespace Kataglyphis
