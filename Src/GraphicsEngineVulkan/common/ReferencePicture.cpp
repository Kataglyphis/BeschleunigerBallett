// Reference pictures from OxidANT; a plain translation unit, as the bridge header needs.
#include "common/ReferencePicture.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include <glm/gtc/packing.hpp>

#include "oxidant_bridge/reference.h"

namespace Kataglyphis {

namespace reference = kataglyphis::oxidant::reference;

auto referenceFrameSamples(std::uint32_t perFrame, std::uint64_t held, std::uint32_t target) -> std::uint32_t
{ return reference::frame_samples(perFrame, held, target); }

auto saveRadianceHdr(const std::filesystem::path &path,
  std::span<const std::uint8_t> rgba16f,
  std::uint32_t width,
  std::uint32_t height) -> std::string
{
    constexpr std::size_t kTexelBytes = 8U;
    std::vector<float> rgb;
    rgb.reserve(rgba16f.size() / kTexelBytes * 3U);
    for (std::size_t texel = 0; texel + kTexelBytes <= rgba16f.size(); texel += kTexelBytes) {
        for (std::size_t channel = 0; channel < 3U; ++channel) {
            const std::size_t at = texel + channel * 2U;
            rgb.push_back(glm::unpackHalf1x16(static_cast<std::uint16_t>(rgba16f[at] | (rgba16f[at + 1U] << 8U))));
        }
    }
    const std::u8string name = path.u8string();
    const std::vector<std::uint8_t> bytes(name.begin(), name.end());
    return std::string(reference::save_hdr(
      { bytes.data(), bytes.size() }, width, height, { rgb.data(), rgb.size() }));
}

}// namespace Kataglyphis
