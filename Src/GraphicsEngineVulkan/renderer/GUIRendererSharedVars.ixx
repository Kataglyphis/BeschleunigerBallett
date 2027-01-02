module;

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/SavedViews.hpp"
#include "renderer/DebugView.hpp"
#include "scene/SceneEdits.hpp"

export module kataglyphis.vulkan.gui_renderer_shared_vars;

// Re-exported: the feedback lists the loaded model's clips.
export import kataglyphis.vulkan.animation_clock;

export namespace Kataglyphis::VulkanRendererInternals::FrontendShared {
enum class RasterizationMode { Forward, Deferred };

// The samples a pixel of the forward pass takes; deferred shades a G-buffer of one, traced frames take rays instead.
enum class MsaaMode : std::uint8_t { Off, Four };

// The editor's labels, in MsaaMode's order.
inline constexpr std::array MSAA_MODE_LABELS = std::to_array<const char *>({ "Off", "4x" });

constexpr std::uint32_t msaaSamples(MsaaMode mode) { return mode == MsaaMode::Four ? 4U : 1U; }

// Which frames FXAA smooths after the tonemap: raster frames have MSAA in forward alone, traced ones may accumulate.
enum class FxaaMode : std::uint8_t { Off, Raster, Always };

// The editor's labels, in FxaaMode's order.
inline constexpr std::array FXAA_MODE_LABELS = std::to_array<const char *>({ "Off", "Raster", "Always" });

// A stage that cannot run (no set or pipeline) leaves the swapchain image to post, or nothing would write it.
constexpr bool fxaaFilters(FxaaMode mode, bool tracedFrame, bool stageReady)
{
    if (mode == FxaaMode::Off || !stageReady) { return false; }
    return mode == FxaaMode::Always || !tracedFrame;
}

// The display transform post applies, tonemappers.slang's TONEMAPPER_* in this order, as OxidANT's Tonemapper.
enum class Tonemapper : std::uint8_t { Aces, PbrNeutral, Agx };

// The editor's labels, in Tonemapper's order, the Rust editor's.
inline constexpr std::array TONEMAPPER_LABELS = std::to_array<const char *>({ "ACES", "PBR Neutral", "AgX" });

// The post chain's defaults and editor ranges, the Rust renderer's (its RendererSettings and the Renderer tab's POST).
inline constexpr float kDefaultExposureEv = 0.0F;
inline constexpr float kMinExposureEv = -4.0F;
inline constexpr float kMaxExposureEv = 4.0F;
inline constexpr float kDefaultAutoExposureSpeed = 3.0F;
inline constexpr float kMinAutoExposureSpeed = 0.1F;
inline constexpr float kMaxAutoExposureSpeed = 10.0F;
inline constexpr float kDefaultBloomStrength = 0.6F;
inline constexpr float kMaxBloomStrength = 2.0F;
inline constexpr float kDefaultColorTableStrength = 1.0F;
inline constexpr float kMaxColorTableStrength = 1.0F;
// render_core::hdr_display's nits, which hdrShown brings within the same ranges.
inline constexpr float kDefaultPaperWhite = 203.0F;
inline constexpr float kMinPaperWhite = 80.0F;
inline constexpr float kMaxPaperWhite = 500.0F;
inline constexpr float kDefaultPeak = 1000.0F;
inline constexpr float kMinPeak = 400.0F;
inline constexpr float kMaxPeak = 4000.0F;
inline constexpr float kDefaultSsaoStrength = 0.7F;
inline constexpr float kMaxSsaoStrength = 1.0F;
inline constexpr float kDefaultSsaoRadius = 0.6F;
inline constexpr float kMinSsaoRadius = 0.1F;
inline constexpr float kMaxSsaoRadius = 5.0F;
// render_core::picture_settings' for the reflections.
inline constexpr float kDefaultReflectionRoughness = 0.4F;
inline constexpr float kMinReflectionRoughness = 0.05F;
inline constexpr float kMaxReflectionRoughness = 1.0F;

// The editor's range; NaN and the infinities take the default, as every other setting the renderer reads.
inline float sanitizePostSetting(float value, float lowest, float highest, float fallback)
{ return std::isfinite(value) ? std::clamp(value, lowest, highest) : fallback; }

// Passes bracketed by GPU timestamp pairs in VulkanRenderer::record_commands.
// "Main" is forward/deferred rasterization or, in its place, the ray-/path-
// tracing stage, and times the one of Forward, GBuffer + DeferredLighting,
// RayTrace or PathTrace that drew inside it, the sky included, as Rust's
// scopes do. The GUI draws in the last pass that writes the swapchain image:
// "Fxaa" while FXAA filters the frame, else "Post".
enum class GpuTimedPass : int {
    Clouds = 0,
    ShadowCascades,
    Main,
    Forward,
    GBuffer,
    DeferredLighting,
    RayTrace,
    PathTrace,
    Post,
    CloudUpsample,
    PunctualShadows,
    Fxaa,
    Histogram,
    ExposureReduce,
    Bloom,
    Ssao,
    CloudShadow,
    Pose,
    Temporal,
    FogVolume,
    TracedOcclusion,
    Reflections,
    Particles,
    Count
};

// Single source of truth for the pass count: bumping this table is the only
// edit needed to add a pass, and the static_asserts below catch every other
// table that must stay in step with it.
inline constexpr std::array GPU_TIMED_PASS_NAMES = std::to_array<const char *>({
  "Clouds (compute)",
  "Shadow cascades",
  "Main (raster/RT)",
  "  Forward",
  "  G-buffer",
  "  Deferred lighting",
  "  Ray trace",
  "  Path trace",
  "Post (+ GUI)",
  "Clouds upsample",
  "Point/spot shadows",
  "FXAA + GUI",
  "Histogram",
  "Exposure",
  "Bloom",
  "  SSAO",
  "Cloud shadow",
  "Pose (compute)",
  "Temporal AA",
  "Fog volume",
  "  Traced shadows + AO",
  "  Reflections",
  "Particles",
});
inline constexpr int GPU_TIMED_PASS_COUNT = static_cast<int>(GPU_TIMED_PASS_NAMES.size());
// The Rust renderer's AVERAGE_WINDOW: the GUI and the renderer smooth pass times over the same frames.
inline constexpr std::uint32_t GPU_PASS_AVERAGE_WINDOW = 32;

// Machine-readable identifiers for the same passes, used as JSON keys by the
// KATAGLYPHIS_GPU_TIMING_JSON export. Separate from the display names above:
// those may be reworded for the GUI at will, while these are diffed between
// runs by tooling and must stay stable. A pass the Rust renderer times too
// takes its TimedPass::name() (BuildIntegrity.GpuTimingMatchesTheRustRenderersTaxonomy).
inline constexpr std::array GPU_TIMED_PASS_EXPORT_NAMES = std::to_array<const char *>({
  "Clouds",
  "ShadowCascades",
  "Main",
  "Forward",
  "GBuffer",
  "DeferredLighting",
  "RayTrace",
  "PathTrace",
  "Post",
  "CloudUpsample",
  "PunctualShadows",
  "Fxaa",
  "Histogram",
  "ExposureReduce",
  "Bloom",
  "Ssao",
  "CloudShadow",
  "Pose",
  "Temporal",
  "FogVolume",
  "TracedOcclusion",
  "Reflections",
  "Particles",
});

// The pass whose scope encloses each one, Count for a top-level pass: a frame sum adds only the top level.
inline constexpr std::array GPU_TIMED_PASS_PARENTS = std::to_array<GpuTimedPass>({
  GpuTimedPass::Count,
  GpuTimedPass::Count,
  GpuTimedPass::Count,
  GpuTimedPass::Main,
  GpuTimedPass::Main,
  GpuTimedPass::Main,
  GpuTimedPass::Main,
  GpuTimedPass::Main,
  GpuTimedPass::Count,
  GpuTimedPass::Count,
  GpuTimedPass::Count,
  GpuTimedPass::Count,
  GpuTimedPass::Count,
  GpuTimedPass::Count,
  GpuTimedPass::Count,
  GpuTimedPass::Main,
  GpuTimedPass::Count,
  GpuTimedPass::Count,
  GpuTimedPass::Count,
  GpuTimedPass::Count,
  GpuTimedPass::Main,
  GpuTimedPass::Main,
  GpuTimedPass::Count,
});

static_assert(GPU_TIMED_PASS_EXPORT_NAMES.size() == GPU_TIMED_PASS_NAMES.size(),
  "display and export name tables must stay parallel");
static_assert(GPU_TIMED_PASS_PARENTS.size() == GPU_TIMED_PASS_NAMES.size(),
  "the parent table must stay parallel to the name tables");
static_assert(static_cast<int>(GpuTimedPass::Count) == GPU_TIMED_PASS_COUNT,
  "GpuTimedPass::Count must track the pass name table");

struct GpuTimings
{
    // false when the graphics queue family reports timestampValidBits == 0.
    bool supported = false;
    /// Smoothed milliseconds per pass; < 0 means no sample yet or the pass is
    /// currently disabled/not recorded. Every element starts at the -1.0F
    /// "no sample" sentinel, for any GPU_TIMED_PASS_COUNT.
    ///
    /// \hideinitializer
    /// The initializer is an immediately-invoked lambda - valid C++ that
    /// Sphinx's C++ expression parser cannot read ("Error in postfix
    /// expression, expected primary expression or type"), which under -W
    /// failed the whole docs build. Hiding the initializer from Doxygen keeps
    /// the member documented and its meaning stated above in prose, without
    /// handing the doc toolchain an expression it has no grammar for.
    std::array<float, GPU_TIMED_PASS_COUNT> pass_ms = [] {
        std::array<float, GPU_TIMED_PASS_COUNT> a{};
        a.fill(-1.0F);
        return a;
    }();
};
static_assert(std::tuple_size_v<decltype(GpuTimings::pass_ms)> == GPU_TIMED_PASS_NAMES.size(),
  "GpuTimings::pass_ms must have one slot per timed pass");

struct VisibilityStats
{
    /// Meshes actually drawn by the raster path last frame; each place of a shared mesh counts as one.
    unsigned int meshes_drawn = 0;
    /// Meshes the raster path considered, culled or not.
    unsigned int meshes_total = 0;
    /// The draws the raster path recorded for the drawn ones; instances of one mesh in a row share one.
    unsigned int mesh_draw_calls = 0;
    /// Their triangles; those that the GPU chose to draw arrive with occlusion_drawn.
    std::uint64_t mesh_triangles = 0;
    /// Shadow casters actually drawn by the cascade pass last frame. Culled
    /// against the UNION of the cascade frusta, not the camera frustum - a
    /// caster visible to any cascade counts as drawn.
    unsigned int shadow_casters_drawn = 0;
    /// Shadow casters the cascade pass considered, culled or not.
    unsigned int shadow_casters_total = 0;
    /// What occlusion culling drew of the meshes it found in the frustum, counted by the GPU a swapchain cycle ago.
    unsigned int occlusion_drawn = 0;
    unsigned int occlusion_considered = 0;
    /// Meshes SSAO's depth prepass drew ahead of the forward pass, which meshes_drawn leaves out; 0 without one.
    unsigned int prepass_drawn = 0;
};

/// The renderer's GPU memory in bytes, over every heap: VMA's allocations and the blocks it took from the driver.
struct GpuMemoryUse
{
    std::uint64_t inUse = 0;
    std::uint64_t reserved = 0;
    std::uint32_t allocations = 0;
    std::uint32_t blocks = 0;
    /// The scene, post and traced targets at the size they are drawn at now.
    std::uint64_t passTargets = 0;
    /// What the driver counts for this program on the card, and what it lets it take before others make room; both 0
    /// without VK_EXT_memory_budget.
    std::uint64_t cardUse = 0;
    std::uint64_t cardBudget = 0;
};

/// The part of the swapchain image the docked GUI leaves to the scene, in fractions (0..1) of its width and
/// height, written by the GUI every frame. The renderer centres the projection on it; the default is the whole
/// image, which is also what a hidden GUI reports.
struct SceneViewport
{
    float x0 = 0.0F;
    float y0 = 0.0F;
    float x1 = 1.0F;
    float y1 = 1.0F;
};

/// What the editor sets for the renderer; part of the app-owned RenderSettings, read by the renderer each frame.
struct GUIRendererSharedVars
{
    RasterizationMode rasterizationMode = RasterizationMode::Forward;

