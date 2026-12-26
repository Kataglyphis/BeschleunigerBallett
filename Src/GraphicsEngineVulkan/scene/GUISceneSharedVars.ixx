module;

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>

export module kataglyphis.vulkan.gui_scene_shared_vars;

// Re-exported: the settings hold the scene's clock.
export import kataglyphis.vulkan.animation_clock;

// The one table of shadow-map resolutions; the combo's labels
// (GUISceneSharedVars::available_shadow_map_resolutions) and every consumer
// of shadow_map_res_index must derive from this array instead of re-typing
// their own copy, which is what let the GUI's label and the renderer's
// startup allocation drift apart (GUI claimed 4096, renderer built 2048).
export constexpr uint32_t kShadowMapResolutions[] = { 512, 1024, 2048, 4096 };

export inline constexpr int kShadowMapResolutionCount = static_cast<int>(std::size(kShadowMapResolutions));

// Range for the Sun tab's shadow "Distance" slider (GUI.cpp). One owner for the bounds,
// the same way kShadowMapResolutions is the one owner of the resolution control.
export inline constexpr float kMinShadowDistance = 5.0F;
export inline constexpr float kMaxShadowDistance = 500.0F;
// The Camera tab's field-of-view slider, which the renderer and a framed load hold the camera to.
export inline constexpr float kMinCameraFov = 20.0F;
export inline constexpr float kMaxCameraFov = 110.0F;
// What a view file may hold, OxidANT's View::check; a saved view or a flight goes past the slider's ends.
export inline constexpr float kMinViewFov = 1.0F;
export inline constexpr float kMaxViewFov = 170.0F;
// The Camera tab's fly speed in world units per second: OxidANT's fly_speed::SPEED_RANGE and DEFAULT_SPEED.
export inline constexpr float kMinCameraFlySpeed = 0.001F;
export inline constexpr float kMaxCameraFlySpeed = 1000000.0F;
export inline constexpr float kDefaultCameraFlySpeed = 10.0F;

// The other editor bounds OxidANT's setting_ranges() also reports; SceneSettingsDrift holds the two to each other.
// The lower cloud bounds are the marshal's floors (kMinCloudDensityMultiplier, kMinCloudMeshExtent).
export inline constexpr float kMinUnitSetting = 0.0F;
export inline constexpr float kMaxUnitSetting = 1.0F;
export inline constexpr float kMaxCloudDensityMultiplier = 1.0F;
export inline constexpr float kMaxCloudMeshExtent = 1000.0F;
export inline constexpr float kMinCloudMeshOffset = -200.0F;
export inline constexpr float kMaxCloudMeshOffset = 400.0F;
// Either way along each axis; 100 in both renderers (owner 2026-11-19).
export inline constexpr float kMaxCloudWindSpeed = 100.0F;
// The Sun's controls: Radiance, Size, Ambient, and each axis of the Direction drag (the way the light travels).
export inline constexpr float kMaxSunRadiance = 50.0F;
// Degrees across; 0 is a hard sun.
export inline constexpr float kMaxSunAngularSize = 10.0F;
export inline constexpr float kMaxAmbient = 2.0F;
// The computed sky's Haze: 0 is clean air, 1 a clear day's.
export inline constexpr float kMaxAtmosphereHaze = 10.0F;
export inline constexpr float kMaxAtmosphereDistance = 50.0F;
// The fog's controls: the share it hides a scene's size away, its height in such sizes, and phase_HG's g.
export inline constexpr float kMaxFogDensity = 0.95F;
export inline constexpr float kMinFogHeight = 0.02F;
export inline constexpr float kMaxFogHeight = 2.0F;
export inline constexpr float kMaxFogGlow = 0.9F;
export inline constexpr float kMaxSunDirectionAxis = 1.0F;

