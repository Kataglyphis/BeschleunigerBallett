#pragma once

#include <algorithm>
#include <cmath>

namespace Kataglyphis::Frontend {

// chip.rs's SWEEP_S: one sweep of the chip's bar while a load cannot count, in seconds.
inline constexpr double kLoadSweepSeconds = 1.5;

// The lit part of the bar, in shares of its length.
struct LoadSweep
{
    float from = 0.0F;
    float to = 0.0F;
};

// chip.rs's progress_bar without a fraction: a quarter of the bar runs in at the left and out at the right.
inline LoadSweep loadSweep(double seconds)
{
    const double sweeps = seconds / kLoadSweepSeconds;
    const auto head = static_cast<float>(sweeps - std::floor(sweeps)) * 1.25F;
    return { .from = std::max(head - 0.25F, 0.0F), .to = std::min(head, 1.0F) };
}

}// namespace Kataglyphis::Frontend
