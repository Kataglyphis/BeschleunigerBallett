// CPU-only pixel metrics for the goldens, so goldenMetricsSuite.cpp can test them without a GPU.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <vector>

#include <glm/glm.hpp>

// The leaf alone: tools without Vulkan's headers include this file.
#include "../../../third_party/OxidANT/shaders/common/scene_depth.slang"

namespace Kataglyphis::Test::GoldenMetrics {

// A rectangular pixel region, half-open in both axes: [x0,x1) x [y0,y1).
struct Crop
{
    uint32_t x0;
    uint32_t x1;
    uint32_t y0;
    uint32_t y1;
};

// The right-hand region the goldens' thresholds were tuned on; EngineHarness hides the editor.
inline Crop panel_free_crop(uint32_t w, uint32_t h)
{ return Crop{ (w * 18U) / 25U, (w * 49U) / 50U, h / 20U, (h * 19U) / 20U }; }

// Isolates the right-hand wall a second model puts in frame, for the texture-detail golden.
inline Crop card_crop(uint32_t w, uint32_t h)
{ return Crop{ (w * 37U) / 50U, (w * 49U) / 50U, h / 20U, (h * 19U) / 20U }; }

// Rec. 709 luma of one RGBA8 pixel, on a 0..255 scale.
inline double luminance_of(const std::vector<uint8_t> &rgba, size_t pixel)
{
    const size_t base = pixel * 4U;
    return 0.2126 * static_cast<double>(rgba[base]) + 0.7152 * static_cast<double>(rgba[base + 1U])
           + 0.0722 * static_cast<double>(rgba[base + 2U]);
}

// Mean Rec. 709 luminance within `crop` (0..255), so goldens compare brightness without the overlay.
inline double mean_luminance_in_crop(const std::vector<uint8_t> &rgba, uint32_t w, uint32_t /*h*/, Crop crop)
{
    double sum = 0.0;
    size_t count = 0;
    for (uint32_t y = crop.y0; y < crop.y1; ++y) {
        for (uint32_t x = crop.x0; x < crop.x1; ++x) {
            sum += luminance_of(rgba, static_cast<size_t>(y) * w + x);
            ++count;
        }
    }
    return count > 0U ? sum / static_cast<double>(count) : 0.0;
}

// Mean Rec. 709 luma of an RGBA8 capture over a square around (cx, cy).
inline double
  mean_luminance_in_square(const std::vector<uint8_t> &rgba, uint32_t w, uint32_t cx, uint32_t cy, uint32_t half)
{
    double sum = 0.0;
    size_t count = 0;
    for (uint32_t y = cy - half; y < cy + half; ++y) {
        for (uint32_t x = cx - half; x < cx + half; ++x) {
            sum += luminance_of(rgba, static_cast<size_t>(y) * w + x);
            ++count;
        }
    }
    return count > 0U ? sum / static_cast<double>(count) : 0.0;
}

// The one bucket rule, Compare-RendererPixels.ps1's too: the nearest level, as a floor puts 62 greys a level low.
inline size_t luminance_bucket(double luma)
{ return static_cast<size_t>(std::floor(std::clamp(luma, 0.0, 255.0) + 0.5)); }

// Mean luminance over the whole frame, on a 0..255 scale.
inline double mean_luminance(const std::vector<uint8_t> &rgba)
{
    const size_t pixel_count = rgba.size() / 4U;
    if (pixel_count == 0U) { return 0.0; }

    double sum = 0.0;
    for (size_t pixel = 0; pixel < pixel_count; ++pixel) { sum += luminance_of(rgba, pixel); }
    return sum / static_cast<double>(pixel_count);
}

// Over the pixel count, not one less, as the PowerShell copy divides.
inline double luminance_stddev(const std::vector<uint8_t> &rgba)
{
    const size_t pixel_count = rgba.size() / 4U;
    if (pixel_count < 2U) { return 0.0; }

    const double mean = mean_luminance(rgba);
    double accumulated = 0.0;
    for (size_t pixel = 0; pixel < pixel_count; ++pixel) {
        const double delta = luminance_of(rgba, pixel) - mean;
        accumulated += delta * delta;
    }
    return std::sqrt(accumulated / static_cast<double>(pixel_count));
}

inline double fraction_above(const std::vector<uint8_t> &rgba, double threshold)
{
    const size_t pixel_count = rgba.size() / 4U;
    if (pixel_count == 0U) { return 0.0; }

    size_t hits = 0;
    for (size_t pixel = 0; pixel < pixel_count; ++pixel) {
        if (luminance_of(rgba, pixel) > threshold) { ++hits; }
    }
    return static_cast<double>(hits) / static_cast<double>(pixel_count);
}

// A blank or single-colour frame collapses to a handful of buckets.
inline size_t distinct_luminance_buckets(const std::vector<uint8_t> &rgba)
{
    std::vector<bool> seen(256, false);
    const size_t pixel_count = rgba.size() / 4U;
    for (size_t pixel = 0; pixel < pixel_count; ++pixel) { seen[luminance_bucket(luminance_of(rgba, pixel))] = true; }
    return static_cast<size_t>(std::count(seen.begin(), seen.end(), true));
}

// RendersNonBlankFrame's verdict; Compare-RendererPixels.ps1 and compareRendererFrames hold both renderers to it.
inline constexpr double kFrameMinStddev = 2.0;
inline constexpr double kFrameLitLevel = 8.0;
inline constexpr double kFrameMinLitFraction = 0.05;
inline constexpr size_t kFrameMinBuckets = 8U;
// Both draw the golden's view with one shading (1.002 on llvmpipe), so the band only leaves room for drivers.
inline constexpr double kRendererMeanRatioMin = 0.9;
inline constexpr double kRendererMeanRatioMax = 1.1;

struct FrameStructure
{
    double mean = 0.0;
    double stddev = 0.0;
    double lit_fraction = 0.0;
    size_t buckets = 0;

