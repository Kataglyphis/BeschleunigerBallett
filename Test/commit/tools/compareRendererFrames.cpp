// Grades a C++ and a Rust frame with GoldenMetrics.hpp's verdict: compare-renderer-pixels.sh's half that reads PNGs.

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include "RendererFrameVerdict.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

using Kataglyphis::Test::GoldenMetrics::frame_structure;
using Kataglyphis::Test::GoldenMetrics::FrameStructure;
namespace frames = Kataglyphis::Test::RendererFrames;

struct LoadedFrame
{
    std::optional<FrameStructure> structure;
    std::vector<uint8_t> rgba;
    int width = 0;
    int height = 0;
    bool unreadable = false;
};

// A missing file is an absent frame; one stb_image cannot decode is a broken capture.
LoadedFrame load_frame(const std::string &path)
{
    std::error_code error;
    if (path.empty() || !std::filesystem::is_regular_file(path, error)) { return {}; }
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc *pixels = stbi_load(path.c_str(), &width, &height, &channels, 4);
    if (pixels == nullptr || width <= 0 || height <= 0) {
        const char *reason = stbi_failure_reason();
        std::puts(
          std::format("FAIL {} is no image stb_image can read: {}.", path, reason != nullptr ? reason : "?").c_str());
        stbi_image_free(pixels);
        LoadedFrame broken;
        broken.unreadable = true;
        return broken;
    }
    const std::span<const stbi_uc> bytes(pixels, static_cast<size_t>(width) * static_cast<size_t>(height) * 4U);
    std::vector<uint8_t> rgba(bytes.begin(), bytes.end());
    stbi_image_free(pixels);
    const FrameStructure structure = frame_structure(rgba);
    return { .structure = structure, .rgba = std::move(rgba), .width = width, .height = height, .unreadable = false };
}

}// namespace

int main(int argc, char **argv)
{
    const std::span<char *> args(argv, static_cast<size_t>(argc));
    if (args.size() != 3U && args.size() != 4U) {
        std::puts(
          "usage: compareRendererFrames <cpp-vulkan.png> <rust-webgpu.png> [difference.png] (a missing file is an "
          "absent frame)");
        return frames::kExitFailed;
    }
    const LoadedFrame cpp = load_frame(args[1]);
    const LoadedFrame rust = load_frame(args[2]);
    if (cpp.unreadable || rust.unreadable) {
        std::puts("=== PIXEL COMPARISON FAILED (exit code 1) ===");
        return frames::kExitFailed;
    }
    if (cpp.structure && rust.structure && (cpp.width != rust.width || cpp.height != rust.height)) {
        std::puts(
          std::format("FAIL C++ drew {}x{}, Rust {}x{}.", cpp.width, cpp.height, rust.width, rust.height).c_str());
        return frames::kExitFailed;
    }
    const std::optional<frames::PixelDifference> pixels = frames::pixel_difference(cpp.rgba, rust.rgba);
    const frames::Verdict verdict = frames::grade_renderer_frames(cpp.structure, rust.structure, pixels);
    for (const std::string &line : verdict.lines) { std::puts(line.c_str()); }
    if (pixels && args.size() == 4U) {
        const std::vector<uint8_t> image = frames::difference_image(cpp.rgba, rust.rgba);
        if (stbi_write_png(args[3], cpp.width, cpp.height, 4, image.data(), cpp.width * 4) == 0) {
            std::puts(std::format("FAIL could not write {}.", args[3]).c_str());
            return frames::kExitFailed;
        }
    }
    return verdict.exit_code;
}