// Clamps out-of-range indices into [0, kShadowMapResolutionCount - 1] rather
// than silently falling through to 512 the way the old if/else chain did.
//
// In `Kataglyphis`, where the rest of the engine's API lives, and NOT at global
// scope - this was the only exported free function in the codebase that sat
// outside a namespace, and that is not merely a style point. Doxygen 1.15
// indexes an exported entity under both its .ixx file compound and its C++20
// module compound; it deduplicates namespace members, but for a global-scope
// free function Breathe is left with two IDENTICAL candidates and refuses to
// resolve either ("Unable to resolve function shadowResolutionForIndex with
// arguments (int) - Potential matches:" listing the same signature twice).
// Under Sphinx's -W that failed the entire docs build. Measured 2026-08-06,
// same tree, one variable: global scope 1 warning, namespaced 0.
//
// Callers inside Kataglyphis:: (VulkanRenderer's members) need no change -
// unqualified lookup finds it in the enclosing namespace.
export namespace Kataglyphis {

constexpr uint32_t shadowResolutionForIndex(int index)
{
    if (index < 0) index = 0;
    if (index >= kShadowMapResolutionCount) index = kShadowMapResolutionCount - 1;
    return kShadowMapResolutions[index];
}

/// The combo's index of `texels`; none for a resolution it does not list.
constexpr std::optional<int> shadowResolutionIndex(uint32_t texels)
{
    for (int index = 0; index < kShadowMapResolutionCount; ++index) {
        if (kShadowMapResolutions[index] == texels) { return index; }
    }
    return std::nullopt;
}

// The speed the camera flies at: the Camera tab's range, the default for NaN and the infinities.
inline float cameraFlySpeed(float speed)
{ return std::isfinite(speed) ? std::clamp(speed, kMinCameraFlySpeed, kMaxCameraFlySpeed) : kDefaultCameraFlySpeed; }

/// What the Camera tab's VIEWS section asks of the renderer.
enum class ViewAction : std::uint8_t { None, Show, Remove, Save, ToggleFlight };

/// One press there; `row` is the saved view's for Show and Remove.
struct ViewRequest
{
    ViewAction action = ViewAction::None;
    std::int32_t row = 0;
};

}// namespace Kataglyphis

export struct GUISceneSharedVars
{
    // OxidANT's SunSettings, the owner's Sun for both renderers (2026-11-19).
    float directional_light_radiance = 5.f;
    float directional_light_color[3] = { 1.f, 0.97f, 0.92f };
    // Towards the Sun, as OxidANT stores it; the Sun tab shows and edits the way the light travels.
    float directional_light_direction[3] = { 0.5f, 0.8f, 0.3f };
    // Degrees across, the real sun's: how fast shadows soften with the distance to what casts them.
    float directional_light_angular_size = 0.53f;
    // How strongly the sky lights the scene: the analytic ambient's scale, the Sky tab's Ambient slider.
    float directional_light_ambient = 0.35f;

    // Shadows
    // Index 2 ("2048") matches the pixel count VulkanRenderer::init actually
    // allocates at startup (via shadowResolutionForIndex below) without
    // needing a measurement of the 4x memory jump index 3 would cost.
    int shadow_map_res_index = 2;
    bool shadow_resolution_changed = false;
    // OxidANT's ShadowSettings::soft_edges: the sun's size spreads an edge in the maps' filter, not pcf_radius alone.
    bool soft_shadow_edges = true;
    int num_shadow_cascades = 3;// must stay <= CASCADE_COUNT (SceneUBO array size)
    int pcf_radius = 2;
    float cascaded_shadow_intensity = 0.65f;
    // How far shadows are fitted, independent of the camera far plane. The
    // camera sees 150 units in debug but the scene ends at ~36, and fitting
    // cascades to the far plane spread the shadow map over empty space
    // (measured 3.80 cm/texel over the subject, vs 3.04 at this distance).
    // Geometry past this is unshadowed, which is the intended trade.
    float shadow_distance = 60.f;
    // Blend between logarithmic (1) and uniform (0) cascade splits. Defaults
    // OFF because measurement did not support turning it on for the scenes we
    // ship: the win here came entirely from shadow_distance above. Raise it
    // only for a camera that sits close to its subject, where it does help
    // (1.52 -> 1.01 cm/texel at 0.35). See the table in CascadedShadowMap.cpp.
    float cascade_split_lambda = 0.f;
    // OxidANT's ShadowSettings::contact: how far off the caster of a contact shadow may stand, in scene units; 0 draws none.
    float contact_shadow_length = 0.0F;
    // Labels of kShadowMapResolutions, in the same order; index i's label
    // must always read as the pixel count shadowResolutionForIndex(i)
    // returns (pinned by ShadowResolutionUnit.EveryComboLabelMatchesThePixelCount).
    // clang-format off: BuildIntegrity's member parser reads `const char* name`, not `const char *name`.
    const char* available_shadow_map_resolutions[kShadowMapResolutionCount] = { "512", "1024", "2048", "4096" };
    // clang-format on
    static_assert(sizeof(available_shadow_map_resolutions) / sizeof(const char *)
                    == static_cast<std::size_t>(kShadowMapResolutionCount),
      "available_shadow_map_resolutions must have one label per kShadowMapResolutions entry");