    [[nodiscard]] bool has_structure() const { return stddev > kFrameMinStddev; }
    [[nodiscard]] bool is_lit() const { return lit_fraction > kFrameMinLitFraction; }
    [[nodiscard]] bool has_variety() const { return buckets > kFrameMinBuckets; }
    [[nodiscard]] bool passes() const { return has_structure() && is_lit() && has_variety(); }
};

inline FrameStructure frame_structure(const std::vector<uint8_t> &rgba)
{
    return FrameStructure{ mean_luminance(rgba),
        luminance_stddev(rgba),
        fraction_above(rgba, kFrameLitLevel),
        distinct_luminance_buckets(rgba) };
}

// Rust's mean over C++'s; a black C++ frame reads 10, out of range, as in the PowerShell copy.
inline double renderer_mean_ratio(const FrameStructure &cpp, const FrameStructure &rust)
{ return cpp.mean > 0.0 ? rust.mean / cpp.mean : 10.0; }

inline bool renderer_mean_ratio_holds(double ratio)
{ return ratio >= kRendererMeanRatioMin && ratio <= kRendererMeanRatioMax; }

// Fraction of `crop` whose colour moves more than 5 levels on any channel between `a` and `b`.
inline double
  swung_fraction(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, uint32_t w, uint32_t /*h*/, Crop crop)
{
    size_t swung = 0;
    size_t total = 0;
    for (uint32_t y = crop.y0; y < crop.y1; ++y) {
        for (uint32_t x = crop.x0; x < crop.x1; ++x) {
            const size_t base = (static_cast<size_t>(y) * w + x) * 4U;
            for (size_t c = 0; c < 3U; ++c) {
                if (std::abs(static_cast<int>(a[base + c]) - static_cast<int>(b[base + c])) > 5) {
                    ++swung;
                    break;
                }
            }
            ++total;
        }
    }
    return total > 0U ? static_cast<double>(swung) / static_cast<double>(total) : 0.0;
}

// Texture-detail proxy: fraction of `crop` whose right neighbour, also in `crop`, differs by more than `step` luma levels.
inline double
  detail_fraction(const std::vector<uint8_t> &rgba, uint32_t w, uint32_t /*h*/, Crop crop, double step = 6.0)
{
    if (crop.x1 == 0U || crop.x1 <= crop.x0 + 1U) { return 0.0; }
    size_t detailed = 0;
    size_t total = 0;
    for (uint32_t y = crop.y0; y < crop.y1; ++y) {
        for (uint32_t x = crop.x0; x < crop.x1 - 1U; ++x) {
            const size_t base = static_cast<size_t>(y) * w + x;
            if (std::abs(luminance_of(rgba, base) - luminance_of(rgba, base + 1U)) > step) { ++detailed; }
            ++total;
        }
    }
    return total > 0U ? static_cast<double>(detailed) / static_cast<double>(total) : 0.0;
}

// Shadow rig, warm sun of radiance 10: slab 38-41 levels off the sky; an edge pixel 5-11 in, a centred 0-3 (2026-10).
constexpr double SKY_SILHOUETTE_STEP = 20.0;
constexpr double SKY_SILHOUETTE_BLEND_MARGIN = 4.0;

// The first silhouette below the sky, per column: `columns` crossed it, `blended` had a pixel between sky and object.
struct SkySilhouette
{
    size_t columns = 0;
    size_t blended = 0;
    uint32_t first_row = std::numeric_limits<uint32_t>::max();
    uint32_t last_row = 0;
    double min_step = std::numeric_limits<double>::infinity();
    double max_step = 0.0;
};

// Walks down from the crop's top, which must be sky; a step there is geometry, never a shadow or texture edge.
inline SkySilhouette sky_silhouette(const std::vector<uint8_t> &rgba, uint32_t w, Crop crop)
{
    SkySilhouette result;
    for (uint32_t x = crop.x0; x < crop.x1; ++x) {
        const auto lum = [&](uint32_t y) { return luminance_of(rgba, static_cast<size_t>(y) * w + x); };
        uint32_t row = crop.y0 + 1U;
        while (row + 2U < crop.y1 && std::abs(lum(row) - lum(row - 1U)) <= SKY_SILHOUETTE_BLEND_MARGIN) { ++row; }
        if (row + 2U >= crop.y1) { continue; }
        const double sky = lum(row - 1U);
        // Two rows down: past a blend that straddles two rows, and still on the object.
        const double object = lum(row + 2U);
        if (std::abs(object - sky) <= SKY_SILHOUETTE_STEP) { continue; }
        ++result.columns;
        result.first_row = std::min(result.first_row, row);
        result.last_row = std::max(result.last_row, row);
        result.min_step = std::min(result.min_step, std::abs(object - sky));
        result.max_step = std::max(result.max_step, std::abs(object - sky));
        const double edge = lum(row);
        const double lo = std::min(sky, object);
        const double hi = std::max(sky, object);
        if (edge > lo + SKY_SILHOUETTE_BLEND_MARGIN && edge < hi - SKY_SILHOUETTE_BLEND_MARGIN) { ++result.blended; }
    }
    return result;
}

// An axis-aligned box in world space, for the shadow goldens' analytic caster.
struct WorldBox
{
    glm::vec3 lo;
    glm::vec3 hi;
};

// Whether origin + t * dir meets `box` for some t in [1e-4, t_max]; the slab method, so an axis-parallel ray is fine.
inline bool ray_hits_box(glm::vec3 origin,
  glm::vec3 dir,
  const WorldBox &box,
  float t_max = std::numeric_limits<float>::infinity())
{
    float t_near = 1e-4F;
    float t_far = t_max;
    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(dir[axis]) < 1e-8F) {
            if (origin[axis] < box.lo[axis] || origin[axis] > box.hi[axis]) { return false; }
            continue;
        }
        const float t0 = (box.lo[axis] - origin[axis]) / dir[axis];
        const float t1 = (box.hi[axis] - origin[axis]) / dir[axis];
        t_near = std::max(t_near, std::min(t0, t1));
        t_far = std::min(t_far, std::max(t0, t1));
    }
    return t_near <= t_far;
}