    SceneViewport scene_viewport;
    // The editor's pixels to a point, which the line round the picked part follows; 0 while the editor is hidden.
    float editor_scale = 0.0F;

    // The selection; what a frame draws is drawnRenderMode() below.
    bool raytracing = false;
    bool pathTracing = false;

    bool shader_hot_reload_triggered = false;
    // F12: a PNG of the scene viewport without the editor, into the renderer's screenshot folder.
    bool screenshot_requested = false;
    // The scene's light before exposure and tonemap as an .hdr file, into the same folder.
    bool hdr_save_requested = false;
    /// CPU frustum culling. A switch rather than a constant because culling
    /// is the one optimisation that can silently delete visible geometry -
    /// when something goes missing, being able to turn it off tells you in
    /// one click whether culling is the cause. Gates the camera-frustum cull
    /// used by the two raster paths (VulkanRenderer::record_commands) AND
    /// the cascade-frustum cull in the shadow pass
    /// (CascadedShadowMap::recordCommands), so the checkbox answers "is
    /// culling why this is missing" for shadows too.
    bool frustum_culling_enabled = true;
    // The raster paths skip what nearer surfaces hide, drawing from the GPU's own lists; off, as in OxidANT.
    bool occlusion_culling_enabled = false;
    // Draws far meshes with fewer triangles, from levels a scene gets if this is on as it loads; off, as in OxidANT.
    bool lod_enabled = false;

