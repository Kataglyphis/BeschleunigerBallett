#pragma once

#include <cstdint>

namespace Kataglyphis {

// F12's picture, the Rust viewer's too: OxidANT's render_core::shot, asked in FrameMath.cpp.
struct Shot
{
    std::uint32_t width{ 0 };
    std::uint32_t height{ 0 };
    // How many it averages, since no frame follows it that would smooth it further.
    std::uint32_t frames{ 0 };
};

// Under temporal anti-aliasing, or of a screen whose path-traced mean holds `screenSamples`, 0 in any other mode.
auto shotOf(bool temporal, std::uint64_t screenSamples, std::uint32_t samplesPerFrame) -> Shot;

}// namespace Kataglyphis
