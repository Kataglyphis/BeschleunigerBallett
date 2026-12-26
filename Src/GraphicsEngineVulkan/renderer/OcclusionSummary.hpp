#pragma once
#include <string>

namespace Kataglyphis {

// The line under the Occlusion row, OxidANT's: what the last counted frame drew of what the frustum kept.
[[nodiscard]] inline std::string occlusionSummary(bool culls, unsigned int drawn, unsigned int considered)
{
    if (!culls) { return "Off: every primitive in the frustum is drawn."; }
    const unsigned int culled = considered > drawn ? considered - drawn : 0U;
    return "Drew " + std::to_string(drawn) + " of " + std::to_string(considered) + " primitives in the frustum, "
           + std::to_string(culled) + " occluded.";
}

}// namespace Kataglyphis