    // Off by default, unlike the Rust renderer, whose forward pass always takes four.
    MsaaMode msaaMode = MsaaMode::Off;
    // Always by default: without MSAA, FXAA is the only anti-aliasing a raster frame gets.
    FxaaMode fxaaMode = FxaaMode::Always;
    // The mean of the last frames, each sampled at another place in its pixels; it stands in for FXAA while it runs.
    bool temporal_aa = false;

    // On, as the Rust renderer and the browser present; a toggle rebuilds the swapchain, whose present mode is fixed.
    bool vsync = true;

    // OxidANT's RenderScale: the scene targets' share of the output per side, which post upsamples to the output.
    float render_scale = 1.0F;
    // The app's AutoRenderScale moves render_scale toward the target; the renderer only reads the scale.
    bool render_scale_auto = false;
    float render_scale_target_fps = 60.0F;

    // Path-tracing quality controls. Both were hardcoded in the kernel (8/8,
    // with stale comments claiming 64/32); changing either mid-run resets the
    // accumulation history - a mean over two different estimators is biased.
    int pathTracingSamplesPerPixel = 8;
    int pathTracingMaxBounces = 8;
    // Samples per pixel after which the picture is done and only shown; 0 goes on.
    int pathTracingTargetSamples = 0;
    // The firefly clamp: the brightest a sample may be, in scene radiance; 0 is off.
    float pathTracingClampSample = 0.0F;
    // Depth of field in scene units: the lens's radius, 0 for a pinhole, and how far what stays sharp is.
    float pathTracingLensRadius = 0.0F;
    float pathTracingFocusDistance = 5.0F;
    // OxidANT's denoiser over the mean, along the surfaces, while it holds few samples.
    bool pathTracingDenoise = false;
    // OxidANT's sample_sky: surfaces also ask the bright parts of the sky for light, for the same mean with less noise.
    bool pathTracingSampleSky = true;
    // OxidANT's sample_emitters: the same for lamps and other glowing surfaces.
    bool pathTracingSampleEmitters = true;
    // The Rust editor's White furnace: one white surface under a uniform sky of radiance 1, without the sun.
    bool pathTracingFurnace = false;
    // One-shot, spent by applyRendererFeedback: the next path-traced frame starts the running mean over.
    bool pathTracingRestartRequested = false;