// A finite horizontal receiver: y = height over [x0, x1] x [z0, z1].
struct GroundRect
{
    float height;
    float x0;
    float x1;
    float z0;
    float z1;
};

enum class GroundPixel : uint8_t { NotGround, Lit, Shadowed };

// Per pixel, what an exact directional-light shadow test says the ground there is; the camera ray stops at the caster.
struct GroundShadowPrediction
{
    std::vector<GroundPixel> pixels;
    std::vector<glm::vec3> world;
};

// `inv_view_proj` maps Vulkan NDC (y down, reversed depth) to world space, as the renderer's camera matrices do.
inline GroundShadowPrediction predict_ground_shadow(const glm::mat4 &inv_view_proj,
  uint32_t w,
  uint32_t h,
  const GroundRect &ground,
  const WorldBox &caster,
  glm::vec3 light_travel)
{
    GroundShadowPrediction prediction{ std::vector<GroundPixel>(static_cast<size_t>(w) * h, GroundPixel::NotGround),
        std::vector<glm::vec3>(static_cast<size_t>(w) * h, glm::vec3(0.0F)) };
    const glm::vec3 to_light = -glm::normalize(light_travel);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            const float ndc_x = (static_cast<float>(x) + 0.5F) / static_cast<float>(w) * 2.0F - 1.0F;
            const float ndc_y = (static_cast<float>(y) + 0.5F) / static_cast<float>(h) * 2.0F - 1.0F;
            const glm::vec4 near_h = inv_view_proj * glm::vec4(ndc_x, ndc_y, NEAR_DEPTH, 1.0F);
            const glm::vec4 far_h = inv_view_proj * glm::vec4(ndc_x, ndc_y, FAR_DEPTH, 1.0F);
            const glm::vec3 origin = glm::vec3(near_h) / near_h.w;
            const glm::vec3 dir = glm::vec3(far_h) / far_h.w - origin;
            if (std::abs(dir.y) < 1e-8F) { continue; }
            const float t = (ground.height - origin.y) / dir.y;
            if (t <= 0.0F || t > 1.0F) { continue; }
            const glm::vec3 hit = origin + t * dir;
            if (hit.x < ground.x0 || hit.x > ground.x1 || hit.z < ground.z0 || hit.z > ground.z1) { continue; }
            // The caster between camera and ground hides the receiver; only a ray reaching the ground is compared.
            if (ray_hits_box(origin, hit - origin, caster, 0.9999F)) { continue; }
            const size_t pixel = static_cast<size_t>(y) * w + x;
            prediction.world[pixel] = hit;
            prediction.pixels[pixel] = ray_hits_box(hit, to_light, caster) ? GroundPixel::Shadowed : GroundPixel::Lit;
        }
    }
    return prediction;
}

