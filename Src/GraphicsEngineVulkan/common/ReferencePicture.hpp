#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>

namespace Kataglyphis {

// Reference pictures from the path tracer, the Rust renderer's too: OxidANT's cxx_bridge/src/reference.rs.

// What a frame of `perFrame` samples adds to a mean of `held`; none once it holds `target`, 0 being no target.
auto referenceFrameSamples(std::uint32_t perFrame, std::uint64_t held, std::uint32_t target) -> std::uint32_t;

// Writes RGBA16F texels, top row first, as a Radiance .hdr file without their alpha. Empty when it worked, else why not.
auto saveRadianceHdr(const std::filesystem::path &path,
  std::span<const std::uint8_t> rgba16f,
  std::uint32_t width,
  std::uint32_t height) -> std::string;

}// namespace Kataglyphis