    // In stops before the tonemap; auto exposure overrides it.
    float exposure_ev = kDefaultExposureEv;
    // Meters the frame's luminance histogram on the GPU and adapts towards middle grey.
    bool auto_exposure = false;
    // The adaptation's rate per second; higher settles faster.
    float auto_exposure_speed = kDefaultAutoExposureSpeed;
    // How much of the half-resolution glow around radiance past white post adds; 0 turns the pass off.
    float bloom_strength = kDefaultBloomStrength;
    // ACES by default: the photo skybox enters as its inverse whatever the pick, so ACES shows it as shot.
    Tonemapper tonemapper = Tonemapper::Aces;
    // Under half a code of 8x8 Bayer noise in the encoded domain, so an 8-bit gradient shows no bands.
    bool dither = true;
    // Highlights brighter than white on a surface that takes them; a toggle rebuilds the swapchain.
    bool hdr = false;
    // How bright white and the editor show, and the brightest the display shows, in nits.
    float hdr_paper_white = kDefaultPaperWhite;
    float hdr_peak = kDefaultPeak;
    // How much of the loaded colour table's grade post mixes in; without a table nothing reads it.
    float color_table_strength = kDefaultColorTableStrength;
    // How far SSAO darkens the ambient and IBL light, never the direct light; 0 turns it and its prepass off.
    float ssao_strength = kDefaultSsaoStrength;
    // How far away an occluder still darkens a surface, in scene units.
    float ssao_radius = kDefaultSsaoRadius;
    // The deferred path finds the sun's shadow by rays to its disk, in place of the shadow maps and contact shadows.
    bool traced_shadows = false;
    // And how open its surfaces are to the sky by rays up to ssao_radius, in place of the depth buffer's horizons.
    bool traced_ao = false;
    // What a pixel casts for each of them a frame; the frames before and the neighbours steady it.
    int traced_rays_per_pixel = 1;
    // Takes the sky's diffuse light from where SSAO finds it open; nothing while rays find the occlusion.
    bool bent_normals = false;
    // The deferred path's smooth surfaces mirror what the picture shows, up to a roughness.
    bool reflections = false;
    float reflection_roughness = kDefaultReflectionRoughness;