// How a measured shadow mask agrees with the prediction, away from its edges; centroids in pixels.
struct ShadowAgreement
{
    size_t compared = 0;
    size_t agreeing = 0;
    size_t predicted_shadowed = 0;
    size_t measured_shadowed = 0;
    glm::dvec2 predicted_centroid{ 0.0 };
    glm::dvec2 measured_centroid{ 0.0 };

    [[nodiscard]] double agreement() const
    { return compared > 0U ? static_cast<double>(agreeing) / static_cast<double>(compared) : 0.0; }
};

// Compares only pixels whose whole (2 band + 1)^2 window is one predicted class: PCF and map texels blur the edge.
inline ShadowAgreement compare_shadow_masks(const std::vector<GroundPixel> &predicted,
  const std::vector<bool> &measured,
  uint32_t w,
  uint32_t h,
  uint32_t band)
{
    const size_t stride = static_cast<size_t>(w) + 1U;
    std::vector<uint32_t> lit_sum(stride * (h + 1U), 0U);
    std::vector<uint32_t> shadow_sum(stride * (h + 1U), 0U);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            const GroundPixel kind = predicted[static_cast<size_t>(y) * w + x];
            const size_t at = (static_cast<size_t>(y) + 1U) * stride + x + 1U;
            const auto accumulate = [&](std::vector<uint32_t> &sum, bool hit) {
                sum[at] = (hit ? 1U : 0U) + sum[at - 1U] + sum[at - stride] - sum[at - stride - 1U];
            };
            accumulate(lit_sum, kind == GroundPixel::Lit);
            accumulate(shadow_sum, kind == GroundPixel::Shadowed);
        }
    }
    ShadowAgreement result;
    glm::dvec2 predicted_sum{ 0.0 };
    glm::dvec2 measured_sum{ 0.0 };
    for (uint32_t y = band; y + band < h; ++y) {
        for (uint32_t x = band; x + band < w; ++x) {
            const size_t x0 = x - band;
            const size_t y0 = y - band;
            const size_t x1 = static_cast<size_t>(x) + band + 1U;
            const size_t y1 = static_cast<size_t>(y) + band + 1U;
            const auto window = [&](const std::vector<uint32_t> &sum) {
                return sum[y1 * stride + x1] - sum[y0 * stride + x1] - sum[y1 * stride + x0] + sum[y0 * stride + x0];
            };
            const auto area = static_cast<uint32_t>((x1 - x0) * (y1 - y0));
            const bool all_lit = window(lit_sum) == area;
            const bool all_shadowed = window(shadow_sum) == area;
            if (!all_lit && !all_shadowed) { continue; }
            const bool shadowed = measured[static_cast<size_t>(y) * w + x];
            const glm::dvec2 at(static_cast<double>(x), static_cast<double>(y));
            ++result.compared;
            if (shadowed == all_shadowed) { ++result.agreeing; }
            if (all_shadowed) {
                ++result.predicted_shadowed;
                predicted_sum += at;
            }
            if (shadowed) {
                ++result.measured_shadowed;
                measured_sum += at;
            }
        }
    }
    if (result.predicted_shadowed > 0U) {
        result.predicted_centroid = predicted_sum / static_cast<double>(result.predicted_shadowed);
    }
    if (result.measured_shadowed > 0U) {
        result.measured_centroid = measured_sum / static_cast<double>(result.measured_shadowed);
    }
    return result;
}