    // Clouds
    int cloud_num_march_steps = 8;
    int cloud_num_march_steps_to_light = 3;
    float cloud_density_multiplier = 0.63f;
    float cloud_coverage_threshold = 0.493f;
    float cloud_pillowness = 0.966f;
    float cloud_cirrus_effect = 0.034f;
    bool cloud_powder_effect = true;
    // Marches a quarter of the pixels and upsamples by depth; on, as OxidANT's CloudSettings::half_resolution (owner 2026-11-16).
    bool cloud_half_resolution = true;
    // The clouds dim the sun on what lies below them; on, as OxidANT's CloudSettings::shadows (owner 2026-12-13).
    bool cloud_shadows = true;
    bool clouds_enabled = false;
    float cloud_mesh_scale[3] = { 630.f, 3.15f, 630.f };
    float cloud_mesh_offset[3] = { -0.364f, 367.f, -18.351f };
    // Units per second the noise drifts through the box: OxidANT's default, a fine noise tile every 15 s.
    float cloud_wind[3] = { 4.f, 0.f, 1.5f };

    // Shadows
    bool shadows_enabled = true;
    // Cube shadow maps for the first MAX_SHADOWED_PUNCTUAL_LIGHTS point and spot lights, raster modes only.
    bool punctual_shadows_enabled = true;

    // Skybox
    bool skybox_enabled = true;
    // The sky lights a place only as far as the scene lets it see the sky; on, as OxidANT's renderer.
    bool sky_visibility_enabled = true;
    // OxidANT's AtmosphereSettings: the sky computed from the sun and the air in the photo's place.
    bool atmosphere_enabled = false;
    float atmosphere_haze = 1.0F;
    // How many kilometres of air the scene's size stands for; 0 leaves the scene clear.
    float atmosphere_distance = 0.0F;
    // Fog over the scene's bottom, measured in the scene's own size: OxidANT's FogSettings.
    bool fog_enabled = false;
    float fog_density = 0.4F;
    float fog_height = 0.2F;
    float fog_glow = 0.6F;

    // Camera
    // 45 mirrors Camera's own default (Camera.cpp's NDEBUG and debug
    // initialisers both use 45.F) - the two must not drift apart. Scope:
    // FOV only. near_plane/far_plane stay unexposed here because their
    // Camera defaults are configuration-dependent (150 debug / 4000
    // release), so a single GUI default would contradict one of them;
    // that is a separate decision, not this one.
    float camera_fov = 45.0F;
    // W A S D's world units per second; a framed load sets it for the scene's size, as OxidANT's framing does.
    float camera_fly_speed = kDefaultCameraFlySpeed;
    // The Camera tab's Frame the scene: the renderer puts the camera back at the loaded scene's start view.
    bool frame_scene_requested = false;
    // The Camera tab's VIEWS rows and buttons, for the renderer's next update.
    Kataglyphis::ViewRequest view_request;

    // Model selection
    int selected_model_index = -1;
    bool model_reload_requested = false;
    bool model_transform_changed = false;
    float model_position[3] = { 0.f, 0.f, 0.f };
    float model_rotation[3] = { 0.f, 0.f, 0.f };

    // The app plays it on every frame, and a load that lands starts it over.
    Kataglyphis::AnimationClock animation;
};