    // One value of the surfaces in place of the lit picture; drawnSettings says what goes off with it.
    DebugView debug_view = DebugView::Off;
    // The kinds of lines over the scene, one DebugLineSet bit each; a traced frame has none.
    std::uint8_t debug_lines = 0;
};

// The manual EV a frame applies: the editor's range, the default for NaN.
inline float manualExposureEv(const GUIRendererSharedVars &vars)
{ return sanitizePostSetting(vars.exposure_ev, kMinExposureEv, kMaxExposureEv, kDefaultExposureEv); }

// The bloom strength a frame applies: the editor's range, the default for NaN; 0 records no bloom pass.
inline float frameBloomStrength(const GUIRendererSharedVars &vars)
{ return sanitizePostSetting(vars.bloom_strength, 0.0F, kMaxBloomStrength, kDefaultBloomStrength); }

// The share of the colour table's grade a frame applies: the editor's range, the default for NaN.
inline float frameTableStrength(const GUIRendererSharedVars &vars)
{ return sanitizePostSetting(vars.color_table_strength, 0.0F, kMaxColorTableStrength, kDefaultColorTableStrength); }

// The SSAO strength a frame applies: the editor's range, the default for NaN; 0 records no SSAO pass.
inline float frameSsaoStrength(const GUIRendererSharedVars &vars)
{ return sanitizePostSetting(vars.ssao_strength, 0.0F, kMaxSsaoStrength, kDefaultSsaoStrength); }

// The SSAO radius a frame applies: the editor's range, the default for NaN.
inline float frameSsaoRadius(const GUIRendererSharedVars &vars)
{ return sanitizePostSetting(vars.ssao_radius, kMinSsaoRadius, kMaxSsaoRadius, kDefaultSsaoRadius); }

// The roughness up to which a frame's surfaces mirror the picture; 0 records no reflections, which NaN asks for too.
inline float frameReflectionRoughness(const GUIRendererSharedVars &vars)
{
    if (!vars.reflections || std::isnan(vars.reflection_roughness)) { return 0.0F; }
    return std::clamp(vars.reflection_roughness, 0.0F, kMaxReflectionRoughness);
}

inline constexpr int kMaxTracedRaysPerPixel = 8;

// The rays a pixel casts for each traced share of a frame's light, within the editor's range.
inline std::uint32_t frameTracedRays(const GUIRendererSharedVars &vars)
{ return static_cast<std::uint32_t>(std::clamp(vars.traced_rays_per_pixel, 1, kMaxTracedRaysPerPixel)); }

/// Why the editor greys the traced shadows and AO; nullptr where a pick of them draws. `mode` is drawnRenderMode()'s.
inline const char *tracedOcclusionHint(bool rayTracing, int mode, RasterizationMode path)
{
    if (!rayTracing) { return "Traced shadows and AO need hardware ray tracing."; }
    if (mode != 0) { return "Ray and path tracing find their shadows by rays already."; }
    if (path != RasterizationMode::Deferred) { return "Traced shadows and AO need the deferred raster path."; }
    return nullptr;
}

/// A loaded glTF's first directional light: the unit direction towards it, as the editor stores it, and its colour.
struct PublishedSun
{
    std::array<float, 3> direction{ 0.0F, 1.0F, 0.0F };
    std::array<float, 3> color{ 1.0F, 1.0F, 1.0F };
};

/// Rust's Notice: a hint, such as the startup's notes, or a load that failed.
enum class NoticeKind : std::uint8_t { Hint, Error };

/// The status bar's colours for its notice line: Rust's TEXT_MUTED, WARNING and DANGER.
enum class NoticeTone : std::uint8_t { Muted, Warning, Danger };

/// What the renderer reports back for the editor to show, copied out of each per-frame call.
struct RendererFeedback
{
    /// A TLAS exists, so an RT/PT selection owns the frame; until then raster draws.
    bool tracingReady = false;
    /// The scene's model as the load named it, empty while it holds none.
    std::string loadedModelPath;
    /// What that model and its views go by: sceneName() of the path, in UTF-8.
    std::string loadedModelName;
    /// The loaded model's clips, which the inspector lists and the app plays; empty for a still one.
    std::vector<Kataglyphis::AnimationClip> animationClips;