// post.slang's display encoding of one linear channel, on a 0..255 scale: Narkowicz ACES, then the exact sRGB curve.
inline double post_display_level(double linear)
{
    const double x = std::max(linear, 0.0);
    const double aces = std::clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
    const double srgb = aces < 0.0031308 ? aces * 12.92 : 1.055 * std::pow(aces, 1.0 / 2.4) - 0.055;
    return srgb * 255.0;
}

// tonemappers.slang's pick, TONEMAPPER_* and the editor's order.
inline constexpr std::uint32_t kTonemapperAces = 0U;
inline constexpr std::uint32_t kTonemapperPbrNeutral = 1U;
inline constexpr std::uint32_t kTonemapperAgx = 2U;

// tonemappers.slang's pbr_neutral_tonemap: Khronos PBR Neutral, linear display out.
inline std::array<double, 3> pbr_neutral_tonemap(std::array<double, 3> color)
{
    for (double &c : color) { c = std::max(c, 0.0); }
    const double low = std::min({ color[0], color[1], color[2] });
    const double offset = low < 0.08 ? low - 6.25 * low * low : 0.04;
    for (double &c : color) { c -= offset; }
    const double peak = std::max({ color[0], color[1], color[2] });
    constexpr double kStart = 0.76;
    if (peak < kStart) { return color; }
    constexpr double kD = 1.0 - kStart;
    const double new_peak = 1.0 - kD * kD / (peak + kD - kStart);
    const double g = 1.0 - 1.0 / (0.15 * (peak - new_peak) + 1.0);
    for (double &c : color) { c = c * (new_peak / peak) * (1.0 - g) + new_peak * g; }
    return color;
}

