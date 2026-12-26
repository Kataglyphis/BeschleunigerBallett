#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace Kataglyphis {

// One BLAS and the TLAS instances over it, one per place its meshes are drawn at: a run of one model's meshes.
struct BlasPart
{
    uint32_t model = 0;
    uint32_t firstMesh = 0;
    uint32_t meshCount = 0;
    // A clip moves these meshes, so their BLAS is built to be updated in place and is never compacted.
    bool posed = false;
};

// At least one part a model: its still meshes, cut where `stillRuns` says their places change, then its posed ones.
[[nodiscard]] inline auto blasPartsOf(std::span<const uint32_t> meshCounts,
  std::span<const uint32_t> posedCounts,
  std::span<const std::vector<uint32_t>> stillRuns = {}) -> std::vector<BlasPart>
{
    std::vector<BlasPart> parts;
    for (std::size_t model = 0; model < meshCounts.size(); ++model) {
        const auto index = static_cast<uint32_t>(model);
        const uint32_t posed = model < posedCounts.size() ? std::min(posedCounts[model], meshCounts[model]) : 0U;
        const uint32_t still = meshCounts[model] - posed;
        uint32_t first = 0;
        const std::span<const uint32_t> runs =
          model < stillRuns.size() ? std::span<const uint32_t>(stillRuns[model]) : std::span<const uint32_t>{};
        for (const uint32_t run : runs) {
            const uint32_t held = std::min(run, still - first);
            if (held > 0U) { parts.push_back(BlasPart{ index, first, held, false }); }
            first += held;
        }
        if (first < still || (still == 0U && posed == 0U)) {
            parts.push_back(BlasPart{ index, first, still - first, false });
        }
        if (posed > 0U) { parts.push_back(BlasPart{ index, still, posed, true }); }
    }
    return parts;
}

// How many leading parts belong to the first `models` models.
[[nodiscard]] inline auto blasPartsOfModels(std::span<const BlasPart> parts, std::size_t models) -> std::size_t
{
    return static_cast<std::size_t>(
      std::ranges::find_if(parts, [models](const BlasPart &part) { return part.model >= models; }) - parts.begin());
}

// Each part's first mesh among the whole scene's, the instanceCustomIndex its hits add GeometryIndex() to.
[[nodiscard]] inline auto blasPartMeshBases(std::span<const BlasPart> parts, std::span<const uint32_t> meshBaseOffsets)
  -> std::vector<uint32_t>
{
    std::vector<uint32_t> bases;
    bases.reserve(parts.size());
    for (const BlasPart &part : parts) { bases.push_back(meshBaseOffsets[part.model] + part.firstMesh); }
    return bases;
}

// For each mesh of the scene its part's first TLAS instance; `placeCounts` says how often each part stands there.
[[nodiscard]] inline auto meshFirstInstances(std::span<const BlasPart> parts, std::span<const uint32_t> placeCounts)
  -> std::vector<uint32_t>
{
    std::vector<uint32_t> firsts;
    uint32_t instance = 0;
    for (std::size_t part = 0; part < parts.size(); ++part) {
        firsts.insert(firsts.end(), parts[part].meshCount, instance);
        instance += placeCounts[part];
    }
    return firsts;
}

}// namespace Kataglyphis