    // Per-pass GPU timings.
    GpuTimings gpuTimings;

    /// Meshes submitted vs considered by the last recorded frame.
    ///
    /// Culling is otherwise invisible: it has no visual signature when it is
    /// working and none when it is wrong either - geometry simply is not
    /// there. These two numbers are what turn "something is missing" into
    /// "culling dropped it", and they are also the only way to see whether
    /// culling is doing anything at all in a given scene.
    VisibilityStats visibility;

    /// Read once a second.
    GpuMemoryUse memory;

    /// Set by the update a load landed in: the library row now showing, -1 when the library does not list it.
    std::optional<int> publishedModelIndex;

    /// Set with publishedModelIndex when the loaded model has a Sun, which becomes the editor's: OxidANT's rule.
    std::optional<PublishedSun> publishedSun;

    /// The loaded model's credit, which its licence asks the About window to show; empty for none.
    std::string loadedModelCredit;
    /// What the editor may change of the loaded model; null while there is none.
    std::shared_ptr<const Kataglyphis::EditableScene> editable;
    /// Rust's Notice: the startup notes or a failed load's error, shown until the next load starts; empty for none.
    std::string notice;
    NoticeKind noticeKind = NoticeKind::Hint;
    /// OxidANT's line for the load in flight; empty while none is.
    std::string loadProgress;
    /// Set by the update a load moved the camera in: the framing's shadow distance becomes the editor's.
    std::optional<float> publishedShadowDistance;
    /// Set by a framed load and by Frame the scene: the start view's field of view becomes the Camera tab's.
    std::optional<float> publishedFov;
    /// Set with publishedFov: the framing's fly speed, fitted to the scene's size, becomes the Camera tab's.
    std::optional<float> publishedFlySpeed;
    /// Set by the update that showed a saved view or flew on: what of it the editor's settings own.
    std::optional<Kataglyphis::SavedView> publishedView;
    /// The scene's saved views, which the Camera tab lists.
    std::vector<Kataglyphis::SavedView> savedViews;
    /// A flight through them moves the camera.
    bool fliesThroughViews = false;
    /// No skybox faces loaded, so the Skybox is OxidANT's procedural sky.
    bool skyIsAnalytic = false;
    /// A colour table is loaded, so the Grade row has something to mix in.
    bool gradesColors = false;
    /// The surface takes colours above white, so the HDR rows work.
    bool offersHdr = false;
    /// The device can draw what a shader listed, so the Occlusion row works.
    bool offersOcclusionCulling = false;
    /// The device has hardware ray queries, so the traced shadows' and AO's rows work.
    bool offersTracedOcclusion = false;
    /// The device shows a stage enough textures at once, so the reflections' rows work.
    bool offersReflections = false;
    /// The lit passes can bind the way SSAO's hidden light came from, so the bent normals' row works.
    bool offersBentNormals = false;