// tonemappers.slang's agx_tonemap: AgX's inset, log2 window, sigmoid fit, outset and 2.2 decode.
inline std::array<double, 3> agx_tonemap(const std::array<double, 3> &radiance)
{
    constexpr std::array<std::array<double, 3>, 3> kInset = { { { 0.842479062, 0.0784336, 0.0792237451 },
      { 0.0423282423, 0.878468637, 0.0791661275 },
      { 0.0423756549, 0.0784336, 0.879142974 } } };
    constexpr std::array<std::array<double, 3>, 3> kOutset = { { { 1.19687901, -0.0980208811, -0.0990297441 },
      { -0.0528968518, 1.15190313, -0.0989611768 },
      { -0.0529716355, -0.0980434501, 1.15107367 } } };
    constexpr double kMinEv = -12.47393;
    constexpr double kMaxEv = 4.026069;
    std::array<double, 3> curve{};
    for (std::size_t row = 0; row < 3U; ++row) {
        const double inset = kInset[row][0] * radiance[0] + kInset[row][1] * radiance[1] + kInset[row][2] * radiance[2];
        const double x = (std::clamp(std::log2(std::max(inset, 1e-10)), kMinEv, kMaxEv) - kMinEv) / (kMaxEv - kMinEv);
        curve[row] = x * (x * (x * (x * (x * (15.5 * x - 40.14) + 31.96) - 6.868) + 0.4298) + 0.1191) - 0.00232;
    }
    std::array<double, 3> display{};
    for (std::size_t row = 0; row < 3U; ++row) {
        const double outset = kOutset[row][0] * curve[0] + kOutset[row][1] * curve[1] + kOutset[row][2] * curve[2];
        display[row] = std::clamp(std::pow(std::max(outset, 0.0), 2.2), 0.0, 1.0);
    }
    return display;
}

// tonemappers.slang's apply_tonemapper: the linear display colour, any unknown pick drawing ACES.
inline std::array<double, 3> tonemapped_display(std::uint32_t tonemapper, const std::array<double, 3> &radiance)
{
    if (tonemapper == kTonemapperPbrNeutral) { return pbr_neutral_tonemap(radiance); }
    if (tonemapper == kTonemapperAgx) { return agx_tonemap(radiance); }
    std::array<double, 3> display{};
    for (std::size_t c = 0; c < 3U; ++c) {
        const double x = radiance[c];
        display[c] = std::clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
    }
    return display;
}

// post.slang's display levels for a radiance under `tonemapper`, on a 0..255 scale, before the dither and rounding.
inline std::array<double, 3> tonemapped_display_levels(std::uint32_t tonemapper, const std::array<double, 3> &radiance)
{
    std::array<double, 3> display = tonemapped_display(tonemapper, radiance);
    for (double &c : display) { c = (c < 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055) * 255.0; }
    return display;
}

// post_display_level's inverse below the clip: the linear radiance a 0..255 level shows, sRGB then ACES undone.
inline double post_linear_level(double display)
{
    const double srgb = std::clamp(display / 255.0, 0.0, 1.0);
    const double y = srgb <= 0.04045 ? srgb / 12.92 : std::pow((srgb + 0.055) / 1.055, 2.4);
    const double qa = 2.51 - 2.43 * y;
    const double qb = 0.03 - 0.59 * y;
    return (-qb + std::sqrt(qb * qb + 4.0 * qa * 0.14 * y)) / (2.0 * qa);
}

// constants.slang's MIN_ROUGHNESS and brdf.slang's NDF denominator guard; BuildIntegrity.FurnaceOracleUsesBrdfSlangsConstants pins both.
inline constexpr double kBrdfMinRoughness = 0.045;
inline constexpr double kBrdfNdfDenominatorGuard = 1e-20;

// brdf.slang's distribution_ggx, floor and guard included.
inline double ggx_distribution(double n_dot_h, double roughness)
{
    constexpr double PI = 3.14159265358979323846;
    const double floored = std::max(roughness, kBrdfMinRoughness);
    const double a2 = floored * floored * floored * floored;
    const double d = n_dot_h * n_dot_h * (a2 - 1.0) + 1.0;
    return a2 / (PI * std::max(d * d, kBrdfNdfDenominatorGuard));
}

// What a white surface returns of a uniform sky: brdf.slang's multiple-scattering gain makes it the whole sky.
inline constexpr double kWhiteFurnaceAlbedo = 1.0;

// brdf_sampled's white albedo before brdf.slang's multiple-scattering gain; a uniform grid missed narrow GGX lobes.
inline double white_single_scatter_albedo(double mu, double roughness, double metallic)
{
    constexpr double PI = 3.14159265358979323846;
    constexpr int STEPS = 320;
    // Rows outnumber columns: where the horizon cuts a rough lobe, the error follows the row height (2048x128: < 1e-4).
    constexpr int CDF_ROWS = 2048;
    constexpr int AZIMUTH_COLUMNS = 128;
    // The cells follow the floored lobe distribution_ggx evaluates; smith_k_sampled floors its roughness the same way.
    const double floored = std::max(roughness, kBrdfMinRoughness);
    const double a2 = floored * floored * floored * floored;
    const double k = floored * floored / 2.0;
    const double f0 = 0.04 + 0.96 * metallic;
    const auto smith = [k](double cosine) { return cosine / std::max(cosine * (1.0 - k) + k, 1e-6); };
    const glm::dvec3 v(std::sqrt(std::max(0.0, 1.0 - mu * mu)), 0.0, mu);
    const double n_dot_v = std::max(mu, 1e-4);
    const auto fresnel = [f0, &v](const glm::dvec3 &h) {
        return f0 + (1.0 - f0) * std::pow(std::clamp(1.0 - glm::dot(h, v), 0.0, 1.0), 5.0);
    };

    double diffuse = 0.0;
    for (int i = 0; i < STEPS; ++i) {
        const double theta = (static_cast<double>(i) + 0.5) / STEPS * PI * 0.5;
        const double n_dot_l = std::cos(theta);
        for (int j = 0; j < STEPS; ++j) {
            const double phi = (static_cast<double>(j) + 0.5) / STEPS * 2.0 * PI;
            const glm::dvec3 l(std::sin(theta) * std::cos(phi), std::sin(theta) * std::sin(phi), n_dot_l);
            const double lambert = (1.0 - fresnel(glm::normalize(v + l))) * (1.0 - metallic) / PI;
            diffuse += lambert * n_dot_l * std::sin(theta);
        }
    }
    diffuse *= (PI * 0.5 / STEPS) * (2.0 * PI / STEPS);

    // Each cell holds the same share of the unguarded D(h) n.h, and dl = 4 (v.h) dh: it weighs f n.l 4 (v.h) / (D n.h).
    double specular = 0.0;
    for (int i = 0; i < CDF_ROWS; ++i) {
        const double xi = (static_cast<double>(i) + 0.5) / CDF_ROWS;
        const double n_dot_h = std::sqrt((1.0 - xi) / (1.0 + (a2 - 1.0) * xi));
        const double sin_h = std::sqrt(std::max(0.0, 1.0 - n_dot_h * n_dot_h));
        const double d = n_dot_h * n_dot_h * (a2 - 1.0) + 1.0;
        const double density = a2 / (PI * d * d) * n_dot_h;
        const double ndf = ggx_distribution(n_dot_h, roughness);
        for (int j = 0; j < AZIMUTH_COLUMNS; ++j) {
            const double phi = (static_cast<double>(j) + 0.5) / AZIMUTH_COLUMNS * 2.0 * PI;
            const glm::dvec3 h(sin_h * std::cos(phi), sin_h * std::sin(phi), n_dot_h);
            const double v_dot_h = glm::dot(v, h);
            const double n_dot_l = 2.0 * v_dot_h * n_dot_h - v.z;
            if (v_dot_h <= 0.0 || n_dot_l <= 0.0) { continue; }
            const double f =
              ndf * smith(n_dot_v) * smith(n_dot_l) * fresnel(h) / std::max(4.0 * n_dot_v * n_dot_l, 1e-6);
            specular += f * n_dot_l * 4.0 * v_dot_h / density;
        }
    }
    specular /= static_cast<double>(CDF_ROWS) * AZIMUTH_COLUMNS;
    return diffuse + specular;
}

}// namespace Kataglyphis::Test::GoldenMetrics