    /// Samples per pixel in the path tracer's running mean after the last frame it traced.
    uint64_t pathTracingAccumulatedSamples = 0;

    /// The EV post applied when this swapchain image last drew, one swapchain cycle ago; unset before one.
    std::optional<float> exposureEv;
};

/// The status bar's notice line and its tone: Rust's notice_text, the load in flight first, else the notice.
struct NoticeLine
{
    std::string_view text;
    NoticeTone tone = NoticeTone::Muted;
};

inline std::optional<NoticeLine> noticeLine(const RendererFeedback &feedback)
{
    if (!feedback.loadProgress.empty()) { return NoticeLine{ feedback.loadProgress, NoticeTone::Muted }; }
    if (feedback.notice.empty()) { return std::nullopt; }
    return NoticeLine{ feedback.notice,
        feedback.noticeKind == NoticeKind::Error ? NoticeTone::Danger : NoticeTone::Warning };
}

// 0 raster, 1 ray traced, 2 path traced: the one rule the renderer draws by and the editor shows.
constexpr int drawnRenderMode(bool raytracing, bool pathTracing, bool tracingAvailable)
{
    if (!tracingAvailable) { return 0; }
    if (pathTracing) { return 2; }
    return raytracing ? 1 : 0;
}

// Whether a frame of that drawnRenderMode() joins the mean of the last ones: a path-traced one keeps its own.
inline bool temporalResolves(const GUIRendererSharedVars &vars, int drawnMode)
{ return vars.temporal_aa && drawnMode != 2; }

// A drawnRenderMode() value as the renderer's logs name it.
constexpr const char *renderModeLogName(int drawnMode)
{
    if (drawnMode == 2) { return "path_tracing"; }
    return drawnMode == 1 ? "raytracing" : "rasterizer";
}
}// namespace Kataglyphis::VulkanRendererInternals::FrontendShared
