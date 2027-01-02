module;
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "common/SavedViews.hpp"
#include "common/SceneUboMarshal.hpp"
#include "common/Utilities.hpp"
#include "common/host_device_shared_vars.hpp"
#include "gui/DoubleClickWindow.hpp"
#include "gui/LoadSweep.hpp"
#include "gui/SceneTools.hpp"
#include "renderer/DebugLines.hpp"
#include "renderer/DebugView.hpp"
#include "renderer/LevelOfDetail.hpp"
#include "renderer/OcclusionSummary.hpp"
#include "renderer/Particles.hpp"
#include "scene/ModelPicker.hpp"
#include "scene/SceneEdits.hpp"
#include "scene/atmospheric_effects/clouds/CloudDispatch.hpp"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
#include <imgui_internal.h>
#include <vulkan/vulkan.hpp>

module kataglyphis.vulkan.gui;

import kataglyphis.shared.frontend.common_gui_panels;
import kataglyphis.shared.frontend.key_bindings;
import kataglyphis.shared.imgui.fonts;
import kataglyphis.shared.imgui.layout;
import kataglyphis.shared.imgui.style;
import kataglyphis.shared.imgui.widgets;
import kataglyphis.vulkan.adapter_choices;

import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.gltf_loader;
import kataglyphis.vulkan.imgui_functions;
import kataglyphis.vulkan.oxidant_diagnostics;
import kataglyphis.vulkan.quality_preset;
import kataglyphis.vulkan.queue_family_indices;
import kataglyphis.vulkan.render_scale;
import kataglyphis.vulkan.user_settings;
import kataglyphis.vulkan.window;
import kataglyphis.vulkan.scene_config;

using namespace Kataglyphis::Frontend;

// Named rather than anonymous: GUI::StudioState below is a member of an exported class and holds these.
namespace Kataglyphis::Frontend::gui_detail {
enum class InspectorTab : std::uint8_t { Model, Sun, Camera, Sky, Renderer };
enum class SceneObject : std::uint8_t { Model, Sun, Camera, Skybox, Clouds, Renderer };

// The splitters move the docks; the window caps them, so the scene keeps the most.
inline constexpr float kMaxSceneDockShare = 0.3F;
inline constexpr float kMaxInspectorDockShare = 0.4F;
inline constexpr float kMaxProfilerDockShare = 0.45F;
// The least of the scene a dock may leave; a smaller window drops docks instead of overlapping them.
inline constexpr float kMinSceneViewWidth = 320.0F;
inline constexpr float kMinSceneViewHeight = 180.0F;

inline constexpr std::size_t kFrameTimeHistory = 120;
}// namespace Kataglyphis::Frontend::gui_detail

namespace Kataglyphis::Frontend {
struct GUI::StudioState
{
    KataglyphisFonts fonts{};
    // 0 makes the first render() apply the theme at the window's real content scale.
    float appliedScale = 0.0F;
    // What the user set, at UI scale 1.
    EditorLayout layout = defaultEditorLayout();
    float previousDeltaTime = 0.0F;

    // The status bar's notice as the last frame drew it, for the tests.
    std::string drawnNotice;
    std::optional<VulkanRendererInternals::FrontendShared::NoticeTone> drawnNoticeTone;
    // The viewport chip's text alike.
    std::string drawnChip;

    bool showStyleEditor = false;
    bool showMetrics = false;
    bool openAbout = false;
    bool releaseFocus = true;

    StudioSplitterDrag sceneDrag;
    StudioSplitterDrag inspectorDrag;
    StudioSplitterDrag profilerDrag;

    SceneTools tools;
    ToolCamera toolCamera;
    // The emitter whose values the Model tab shows.
    std::size_t chosenEmitter = 0;
    // The light alike.
    std::size_t chosenLight = 0;
    std::optional<PickedPart> picked;
    ToolRequest toolRequest;

    gui_detail::SceneObject selection = gui_detail::SceneObject::Model;
    // Set when the selection changed outside the tab bar, and at start (a new bar opens tab one), so the bar follows.
    bool selectionChanged = true;

    // Indices into sceneConfig's model list in display order; the list itself stays the renderer's order.
    std::vector<std::size_t> libraryOrder;
    // Each row's credit, read at its first hover; reset with the order when the library changes.
    std::vector<std::optional<std::string>> libraryCredits;
    // The library row a click picked; -1 follows the loaded model. Loading takes a double-click, Enter or Load.
    int libraryCursor = -1;
    // Frame focus last sat on the clicked row; Enter needs it there on every frame since the click.
    int libraryPickFrame = -1;
    ImGuiID libraryPickId = 0;
    bool scrollLibraryToCurrent = true;

    std::array<float, gui_detail::kFrameTimeHistory> frameTimesMs{};
    std::size_t nextFrameTime = 0;
    std::size_t frameTimeCount = 0;

    std::string deviceName;
    std::string oxidantVersion;
    std::uint32_t apiVersion = 0;
    bool cpuDevice = false;
    // The relaunch name set by the Renderer tab's Use, until RendererHost takes it.
    std::string adapterRequest;
    ImGuiTextFilter modelFilter;

    SettingsHistory steps;
    // The View menu's, until App::run takes it.
    PreferencesRequest preferencesRequest = PreferencesRequest::None;

    void recordFrameTime(float milliseconds)
    {
        frameTimesMs[nextFrameTime] = milliseconds;
        nextFrameTime = (nextFrameTime + 1) % frameTimesMs.size();
        frameTimeCount = std::min(frameTimeCount + 1, frameTimesMs.size());
    }
};
}// namespace Kataglyphis::Frontend

namespace {
using namespace Kataglyphis::Frontend::gui_detail;
using Kataglyphis::VulkanRendererInternals::FrontendShared::FXAA_MODE_LABELS;
using Kataglyphis::VulkanRendererInternals::FrontendShared::FxaaMode;
using Kataglyphis::VulkanRendererInternals::FrontendShared::MSAA_MODE_LABELS;
using Kataglyphis::VulkanRendererInternals::FrontendShared::MsaaMode;
using Kataglyphis::VulkanRendererInternals::FrontendShared::TONEMAPPER_LABELS;
using Kataglyphis::VulkanRendererInternals::FrontendShared::Tonemapper;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kMaxAutoExposureSpeed;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kMaxBloomStrength;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kMaxColorTableStrength;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kMaxExposureEv;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kMaxPaperWhite;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kMaxPeak;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kMaxReflectionRoughness;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kMaxSsaoRadius;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kMaxSsaoStrength;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kMaxTracedRaysPerPixel;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kMinReflectionRoughness;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kMinSsaoRadius;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kMinAutoExposureSpeed;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kMinExposureEv;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kMinPaperWhite;
using Kataglyphis::VulkanRendererInternals::FrontendShared::kMinPeak;
using Kataglyphis::VulkanRendererInternals::FrontendShared::GPU_TIMED_PASS_NAMES;
using Kataglyphis::VulkanRendererInternals::FrontendShared::NoticeLine;
using Kataglyphis::VulkanRendererInternals::FrontendShared::NoticeTone;
using Kataglyphis::VulkanRendererInternals::FrontendShared::RasterizationMode;
using Kataglyphis::VulkanRendererInternals::FrontendShared::SceneViewport;

#ifdef NDEBUG
constexpr const char *kBuildType = "Release";
#else
constexpr const char *kBuildType = "Debug";
#endif

constexpr const char *kRepositoryUrl = "https://github.com/Kataglyphis/BeschleunigerBallett";

constexpr std::array<const char *, 3> kRenderModeLabels = { "Raster", "Ray traced", "Path traced" };
constexpr std::array<const char *, 2> kRasterPathLabels = { "Forward", "Deferred" };
constexpr std::array<const char *, 2> kShadowSourceLabels = { "Maps", "Traced" };
constexpr std::array<const char *, 2> kOcclusionSourceLabels = { "GTAO", "Traced" };

// A saved view's mode as the Renderer tab names it.
constexpr auto viewModeLabel(Kataglyphis::ViewMode mode) -> const char *
{
    switch (mode) {
    case Kataglyphis::ViewMode::Deferred:
        return kRasterPathLabels[1];
    case Kataglyphis::ViewMode::RayTraced:
        return kRenderModeLabels[1];
    case Kataglyphis::ViewMode::PathTraced:
        return kRenderModeLabels[2];
    case Kataglyphis::ViewMode::Forward:
        break;
    }
    return kRasterPathLabels[0];
}
// Low, Medium, High and Ultra, OxidANT's QualityPreset::ALL.
constexpr std::size_t kQualityPresetCount = 4;
constexpr std::array kUiScaleSteps = { 0.85F, 1.0F, 1.15F, 1.3F, 1.5F };
constexpr std::array<const char *, kUiScaleSteps.size()> kUiScaleLabels = { "85 %",
    "100 %",
    "115 %",
    "130 %",
    "150 %" };

// Segment labels for the small integer controls; both bounds come from host_device_shared_vars.hpp.
constexpr std::array<const char *, 9> kDigitLabels = { "0", "1", "2", "3", "4", "5", "6", "7", "8" };
static_assert(
  CASCADE_COUNT < static_cast<int>(kDigitLabels.size()) && MAX_PCF_RADIUS < static_cast<int>(kDigitLabels.size()),
  "one digit label per cascade count and PCF radius");

struct TabInfo
{
    InspectorTab tab;
    const char *label;
    SceneObject primary;
};
constexpr std::array kInspectorTabs = {
    TabInfo{ InspectorTab::Model, "Model", SceneObject::Model },
    TabInfo{ InspectorTab::Sun, "Sun", SceneObject::Sun },
    TabInfo{ InspectorTab::Camera, "Camera", SceneObject::Camera },
    TabInfo{ InspectorTab::Sky, "Sky", SceneObject::Skybox },
    TabInfo{ InspectorTab::Renderer, "Renderer", SceneObject::Renderer },
};

struct ObjectInfo
{
    const char *name;
    StudioIcon icon;
    const char *kind;
};

constexpr auto objectInfo(SceneObject object) -> ObjectInfo
{
    switch (object) {
    case SceneObject::Model:
        return { "Model", StudioIcon::Cube, nullptr };
    case SceneObject::Camera:
        return { "Camera", StudioIcon::Camera, "Perspective" };
    case SceneObject::Skybox:
        return { "Skybox", StudioIcon::Mountain, nullptr };
    case SceneObject::Clouds:
        return { "Clouds", StudioIcon::Cloud, "Volumetric" };
    case SceneObject::Renderer:
        return { "Renderer", StudioIcon::Layers, nullptr };
    case SceneObject::Sun:
        break;
    }
    return { "Sun", StudioIcon::Sun, "Directional light" };
}

constexpr auto inspectorTabFor(SceneObject object) -> InspectorTab
{
    switch (object) {
    case SceneObject::Model:
        return InspectorTab::Model;
    case SceneObject::Camera:
        return InspectorTab::Camera;
    case SceneObject::Skybox:
    case SceneObject::Clouds:
        return InspectorTab::Sky;
    case SceneObject::Renderer:
        return InspectorTab::Renderer;
    case SceneObject::Sun:
        break;
    }
    return InspectorTab::Sun;
}

struct ModelPath
{
    std::string_view folder;
    std::string_view leaf;
};

// Splits at the last separator; scans on Windows mix backslashes into the display names.
auto splitModelPath(std::string_view name) -> ModelPath
{
    const std::size_t separator = name.find_last_of("/\\");
    if (separator == std::string_view::npos) { return { {}, name }; }
    return { name.substr(0, separator), name.substr(separator + 1) };
}

auto compareIgnoringCase(std::string_view lhs, std::string_view rhs) -> int
{
    const std::size_t common = std::min(lhs.size(), rhs.size());
    for (std::size_t index = 0; index < common; ++index) {
        const char left = ImToUpper(lhs[index]);
        const char right = ImToUpper(rhs[index]);
        if (left != right) { return (left < right) ? -1 : 1; }
    }
    if (lhs.size() == rhs.size()) { return 0; }
    return (lhs.size() < rhs.size()) ? -1 : 1;
}

auto libraryPath(std::span<const std::string> names, std::size_t index) -> ModelPath
{ return splitModelPath(sceneConfig::belowModelsFolder(names[index])); }

auto dockExtent(float preferred, float minimum, float maximumPixels, float scale) -> float
{
    const float lower = minimum * scale;
    return std::round(std::clamp(preferred * scale, lower, std::max(lower, maximumPixels)));
}

auto propertyLabelWidth() -> float
{
    const float fontSize = ImGui::GetFontSize();
    return std::round(std::clamp(ImGui::GetContentRegionAvail().x * 0.38F, fontSize * 5.5F, fontSize * 9.0F));
}

void mutedText(const char *text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, studio_palette::kTextMuted);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
}

// Two ways to the same share of the light, the second by rays.
void tracedPick(const char *id, bool &traced, std::span<const char *const> labels)
{
    int pick = traced ? 1 : 0;
    if (studioSegmented(id, &pick, labels, {}, -1.0F)) { traced = pick == 1; }
}

void mutedWrappedText(const char *text)
{
    ImGui::PushTextWrapPos(0.0F);
    mutedText(text);
    ImGui::PopTextWrapPos();
}

void formatApiVersion(std::span<char> out, std::uint32_t version)
{
    std::snprintf(out.data(),
      out.size(),
      "Vulkan %u.%u.%u",
      vk::apiVersionMajor(version),
      vk::apiVersionMinor(version),
      vk::apiVersionPatch(version));
}

// A caption on a frame-height line with a hairline under it; with `enabled`, a switch at its right end.
void captionLine(const char *caption, const char *toggleId = nullptr, bool *enabled = nullptr)
{
    const ImGuiStyle &style = ImGui::GetStyle();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = ImGui::GetFrameHeight();
    studioCaption(caption, height);
    if (enabled != nullptr) {
        ImGui::SameLine();
        ImGui::SetCursorScreenPos(ImVec2(origin.x + width - studioToggleWidth(), origin.y));
        studioToggle(toggleId, enabled);
    }
    const float rule = std::max(1.0F, style.SeparatorSize);
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(origin.x, origin.y + height - rule),
      ImVec2(origin.x + width, origin.y + height),
      ImGui::GetColorU32(ImGuiCol_Separator));
}

void sectionHeader(const char *caption, const char *toggleId = nullptr, bool *enabled = nullptr)
{
    ImGui::Dummy(ImVec2(0.0F, ImGui::GetStyle().ItemSpacing.y * 0.5F));
    captionLine(caption, toggleId, enabled);
}

void drawEllipsized(ImDrawList *drawList, ImVec2 pos, float maxX, std::string_view text, ImVec4 color)
{
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::RenderTextEllipsis(drawList,
      pos,
      ImVec2(maxX, pos.y + ImGui::GetTextLineHeight()),
      maxX,
      text.data(),
      text.data() + text.size(),
      nullptr);
    ImGui::PopStyleColor();
}

// Rust's status bar colours for a load in flight, a hint and a failed load.
ImVec4 noticeColor(NoticeTone tone)
{
    switch (tone) {
    case NoticeTone::Warning:
        return studio_palette::kWarning;
    case NoticeTone::Danger:
        return studio_palette::kDanger;
    case NoticeTone::Muted:
        break;
    }
    return studio_palette::kTextMuted;
}

struct RowSpec
{
    std::optional<StudioIcon> icon;
    std::string_view name;
    std::string_view detail;
    bool highlighted = false;
    bool marked = false;
    bool *visible = nullptr;
    const char *visibilityTooltip = nullptr;
    const char *action = nullptr;
    const char *tooltip = nullptr;
    // Built only while hovered, for a tooltip that reads a file.
    std::function<std::string()> tooltipText;
    ImGuiSelectableFlags flags = ImGuiSelectableFlags_None;
};

struct RowResult
{
    bool clicked = false;
    bool activated = false;
    bool action = false;
    ImGuiID id = 0;
};

// One line of the outliner or the library: `marked` draws the mint bar, `highlighted` the row fill.
auto listRow(const char *strId, const RowSpec &spec) -> RowResult
{
    RowResult result;
    ImGui::PushID(strId);
    const ImGuiStyle &style = ImGui::GetStyle();
    const float height = ImGui::GetFrameHeight();
    const float width = ImGui::GetContentRegionAvail().x;
    const float fontSize = ImGui::GetFontSize();
    const ImVec2 origin = ImGui::GetCursorScreenPos();

    ImGuiSelectableFlags flags = ImGuiSelectableFlags_AllowOverlap | spec.flags;
    flags |= ImGuiSelectableFlags_NoPadWithHalfSpacing;
    result.clicked = ImGui::Selectable("##row", spec.highlighted, flags, ImVec2(width, height));
    result.id = ImGui::GetItemID();
    result.activated =
      result.clicked
      && (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) || ImGui::IsKeyPressed(ImGuiKey_Enter, false)
          || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false));
    if (spec.tooltip != nullptr) { ImGui::SetItemTooltip("%s", spec.tooltip); }
    if (spec.tooltipText && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        const std::string text = spec.tooltipText();
        ImGui::SetTooltip("%s", text.c_str());
    }

    ImDrawList *drawList = ImGui::GetWindowDrawList();
    if (spec.marked) {
        drawList->AddRectFilled(origin,
          ImVec2(origin.x + std::max(2.0F, style.TabBarOverlineSize), origin.y + height),
          ImGui::GetColorU32(studio_palette::kAccent));
    }
    const bool shown = (spec.visible == nullptr) || *spec.visible;
    const float textY = origin.y + std::round((height - ImGui::GetTextLineHeight()) * 0.5F);
    float textX = origin.x + style.FramePadding.x;
    if (spec.icon.has_value()) {
        const ImVec4 iconColor =
          !shown ? studio_palette::kTextDisabled : (spec.marked ? studio_palette::kText : studio_palette::kTextMuted);
        drawStudioIcon(drawList,
          *spec.icon,
          ImVec2(textX, origin.y + std::round((height - fontSize) * 0.5F)),
          fontSize,
          ImGui::GetColorU32(iconColor));
        textX += fontSize + style.ItemInnerSpacing.x;
    }

    float contentRight = origin.x + width - style.FramePadding.x;
    if (spec.visible != nullptr) {
        // Placed so the eye's ink ends where a detail would end.
        const float buttonX = contentRight - std::round((height + fontSize) * 0.5F);
        ImGui::SetCursorScreenPos(ImVec2(buttonX, origin.y));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0F, 0.0F, 0.0F, 0.0F));
        if (studioIconButton(
              "##visible", *spec.visible ? StudioIcon::Eye : StudioIcon::EyeOff, spec.visibilityTooltip)) {
            *spec.visible = !*spec.visible;
        }
        ImGui::PopStyleColor();
        contentRight = buttonX + std::round((height - fontSize) * 0.5F) - style.ItemInnerSpacing.x;
    } else if (spec.action != nullptr) {
        // Row height, so the next row keeps its pitch without moving the cursor by hand.
        const float buttonWidth = ImGui::CalcTextSize(spec.action).x + style.FramePadding.x * 2.0F;
        const float buttonX = origin.x + width - buttonWidth;
        ImGui::SetCursorScreenPos(ImVec2(buttonX, origin.y));
        result.action = ImGui::Button(spec.action, ImVec2(buttonWidth, height));
        contentRight = buttonX - style.ItemInnerSpacing.x;
    }

    // The name keeps priority; the detail takes what is left and ellipsizes first.
    const float available = std::max(0.0F, contentRight - textX);
    const float gap = style.ItemSpacing.x;
    const float nameWidth = ImGui::CalcTextSize(spec.name.data(), spec.name.data() + spec.name.size()).x;
    float detailSpace = 0.0F;
    if (!spec.detail.empty()) {
        const float detailWidth = ImGui::CalcTextSize(spec.detail.data(), spec.detail.data() + spec.detail.size()).x;
        detailSpace = std::min(detailWidth, std::max(0.0F, available - std::min(nameWidth, available * 0.6F) - gap));
    }
    const float nameMax = textX + std::max(0.0F, available - ((detailSpace > 0.0F) ? detailSpace + gap : 0.0F));
    drawEllipsized(drawList,
      ImVec2(textX, textY),
      nameMax,
      spec.name,
      shown ? studio_palette::kText : studio_palette::kTextDisabled);
    if (detailSpace > 0.0F) {
        drawEllipsized(
          drawList, ImVec2(contentRight - detailSpace, textY), contentRight, spec.detail, studio_palette::kTextMuted);
    }
    ImGui::PopID();
    return result;
}

// The inspector's title row: object icon and name in the title size, then its kind in the muted body face.
void inspectorTitle(const ObjectInfo &info, std::string_view subtitle)
{
    ImGui::Dummy(ImVec2(0.0F, ImGui::GetStyle().ItemSpacing.y * 0.5F));
    ImGui::PushFont(nullptr, kKataglyphisUiFontPixels * kStudioTitleScale);
    const float title_ascent = ImGui::GetFontBaked()->Ascent;
    studioIconText(info.icon, ImGui::GetColorU32(studio_palette::kTextMuted));
    ImGui::SameLine();
    ImGui::TextUnformatted(info.name);
    ImGui::PopFont();
    if (subtitle.empty()) { return; }
    ImGui::SameLine();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::round(title_ascent - ImGui::GetFontBaked()->Ascent));
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float maxX = pos.x + ImGui::GetContentRegionAvail().x;
    drawEllipsized(ImGui::GetWindowDrawList(), pos, maxX, subtitle, studio_palette::kTextMuted);
    ImGui::Dummy(ImVec2(std::max(0.0F, maxX - pos.x), ImGui::GetTextLineHeight()));
}

void countRow(const char *name, unsigned int drawn, unsigned int total)
{
    std::array<char, 48> value{};
    std::snprintf(value.data(), value.size(), "%u / %u", drawn, total);
    const float fraction = (total > 0U) ? static_cast<float>(drawn) / static_cast<float>(total) : 0.0F;
    studioMetricRow(name, fraction, value.data(), total > 0U);
}

auto mebibytes(std::uint64_t bytes) -> double { return static_cast<double>(bytes) / (1024.0 * 1024.0); }

void memoryRow(const char *name, std::uint64_t bytes, std::uint64_t whole)
{
    std::array<char, 48> value{};
    std::snprintf(value.data(), value.size(), "%.1f MiB", mebibytes(bytes));
    const float fraction = (whole > 0U) ? static_cast<float>(bytes) / static_cast<float>(whole) : 0.0F;
    studioMetricRow(name, fraction, value.data(), bytes > 0U);
}

auto culledPercent(unsigned int drawn, unsigned int total) -> double
{ return (total > 0U) ? 100.0 * static_cast<double>(total - drawn) / static_cast<double>(total) : 0.0; }
}// namespace

GUI::GUI(Window *in_window, RenderSettings &settings, const RendererFeedback &feedback)
  : window(in_window), renderSettings(settings), guiSceneSharedVars(settings.scene),
    guiRendererSharedVars(settings.renderer), rendererFeedback(feedback), studio(std::make_unique<StudioState>())
{}

void GUI::initializeVulkanContext(const std::shared_ptr<VulkanDevice> &vulkan_device,
  const vk::Instance &instance,
  vk::Format post_color_format,
  uint32_t image_count)
{
    this->device = vulkan_device;

    if (ImGui::GetCurrentContext() == nullptr) { create_gui_context(); }
    create_vulkan_backend(instance, post_color_format, image_count);
}

void GUI::setUserSelectionForRRT(bool rrtCapabilitiesAvailable)
{ renderUserSelectionForRRT = rrtCapabilitiesAvailable; }

int GUI::renderMode() const
{ return guiRendererSharedVars.pathTracing ? 2 : (guiRendererSharedVars.raytracing ? 1 : 0); }

void GUI::setRenderMode(int mode)
{
    guiRendererSharedVars.raytracing = (mode == 1);
    guiRendererSharedVars.pathTracing = (mode == 2);
}

bool GUI::tracingAvailable() const { return renderUserSelectionForRRT && rendererFeedback.tracingReady; }

int GUI::displayedRenderMode() const
{
    if (guiRendererSharedVars.debug_view != VulkanRendererInternals::DebugView::Off) { return 0; }
    return Kataglyphis::VulkanRendererInternals::FrontendShared::drawnRenderMode(
      guiRendererSharedVars.raytracing, guiRendererSharedVars.pathTracing, tracingAvailable());
}

void GUI::renderModeSwitch(const char *id, float width)
{
    int mode = displayedRenderMode();
    const std::array<bool, 3> available = { true, tracingAvailable(), tracingAvailable() };
    // Reselectable: it shows Raster while a tracing pick waits for a TLAS, and a press on Raster drops that pick.
    if (studioSegmented(id, &mode, kRenderModeLabels, available, width, true)) { setRenderMode(mode); }
}

auto GUI::loadedModelName() const -> std::string_view { return rendererFeedback.loadedModelName; }

auto GUI::skyboxSubtitle() const -> std::string_view
{
    if (guiSceneSharedVars.atmosphere_enabled) { return "Atmosphere"; }
    return rendererFeedback.skyIsAnalytic ? "Procedural" : "Cube map";
}

auto GUI::adaptedExposureLabel() const -> std::string
{
    if (!guiRendererSharedVars.auto_exposure || !rendererFeedback.exposureEv.has_value()) { return {}; }
    std::array<char, 32> label{};
    std::snprintf(label.data(), label.size(), "%+.2f EV", static_cast<double>(*rendererFeedback.exposureEv));
    return label.data();
}

auto GUI::skyNote() const -> const char *
{
    if (guiSceneSharedVars.atmosphere_enabled || !rendererFeedback.skyIsAnalytic) { return nullptr; }
    return "No cube map loaded, so the procedural sky stands in.";
}

void GUI::render()
{
    // The style may only change between frames, so following the monitor's DPI happens before NewFrame().
    const float content_scale = ImGui_ImplGlfw_GetContentScaleForWindow(window->get_window());
    const float ui_scale = std::clamp(content_scale * studio->layout.uiScale, 0.5F, 4.0F);
    if (std::abs(ui_scale - studio->appliedScale) > 0.001F) {
        applyKataglyphisImGuiDarkTheme(ui_scale);
        studio->appliedScale = ui_scale;
    }

    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    // At llvmpipe and QEMU frame rates ImGui's fixed 0.3 s is never a double-click.
    ImGuiIO &frame_io = ImGui::GetIO();
    frame_io.MouseDoubleClickTime = doubleClickWindow(studio->previousDeltaTime, frame_io.DeltaTime);
    // NewFrame asserts this stays above the double-click window; at 60 FPS both are ImGui's defaults again.
    frame_io.MouseSingleClickDelay = frame_io.MouseDoubleClickTime + 0.2F;
    studio->previousDeltaTime = frame_io.DeltaTime;
    ImGui::NewFrame();

    const ImGuiIO &io = ImGui::GetIO();
    studio->recordFrameTime(io.DeltaTime * 1000.0F);
    // Checked at frame start too: a menu-bar click takes focus at EndFrame and the bar returns it before the rows.
    if (ImGui::GetFocusID() != studio->libraryPickId) { studio->libraryPickFrame = -1; }

    // Before anything writes a setting: what the last frame left, so a value the renderer clamps is one step, not two.
    if (rendererFeedback.publishedModelIndex.has_value()) { studio->steps.forget(); }
    studio->steps.observe(renderSettings, ImGui::IsAnyMouseDown() || ImGui::IsAnyItemActive());
    if (!io.WantTextInput) { takeSteps(); }

    // Read before the hidden early-out, or F1 could hide the editor but never bring it back.
    if (!io.WantTextInput && ImGui::IsKeyPressed(imguiKeyOf(Control::ToggleEditor), false)) {
        overlayVisible = !overlayVisible;
        studio->releaseFocus = overlayVisible;
        studio->scrollLibraryToCurrent = overlayVisible;
    }
    // Every build, as Rust's (owner 2026-11-19): a package reloads the SPIR-V it installs.
    if (!io.WantTextInput && ImGui::IsKeyPressed(imguiKeyOf(Control::ReloadShaders), false)) {
        guiRendererSharedVars.shader_hot_reload_triggered = true;
    }
    if (!io.WantTextInput && ImGui::IsKeyPressed(imguiKeyOf(Control::Screenshot), false)) {
        guiRendererSharedVars.screenshot_requested = true;
    }

    // Re-derived from the shared vars every frame, never cached, so writes from code are not stomped.
    setRenderMode(renderMode());

    // A minimized window has no area: the bars and docks would auto-fit to their content instead.
    const ImGuiViewport *main_viewport = ImGui::GetMainViewport();
    if (!overlayVisible || main_viewport->Size.x <= 0.0F || main_viewport->Size.y <= 0.0F) {
        guiRendererSharedVars.scene_viewport = SceneViewport{};
        guiRendererSharedVars.editor_scale = 0.0F;
        // The bars take focus again when they reappear, after a restore as after F1.
        studio->releaseFocus = true;
        // Without docks no splitter sees the release, so a drag would resume once they are back.
        studio->sceneDrag.active = false;
        studio->inspectorDrag.active = false;
        studio->profilerDrag.active = false;
        studio->tools.letGo();
        studio->toolRequest = {};
        studio->drawnNotice.clear();
        studio->drawnNoticeTone.reset();
        studio->drawnChip.clear();
        return;
    }

    renderMenuBar();
    renderStatusBar();
    renderDocks(ui_scale);
    renderFloatingWindows();

    // The menu bar takes focus when it appears, which would make the first Esc only leave it.
    if (studio->releaseFocus) {
        ImGui::SetWindowFocus(nullptr);
        studio->releaseFocus = false;
    }
    // The first stage of the two-stage Esc (WindowInputCallbacks quits on the second); popups close themselves.
    const bool popup_open = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup);
    if (!io.WantTextInput && !popup_open && ImGui::IsKeyPressed(imguiKeyOf(Control::Quit), false)) {
        ImGui::SetWindowFocus(nullptr);
    }
    // ImGui only drops focus on a left click into the scene; the look's press leaves the panel too.
    static_assert(imguiButtonOf(Control::Look) >= 0, "the table binds the look to a mouse button");
    if (ImGui::IsMouseClicked(imguiButtonOf(Control::Look)) && !io.WantCaptureMouse) { ImGui::SetWindowFocus(nullptr); }
}

void GUI::takeSteps()
{
    // Without repeats: at a few frames a second one press would take two steps.
    const bool back = ImGui::IsKeyPressed(imguiKeyOf(Control::Undo), false);
    const bool again = ImGui::IsKeyPressed(imguiKeyOf(Control::Redo), false);
    const ImGuiKeyChord modifiers = ImGui::GetIO().KeyMods;
    if (modifiers == ImGuiMod_Ctrl && back) { studio->steps.undo(renderSettings); }
    // Ctrl+Shift+Z is the redo of other programs.
    if ((modifiers == ImGuiMod_Ctrl && again) || (modifiers == (ImGuiMod_Ctrl | ImGuiMod_Shift) && back)) {
        studio->steps.redo(renderSettings);
    }
}

void GUI::renderDocks(float uiScale)
{
    const ImRect inner = studioSceneRect();
    const EditorLayout &docks = studio->layout;
    const float min_view_width = kMinSceneViewWidth * uiScale;
    const float min_view_height = kMinSceneViewHeight * uiScale;
    const float scene_dock =
      dockExtent(docks.sceneWidth, kMinSceneDockWidth, inner.GetWidth() * kMaxSceneDockShare, uiScale);
    const float inspector_dock =
      dockExtent(docks.inspectorWidth, kMinInspectorDockWidth, inner.GetWidth() * kMaxInspectorDockShare, uiScale);
    const float profiler_dock =
      dockExtent(docks.profilerHeight, kMinProfilerDockHeight, inner.GetHeight() * kMaxProfilerDockShare, uiScale);

    // Extents are whole pixels, so a dock dragged to its splitter's stop may round half a pixel past the limit.
    const float room_x = inner.GetWidth() + 0.5F;
    const float room_y = inner.GetHeight() + 0.5F;
    // A narrow window drops the scene dock first, then the inspector; a low one drops the profiler.
    const bool show_inspector = studio->layout.showInspector && inspector_dock + min_view_width <= room_x;
    const float inspector_share = show_inspector ? inspector_dock : 0.0F;
    const bool show_scene = studio->layout.showScene && scene_dock + inspector_share + min_view_width <= room_x;
    const float scene_share = show_scene ? scene_dock : 0.0F;
    const bool show_profiler = studio->layout.showProfiler && profiler_dock + min_view_height <= room_y;
    if (show_scene) { renderSceneDock(scene_dock); }
    if (show_inspector) { renderInspectorDock(inspector_dock); }
    if (show_profiler) { renderProfilerDock(profiler_dock); }

    const ImRect scene = studioSceneRect();
    const float handle = std::round(kSplitterThickness * uiScale);
    // A dock dropped mid-drag never sees the release, so its drag would resume with another splitter's.
    studio->sceneDrag.active = studio->sceneDrag.active && show_scene;
    studio->inspectorDrag.active = studio->inspectorDrag.active && show_inspector;
    studio->profilerDrag.active = studio->profilerDrag.active && show_profiler;
    if (show_scene) {
        float width = scene_dock;
        if (studioDockSplitter(ImRect(scene.Min.x, scene.Min.y, scene.Min.x + handle, scene.Max.y),
              ImGuiAxis_X,
              1.0F,
              &width,
              kMinSceneDockWidth * uiScale,
              std::min(inner.GetWidth() * kMaxSceneDockShare, inner.GetWidth() - inspector_share - min_view_width),
              &studio->sceneDrag)) {
            studio->layout.sceneWidth = width / uiScale;
        }
    }
    if (show_inspector) {
        float width = inspector_dock;
        if (studioDockSplitter(ImRect(scene.Max.x - handle, scene.Min.y, scene.Max.x, scene.Max.y),
              ImGuiAxis_X,
              -1.0F,
              &width,
              kMinInspectorDockWidth * uiScale,
              std::min(inner.GetWidth() * kMaxInspectorDockShare, inner.GetWidth() - scene_share - min_view_width),
              &studio->inspectorDrag)) {
            studio->layout.inspectorWidth = width / uiScale;
        }
    }
    if (show_profiler) {
        float height = profiler_dock;
        if (studioDockSplitter(ImRect(scene.Min.x + handle, scene.Max.y - handle, scene.Max.x - handle, scene.Max.y),
              ImGuiAxis_Y,
              -1.0F,
              &height,
              kMinProfilerDockHeight * uiScale,
              std::min(inner.GetHeight() * kMaxProfilerDockShare, inner.GetHeight() - min_view_height),
              &studio->profilerDrag)) {
            studio->layout.profilerHeight = height / uiScale;
        }
    }

    // The renderer centres the projection on this rect; the docks cover the rest of the image.
    const ImGuiViewport *main_viewport = ImGui::GetMainViewport();
    guiRendererSharedVars.scene_viewport =
      SceneViewport{ .x0 = (scene.Min.x - main_viewport->Pos.x) / main_viewport->Size.x,
          .y0 = (scene.Min.y - main_viewport->Pos.y) / main_viewport->Size.y,
          .x1 = (scene.Max.x - main_viewport->Pos.x) / main_viewport->Size.x,
          .y1 = (scene.Max.y - main_viewport->Pos.y) / main_viewport->Size.y };
    guiRendererSharedVars.editor_scale = studio->appliedScale;
    renderSceneTools(scene.Min.x, scene.Min.y, scene.Max.x, scene.Max.y);
    renderViewportOverlay(scene.Min.x, scene.Min.y, scene.Max.x, scene.Max.y);
}

void GUI::renderSceneTools(float sceneX0, float sceneY0, float sceneX1, float sceneY1)
{
    studio->toolCamera.fovDegrees = guiSceneSharedVars.camera_fov;
    studio->toolRequest = studio->tools.frame(ImVec2(sceneX0, sceneY0),
      ImVec2(sceneX1, sceneY1),
      studio->appliedScale,
      studio->toolCamera,
      studio->picked,
      { guiSceneSharedVars.model_position, guiSceneSharedVars.model_rotation });
    if (studio->toolRequest.moved) { guiSceneSharedVars.model_transform_changed = true; }
    if (studio->toolRequest.pick.has_value()) {
        studio->selection = gui_detail::SceneObject::Model;
        studio->selectionChanged = true;
    }
}

void GUI::lookThrough(const glm::vec3 &position, const glm::vec3 &direction, const glm::vec3 &target)
{
    studio->toolCamera.target = target;
    studio->toolCamera.position = position;
    studio->toolCamera.direction = direction;
}

void GUI::showPicked(const std::optional<PickedPart> &part) { studio->picked = part; }

std::optional<Kataglyphis::PickRay> GUI::takePick() { return std::exchange(studio->toolRequest.pick, std::nullopt); }

bool GUI::holdsPointer() const { return studio->toolRequest.holdsPointer; }

void GUI::renderMenuBar()
{
    const ImGuiStyle &style = ImGui::GetStyle();
    const ImGuiIO &io = ImGui::GetIO();
    // A taller bar than the frame height, so the renderer switch sits in it with a margin.
    const ImVec2 bar_padding(style.FramePadding.x, style.FramePadding.y + std::round(3.0F * studio->appliedScale));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0F);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, bar_padding);
    const bool open = ImGui::BeginMainMenuBar();
    ImGui::PopStyleVar(2);
    if (!open) { return; }

    studioBarHairline(ImGuiDir_Up);
    ImGuiWindow *bar = ImGui::GetCurrentWindow();
    const float bar_top = bar->Pos.y;
    const float bar_height = bar->Size.y;
    const float font_size = ImGui::GetFontSize();

    // The brand mark stays neutral: mint is for selection and live values.
    const ImVec2 brand = ImGui::GetCursorScreenPos();
    drawStudioIcon(bar->DrawList,
      StudioIcon::Cube,
      ImVec2(brand.x, bar_top + std::round((bar_height - font_size) * 0.5F)),
      font_size,
      ImGui::GetColorU32(studio_palette::kTextMuted));
    ImGui::Dummy(ImVec2(font_size, font_size));
    ImGui::TextUnformatted("BeschleunigerBallett");
    const float divider = ImGui::GetCursorScreenPos().x;
    bar->DrawList->AddRectFilled(ImVec2(divider, bar_top + std::round((bar_height - font_size) * 0.5F)),
      ImVec2(divider + std::max(1.0F, style.SeparatorSize), bar_top + std::round((bar_height + font_size) * 0.5F)),
      ImGui::GetColorU32(ImGuiCol_Border));
    ImGui::Dummy(ImVec2(std::max(1.0F, style.SeparatorSize), 0.0F));

    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Reload shaders", "F5")) { guiRendererSharedVars.shader_hot_reload_triggered = true; }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit", "Esc")) { glfwSetWindowShouldClose(window->get_window(), GLFW_TRUE); }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, studio->steps.canUndo())) { studio->steps.undo(renderSettings); }
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, studio->steps.canRedo())) { studio->steps.redo(renderSettings); }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        ImGui::MenuItem("Scene", nullptr, &studio->layout.showScene);
        ImGui::MenuItem("Inspector", nullptr, &studio->layout.showInspector);
        ImGui::MenuItem("Profiler", nullptr, &studio->layout.showProfiler);
        if (ImGui::MenuItem("Hide editor", "F1")) { overlayVisible = false; }
        ImGui::Separator();
        if (ImGui::BeginMenu("UI scale")) {
            for (std::size_t step = 0; step < kUiScaleSteps.size(); ++step) {
                const bool current = std::abs(studio->layout.uiScale - kUiScaleSteps[step]) < 0.01F;
                if (ImGui::MenuItem(kUiScaleLabels[step], nullptr, current)) {
                    studio->layout.uiScale = kUiScaleSteps[step];
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Reset layout")) { studio->layout = defaultEditorLayout(); }
        if (ImGui::MenuItem("Save as my defaults")) { studio->preferencesRequest = PreferencesRequest::Save; }
        ImGui::SetItemTooltip("The next start takes every setting and the layout as they are now");
        if (ImGui::MenuItem("Forget my defaults")) { studio->preferencesRequest = PreferencesRequest::Forget; }
        ImGui::SetItemTooltip("The next start takes the program's own settings again");
        if (ImGui::MenuItem("Frame scene")) { guiSceneSharedVars.frame_scene_requested = true; }
        ImGui::SetItemTooltip("Back to the scene's start view: its active camera, else its bounds");
        ImGui::Separator();
        ImGui::MenuItem("Style editor", nullptr, &studio->showStyleEditor);
        ImGui::MenuItem("Dear ImGui metrics", nullptr, &studio->showMetrics);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Render")) {
        const int mode = displayedRenderMode();
        for (std::size_t index = 0; index < kRenderModeLabels.size(); ++index) {
            const int option = static_cast<int>(index);
            if (ImGui::MenuItem(kRenderModeLabels[index], nullptr, mode == option, option == 0 || tracingAvailable())) {
                setRenderMode(option);
            }
        }
        ImGui::Separator();
        const bool deferred = guiRendererSharedVars.rasterizationMode == RasterizationMode::Deferred;
        if (ImGui::MenuItem("Forward", nullptr, !deferred, mode == 0)) {
            guiRendererSharedVars.rasterizationMode = RasterizationMode::Forward;
        }
        if (ImGui::MenuItem("Deferred", nullptr, deferred, mode == 0)) {
            guiRendererSharedVars.rasterizationMode = RasterizationMode::Deferred;
        }
        ImGui::Separator();
        ImGui::MenuItem("Frustum culling", nullptr, &guiRendererSharedVars.frustum_culling_enabled);
        ImGui::MenuItem("VSync", nullptr, &guiRendererSharedVars.vsync);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
        if (ImGui::MenuItem("Key bindings")) {
            studio->selection = SceneObject::Camera;
            studio->selectionChanged = true;
            studio->layout.showInspector = true;
        }
        if (ImGui::MenuItem("About")) { studio->openAbout = true; }
        ImGui::EndMenu();
    }

    // Centred renderer switch, dropped when the window is too narrow to keep it clear of the menus.
    const float after_menus = ImGui::GetCursorScreenPos().x;
    float widest = 0.0F;
    for (const char *label : kRenderModeLabels) { widest = std::max(widest, ImGui::CalcTextSize(label).x); }
    const float switch_width =
      std::round((widest + style.FramePadding.x * 3.0F) * static_cast<float>(kRenderModeLabels.size()));
    const float switch_x = std::round(bar->Pos.x + (bar->Size.x - switch_width) * 0.5F);
    float occupied_right = after_menus;
    if (switch_x > after_menus + style.ItemSpacing.x) {
        ImGui::SetCursorScreenPos(
          ImVec2(switch_x, bar_top + std::round((bar_height - ImGui::GetFrameHeight()) * 0.5F)));
        renderModeSwitch("##renderer_switch", switch_width);
        occupied_right = switch_x + switch_width;
    }

    std::array<char, 48> fps{};
    const double frame_ms = (io.Framerate > 0.0F) ? 1000.0 / static_cast<double>(io.Framerate) : 0.0;
    std::snprintf(fps.data(), fps.size(), "%.0f FPS  \xC2\xB7  %.2f ms", static_cast<double>(io.Framerate), frame_ms);
    const float fps_x = bar->Pos.x + bar->Size.x - style.WindowPadding.x - ImGui::CalcTextSize(fps.data()).x;
    if (fps_x > occupied_right + style.ItemSpacing.x) {
        ImGui::SetCursorScreenPos(ImVec2(fps_x, bar_top));
        mutedText(fps.data());
    }

    ImGui::EndMainMenuBar();
}

void GUI::renderStatusBar()
{
    constexpr ImGuiWindowFlags kStatusBarFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings
                                                 | ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoFocusOnAppearing
                                                 | ImGuiWindowFlags_NoNav;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0F);
    const bool open = ImGui::BeginViewportSideBar(
      "##studio_status_bar", ImGui::GetMainViewport(), ImGuiDir_Down, ImGui::GetFrameHeight(), kStatusBarFlags);
    ImGui::PopStyleVar();
    if (open && ImGui::BeginMenuBar()) {
        studioBarHairline(ImGuiDir_Down);
        const ImGuiIO &io = ImGui::GetIO();
        const ImGuiStyle &style = ImGui::GetStyle();
        ImGuiWindow *bar = ImGui::GetCurrentWindow();

        // Amber for a CPU rasterizer such as llvmpipe, whose frame rates say nothing about the engine.
        studioStatusDot(studio->cpuDevice ? studio_palette::kWarning : studio_palette::kAccent);
        std::array<char, 32> api{};
        formatApiVersion(api, studio->apiVersion);
        std::array<char, 320> left{};
        std::snprintf(left.data(), left.size(), "%s  \xC2\xB7  %s", api.data(), studio->deviceName.c_str());
        mutedText(left.data());
        if (studio->cpuDevice) {
            ImGui::SetItemTooltip("CPU Vulkan device: software rendering, expect low frame rates");
        }
        if (const std::optional<Kataglyphis::AdapterHint> hint =
              device ? Kataglyphis::adapterHint(device->adapters(), device->adapterInUse()) : std::nullopt;
          hint.has_value()) {
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, studio_palette::kWarning);
            ImGui::TextUnformatted(hint->text);
            ImGui::PopStyleColor();
            ImGui::SetItemTooltip("%s", hint->tooltip);
        }
        const float notice_x = ImGui::GetCursorScreenPos().x + style.ItemSpacing.x;

        std::array<char, 160> right{};
        std::snprintf(right.data(),
          right.size(),
          "%d \xC3\x97 %d  \xC2\xB7  %s  \xC2\xB7  v" PROJECT_VERSION "  \xC2\xB7  F1 hides the editor",
          static_cast<int>(io.DisplaySize.x * io.DisplayFramebufferScale.x),
          static_cast<int>(io.DisplaySize.y * io.DisplayFramebufferScale.y),
          kBuildType);
        const float right_x = bar->Pos.x + bar->Size.x - style.WindowPadding.x - ImGui::CalcTextSize(right.data()).x;
        const bool frame_text_fits = right_x > notice_x;
        if (frame_text_fits) {
            ImGui::SetCursorScreenPos(ImVec2(right_x, bar->Pos.y));
            mutedText(right.data());
        }
        studio->drawnNotice.clear();
        studio->drawnNoticeTone.reset();
        // Rust's notice line between the device and the frame text, cut to the room that leaves.
        const std::optional<NoticeLine> notice = noticeLine(rendererFeedback);
        const float notice_end = (frame_text_fits ? right_x : bar->Pos.x + bar->Size.x) - style.ItemSpacing.x * 2.0F;
        if (notice.has_value() && notice_end > notice_x) {
            const ImVec2 at(notice_x, bar->Pos.y + (bar->Size.y - ImGui::GetTextLineHeight()) * 0.5F);
            drawEllipsized(ImGui::GetWindowDrawList(), at, notice_end, notice->text, noticeColor(notice->tone));
            if (ImGui::IsMouseHoveringRect(at, ImVec2(notice_end, at.y + ImGui::GetTextLineHeight()))) {
                ImGui::SetTooltip("%.*s", static_cast<int>(notice->text.size()), notice->text.data());
            }
            studio->drawnNotice = notice->text;
            studio->drawnNoticeTone = notice->tone;
        }
        ImGui::EndMenuBar();
    }
    ImGui::End();
}

void GUI::renderSceneDock(float width)
{
    if (beginStudioDock(
          "##studio_scene", ImGuiDir_Left, width, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        captionLine("SCENE");

        const std::string_view loaded_name = loadedModelName();
        const std::string_view model_name = loaded_name.empty() ? std::string_view("none") : loaded_name;

        std::array<char, 24> sun{};
        if (guiSceneSharedVars.shadows_enabled) {
            std::snprintf(sun.data(), sun.size(), "%d cascades", guiSceneSharedVars.num_shadow_cascades);
        } else {
            std::snprintf(sun.data(), sun.size(), "no shadows");
        }
        std::array<char, 16> fov{};
        std::snprintf(fov.data(), fov.size(), "%.0f\xC2\xB0", static_cast<double>(guiSceneSharedVars.camera_fov));

        const auto row = [this](SceneObject object, std::string_view detail, bool *visible, const char *tooltip) {
            const ObjectInfo info = objectInfo(object);
            RowSpec spec;
            spec.icon = info.icon;
            spec.name = info.name;
            spec.detail = detail;
            spec.highlighted = studio->selection == object;
            spec.marked = spec.highlighted;
            spec.visible = visible;
            spec.visibilityTooltip = tooltip;
            if (listRow(info.name, spec).clicked) {
                studio->selection = object;
                studio->selectionChanged = true;
                studio->layout.showInspector = true;
            }
        };
        // A tighter pitch than the property grid, so the highlights of adjacent rows nearly touch.
        ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, std::round(ImGui::GetStyle().ItemSpacing.y / 3.0F));
        row(SceneObject::Model, model_name, nullptr, nullptr);
        row(SceneObject::Sun, sun.data(), nullptr, nullptr);
        row(SceneObject::Camera, fov.data(), nullptr, nullptr);
        row(SceneObject::Skybox, {}, &guiSceneSharedVars.skybox_enabled, "Show or hide the skybox");
        row(SceneObject::Clouds, {}, &guiSceneSharedVars.clouds_enabled, "Show or hide the clouds");
        row(
          SceneObject::Renderer, kRenderModeLabels[static_cast<std::size_t>(displayedRenderMode())], nullptr, nullptr);
        ImGui::PopStyleVar();

        sectionHeader("LIBRARY");
        renderModelLibrary();
    }
    endStudioDock();
}

void GUI::renderModelLibrary()
{
    const auto model_names = sceneConfig::getAvailableModelDisplayNames();
    const auto model_paths = sceneConfig::getAvailableModelPaths();
    if (model_names.empty() || model_names.size() != model_paths.size()) {
        mutedWrappedText("No loadable models (.obj/.gltf/.glb) in Resources/Models/; drop one on the window.");
        return;
    }

    // Folders first, then loose files, each by name; the indices stay sceneConfig's, which the renderer reads.
    if (studio->libraryOrder.size() != model_names.size()) {
        studio->libraryOrder.resize(model_names.size());
        studio->libraryCredits.assign(model_names.size(), std::nullopt);
        std::iota(studio->libraryOrder.begin(), studio->libraryOrder.end(), std::size_t{ 0 });
        std::sort(
          studio->libraryOrder.begin(), studio->libraryOrder.end(), [&model_names](std::size_t lhs, std::size_t rhs) {
              const ModelPath left = libraryPath(model_names, lhs);
              const ModelPath right = libraryPath(model_names, rhs);
              if (left.folder.empty() != right.folder.empty()) { return right.folder.empty(); }
              const int folder = compareIgnoringCase(left.folder, right.folder);
              if (folder != 0) { return folder < 0; }
              return compareIgnoringCase(left.leaf, right.leaf) < 0;
          });
    }

    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputTextWithHint(
          "##model_filter", "Filter", studio->modelFilter.InputBuf, sizeof(studio->modelFilter.InputBuf))) {
        studio->modelFilter.Build();
    }
    const bool filtering = studio->modelFilter.IsActive();
    const int loaded = guiSceneSharedVars.selected_model_index;
    const int cursor = (studio->libraryCursor >= 0) ? studio->libraryCursor : loaded;

    bool load_requested = false;
    ImGuiID picked_id = 0;
    const auto request_load = [&](int row) {
        guiSceneSharedVars.selected_model_index = row;
        guiSceneSharedVars.model_reload_requested = true;
        studio->libraryCursor = row;
        load_requested = true;
    };
    const auto library_row = [&](std::size_t index, std::string_view name, std::string_view detail) {
        const int row = static_cast<int>(index);
        RowSpec spec;
        spec.name = name;
        spec.detail = detail;
        spec.highlighted = row == cursor;
        spec.marked = row == loaded;
        spec.action = (spec.highlighted && !spec.marked) ? "Load" : nullptr;
        spec.flags = ImGuiSelectableFlags_AllowDoubleClick;
        // Enter loads the focused pick, not the hovered row, so only the double-click is promised here.
        spec.tooltipText = [this, model_paths, index, marked = spec.marked] {
            std::optional<std::string> &credit = studio->libraryCredits[index];
            if (!credit.has_value()) { credit = modelCredit(sceneConfig::resolveModelPath(model_paths[index])); }
            return sceneConfig::libraryRowTooltip(model_paths[index], *credit, marked);
        };
        const bool was_pick = row == studio->libraryCursor;
        ImGui::PushID(row);
        const RowResult result = listRow("##model", spec);
        ImGui::PopID();
        if (spec.marked && studio->scrollLibraryToCurrent) {
            ImGui::SetScrollHereY(0.35F);
            studio->scrollLibraryToCurrent = false;
        }
        if (result.clicked) {
            studio->libraryCursor = row;
            studio->libraryPickFrame = ImGui::GetFrameCount();
        }
        // ImGui pairs quick clicks on neighbouring rows into a double-click, so only the picked row loads that way.
        const bool double_click = result.activated && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
        // A load stalls the GPU: a click only picks; no reload of the loaded row, or a Load double-click loads twice.
        if (((result.activated && (!double_click || was_pick)) || result.action) && !spec.marked) { request_load(row); }
        if (row == studio->libraryCursor) { picked_id = result.id; }
    };

    if (ImGui::BeginChild("##model_library", ImVec2(0.0F, 0.0F), ImGuiChildFlags_NavFlattened)) {
        ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, std::round(ImGui::GetStyle().ItemSpacing.y / 3.0F));
        const std::vector<std::size_t> &order = studio->libraryOrder;
        std::vector<std::size_t> rows;
        std::size_t first = 0;
        while (first < order.size()) {
            const ModelPath head = libraryPath(model_names, order[first]);
            std::size_t last = first + 1;
            while (last < order.size()
                   && compareIgnoringCase(libraryPath(model_names, order[last]).folder, head.folder) == 0) {
                ++last;
            }
            rows.clear();
            for (std::size_t position = first; position < last; ++position) {
                const std::string_view name = sceneConfig::belowModelsFolder(model_names[order[position]]);
                if (!filtering || studio->modelFilter.PassFilter(name.data(), name.data() + name.size())) {
                    rows.push_back(order[position]);
                }
            }
            const std::size_t group_size = last - first;
            first = last;
            if (rows.empty()) { continue; }

            if (head.folder.empty()) {
                for (const std::size_t index : rows) { library_row(index, libraryPath(model_names, index).leaf, {}); }
                continue;
            }
            // A folder with one model is one row, named by the folder, which is the scene's name.
            if (group_size == 1) {
                library_row(rows.front(), head.folder, head.leaf);
                continue;
            }
            const bool holds_loaded = std::any_of(
              rows.begin(), rows.end(), [loaded](std::size_t index) { return static_cast<int>(index) == loaded; });
            ImGui::PushID(head.folder.data(), head.folder.data() + head.folder.size());
            if (filtering) {
                ImGui::SetNextItemOpen(true);
            } else if (holds_loaded) {
                ImGui::SetNextItemOpen(true, ImGuiCond_Appearing);
            }
            ImGui::AlignTextToFramePadding();
            const bool open = ImGui::TreeNodeEx("##folder",
              ImGuiTreeNodeFlags_SpanAvailWidth,
              "%.*s",
              static_cast<int>(head.folder.size()),
              head.folder.data());
            std::array<char, 16> count{};
            std::snprintf(count.data(), count.size(), "%d", static_cast<int>(rows.size()));
            const ImVec2 node_min = ImGui::GetItemRectMin();
            const ImVec2 node_max = ImGui::GetItemRectMax();
            ImGui::GetWindowDrawList()->AddText(
              ImVec2(node_max.x - ImGui::GetStyle().FramePadding.x - ImGui::CalcTextSize(count.data()).x,
                node_min.y + std::round((node_max.y - node_min.y - ImGui::GetTextLineHeight()) * 0.5F)),
              ImGui::GetColorU32(studio_palette::kTextMuted),
              count.data());
            if (open) {
                for (const std::size_t index : rows) { library_row(index, libraryPath(model_names, index).leaf, {}); }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        ImGui::PopStyleVar();

        // ImGui hands focus back to the row after a menu; that must not re-arm Enter once focus has left the row.
        const int frame = ImGui::GetFrameCount();
        const bool held = studio->libraryPickFrame >= frame - 1 && picked_id != 0 && ImGui::GetFocusID() == picked_id;
        studio->libraryPickFrame = held ? frame : -1;
        studio->libraryPickId = held ? picked_id : 0;
        // A click hides the nav cursor and ImGui's Enter needs a visible one, so Enter on the clicked row loads here.
        const bool enter =
          ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
        if (enter && held && !load_requested && !ImGui::GetCurrentContext()->NavCursorVisible
            && studio->libraryCursor != loaded) {
            request_load(studio->libraryCursor);
        }
    }
    ImGui::EndChild();
}

void GUI::renderInspectorDock(float width)
{
    if (beginStudioDock("##studio_inspector",
          ImGuiDir_Right,
          width,
          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        const InspectorTab wanted = inspectorTabFor(studio->selection);
        const bool forced = studio->selectionChanged;
        const auto subtitle = [this](SceneObject subject) -> std::string_view {
            if (subject == SceneObject::Model) {
                const std::string_view loaded_name = loadedModelName();
                return loaded_name.empty() ? std::string_view("No model") : loaded_name;
            }
            if (subject == SceneObject::Renderer) {
                return kRenderModeLabels[static_cast<std::size_t>(displayedRenderMode())];
            }
            if (subject == SceneObject::Skybox) { return skyboxSubtitle(); }
            const char *kind = objectInfo(subject).kind;
            return (kind != nullptr) ? std::string_view(kind) : std::string_view();
        };

        if (ImGui::BeginTabBar("##inspector_tabs", ImGuiTabBarFlags_FittingPolicyShrink)) {
            for (const TabInfo &info : kInspectorTabs) {
                const ImGuiTabItemFlags flags =
                  (forced && info.tab == wanted) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
                if (!studioTabItem(info.label, flags)) { continue; }
                // A click on a tab lands one frame later; a forced switch shows the old tab for that frame.
                if (!forced && info.tab != wanted) { studio->selection = info.primary; }
                const SceneObject subject =
                  (inspectorTabFor(studio->selection) == info.tab) ? studio->selection : info.primary;
                inspectorTitle(objectInfo(subject), subtitle(subject));
                if (ImGui::BeginChild("##inspector_body", ImVec2(0.0F, 0.0F), ImGuiChildFlags_NavFlattened)) {
                    switch (info.tab) {
                    case InspectorTab::Model:
                        renderModelInspector();
                        break;
                    case InspectorTab::Sun:
                        renderLightInspector();
                        break;
                    case InspectorTab::Camera:
                        renderCameraInspector();
                        break;
                    case InspectorTab::Sky:
                        renderSkyInspector();
                        break;
                    case InspectorTab::Renderer:
                        renderRenderInspector();
                        break;
                    }
                }
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        studio->selectionChanged = false;
    }
    endStudioDock();
}

void GUI::renderLightInspector()
{
    if (beginStudioProperties("##sun", propertyLabelWidth())) {
        studioPropertyLabel("Shines", "Turns the sun's light off and on; its values stay");
        bool shines = renderSettings.edits.isSunOn();
        if (studioToggle("##shines", &shines)) { renderSettings.edits.switchSun(shines); }
        studioPropertyLabel("Radiance");
        studioSlider("##radiance", &guiSceneSharedVars.directional_light_radiance, 0.0F, kMaxSunRadiance, "%.1f");
        studioPropertyLabel("Color", "Click the swatch for the picker");
        studioColorEdit3("##color",
          guiSceneSharedVars.directional_light_color,
          ImGuiColorEditFlags_Float | ImGuiColorEditFlags_DisplayHex);
        studioPropertyLabel("Direction", "Points from the sun into the scene; normalized before use");
        // The field holds the way towards the Sun, as OxidANT's; the drag shows the way the light travels, as Rust's.
        float *towards_sun = guiSceneSharedVars.directional_light_direction;
        std::array<float, 3> travel{ -towards_sun[0], -towards_sun[1], -towards_sun[2] };
        if (studioDragAxes("##direction",
              travel,
              0.005F,
              -kMaxSunDirectionAxis,
              kMaxSunDirectionAxis,
              "%.2f",
              ImGuiSliderFlags_AlwaysClamp)) {
            for (std::size_t axis = 0; axis < travel.size(); ++axis) { towards_sun[axis] = -travel[axis]; }
        }
        studioPropertyLabel("Size",
          "How wide the sun looks, in degrees; a shadow softens with the distance to what casts it, 0 keeps it hard");
        studioSlider(
          "##sun_size", &guiSceneSharedVars.directional_light_angular_size, 0.0F, kMaxSunAngularSize, "%.2f");
        endStudioProperties();
    }

    sectionHeader("SHADOWS", "##shadows_enabled", &guiSceneSharedVars.shadows_enabled);
    studioBeginDisabled(!guiSceneSharedVars.shadows_enabled);
    const char *no_rays = tracedOcclusionHint(
      rendererFeedback.offersTracedOcclusion, displayedRenderMode(), guiRendererSharedVars.rasterizationMode);
    if (beginStudioProperties("##shadows", propertyLabelWidth())) {
        studioBeginDisabled(no_rays != nullptr);
        studioPropertyLabel(
          "Shadows", "The sun's, from the maps below or by rays to its disk; glass, fog and lamps keep their maps");
        tracedPick("##shadow_source", guiRendererSharedVars.traced_shadows, kShadowSourceLabels);
        studioEndDisabled();
        studioPropertyLabel("Resolution", "Texels per side of each cascade's map");
        int resolution = guiSceneSharedVars.shadow_map_res_index;
        if (studioSegmented("##resolution",
              &resolution,
              std::span<const char *const>(guiSceneSharedVars.available_shadow_map_resolutions),
              {},
              -1.0F)) {
            guiSceneSharedVars.shadow_map_res_index = resolution;
            guiSceneSharedVars.shadow_resolution_changed = true;
        }
        studioPropertyLabel("Cascades", "Shadow maps along the view; more keep near shadows sharp");
        int cascades = guiSceneSharedVars.num_shadow_cascades - 1;
        const auto cascade_labels =
          std::span<const char *const>(kDigitLabels).subspan(1, static_cast<std::size_t>(CASCADE_COUNT));
        if (studioSegmented("##cascades", &cascades, cascade_labels, {}, -1.0F)) {
            guiSceneSharedVars.num_shadow_cascades = cascades + 1;
            guiSceneSharedVars.shadow_resolution_changed = true;
        }
        studioPropertyLabel(
          "PCF radius", "Filter taps on each side: the least an edge is softened; the sun's size softens it further");
        studioSegmented("##pcf_radius",
          &guiSceneSharedVars.pcf_radius,
          std::span<const char *const>(kDigitLabels).first(static_cast<std::size_t>(MAX_PCF_RADIUS) + 1),
          {},
          -1.0F);
        studioPropertyLabel("Soft edges",
          "Widens an edge with the distance to what casts it, by the sun's size; off, the PCF radius alone softens it");
        studioToggle("##soft_shadow_edges", &guiSceneSharedVars.soft_shadow_edges);
        studioPropertyLabel("Strength", "How dark shadowed areas get: 0 leaves them lit, 1 makes them black");
        studioSlider(
          "##strength", &guiSceneSharedVars.cascaded_shadow_intensity, kMinUnitSetting, kMaxUnitSetting, "%.2f");
        studioPropertyLabel("Distance", "How far from the camera the cascades reach");
        studioSlider("##distance",
          &guiSceneSharedVars.shadow_distance,
          kMinShadowDistance,
          kMaxShadowDistance,
          "%.0f",
          ImGuiSliderFlags_Logarithmic);
        studioPropertyLabel("Split lambda", "0 splits the cascades evenly, 1 logarithmically");
        studioSlider(
          "##split_lambda", &guiSceneSharedVars.cascade_split_lambda, kMinUnitSetting, kMaxUnitSetting, "%.2f");
        studioBeginDisabled(no_rays == nullptr && guiRendererSharedVars.traced_shadows);
        studioPropertyLabel("Contact",
          "Shadows where things touch, from the depth: how far off a caster may stand, in scene units; 0 draws none");
        studioSlider("##contact", &guiSceneSharedVars.contact_shadow_length, kMinUnitSetting, kMaxUnitSetting, "%.2f");
        studioEndDisabled();
        endStudioProperties();
    }
    if (no_rays != nullptr) { mutedWrappedText(no_rays); }
    studioEndDisabled();

    sectionHeader("LIGHT SHADOWS", "##punctual_shadows_enabled", &guiSceneSharedVars.punctual_shadows_enabled);
    mutedWrappedText("A 512 px cube for each of the scene's first four point and spot lights, redrawn every frame.");
}

void GUI::renderCameraInspector()
{
    if (beginStudioProperties("##lens", propertyLabelWidth())) {
        studioPropertyLabel("Field of view", "Vertical, in degrees");
        studioSlider("##fov", &guiSceneSharedVars.camera_fov, kMinCameraFov, kMaxCameraFov, "%.0f\xC2\xB0");
        studioPropertyLabel("Fly speed", "World units per second for W A S D");
        studioLogSlider(
          "##fly_speed", &guiSceneSharedVars.camera_fly_speed, kMinCameraFlySpeed, kMaxCameraFlySpeed, " /s");
        endStudioProperties();
    }
    if (ImGui::Button("Frame the scene", ImVec2(-FLT_MIN, 0.0F))) { guiSceneSharedVars.frame_scene_requested = true; }
    ImGui::SetItemTooltip("Back to the scene's view, the fly speed fitted to its size");

    sectionHeader("VIEWS");
    renderViewRows();

    sectionHeader("CONTROLS");
    renderCommonKeyBindings();
}

// Rust's VIEWS section: a row per saved view of the scene, then the buttons that save one and fly through them.
void GUI::renderViewRows()
{
    using Kataglyphis::ViewAction;
    Kataglyphis::ViewRequest &request = guiSceneSharedVars.view_request;
    const std::vector<Kataglyphis::SavedView> &views = rendererFeedback.savedViews;
    for (std::size_t index = 0; index < views.size(); ++index) {
        RowSpec spec;
        spec.icon = StudioIcon::Camera;
        spec.name = views[index].name;
        if (views[index].mode.has_value()) { spec.detail = viewModeLabel(*views[index].mode); }
        spec.action = "Remove";
        spec.tooltip = "Show this view: its camera, sun and render mode";
        const int row = static_cast<int>(index);
        ImGui::PushID(row);
        const RowResult pressed = listRow("view", spec);
        ImGui::PopID();
        if (pressed.action) {
            request = { .action = ViewAction::Remove, .row = row };
        } else if (pressed.clicked) {
            request = { .action = ViewAction::Show, .row = row };
        }
    }

    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const ImVec2 half(std::floor((ImGui::GetContentRegionAvail().x - gap) * 0.5F), 0.0F);
    if (ImGui::Button("Save this view", half)) { request = { .action = ViewAction::Save }; }
    ImGui::SetItemTooltip("The camera, the sun and the render mode as they are now");
    ImGui::SameLine();
    const bool can_fly = views.size() > 1U;
    studioBeginDisabled(!can_fly);
    if (ImGui::Button(rendererFeedback.fliesThroughViews ? "Stop" : "Fly through", ImVec2(-FLT_MIN, 0.0F))) {
        request = { .action = ViewAction::ToggleFlight };
    }
    studioEndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s",
          can_fly ? "From view to view in their order; moving the camera ends it" : "A flight needs two saved views");
    }
}

void GUI::renderModelInspector()
{
    const auto model_paths = sceneConfig::getAvailableModelPaths();
    const int loaded = guiSceneSharedVars.selected_model_index;
    const bool listed = loaded >= 0 && loaded < static_cast<int>(model_paths.size());
    // The scene holds a model the library may not list; the transform applies to it all the same.
    const bool has_model = !loadedModelName().empty();

    studioBeginDisabled(!has_model);
    if (beginStudioProperties("##transform", propertyLabelWidth())) {
        studioPropertyLabel("Position");
        if (studioDragAxes("##position", guiSceneSharedVars.model_position, 0.1F, 0.0F, 0.0F, "%.2f")) {
            guiSceneSharedVars.model_transform_changed = true;
        }
        studioPropertyLabel("Rotation", "Degrees about X, Y and Z");
        if (studioDragAxes("##rotation", guiSceneSharedVars.model_rotation, 0.5F, 0.0F, 0.0F, "%.1f\xC2\xB0")) {
            guiSceneSharedVars.model_transform_changed = true;
        }
        endStudioProperties();
    }
    if (ImGui::Button("Reset transform", ImVec2(-FLT_MIN, 0.0F))) {
        std::fill(std::begin(guiSceneSharedVars.model_position), std::end(guiSceneSharedVars.model_position), 0.0F);
        std::fill(std::begin(guiSceneSharedVars.model_rotation), std::end(guiSceneSharedVars.model_rotation), 0.0F);
        guiSceneSharedVars.model_transform_changed = true;
    }
    studioEndDisabled();

    renderMaterialRows();
    renderLightRows();
    renderAnimationRows();
    renderParticleRows();

    sectionHeader("SOURCE");
    if (has_model) {
        ImGui::PushFont(studio->fonts.mono, 0.0F);
        const std::string &source =
          listed ? model_paths[static_cast<std::size_t>(loaded)] : rendererFeedback.loadedModelPath;
        mutedWrappedText(source.c_str());
        ImGui::PopFont();
    } else {
        mutedWrappedText("Pick a model in the scene library.");
    }
}

namespace {
// OxidANT's rows as this editor's widgets. The one the user changed goes to `take` with its number and its new value.
template<typename Take> void editRows(const char *table, const std::vector<Kataglyphis::EditRow> &rows, Take &&take)
{
    if (rows.empty() || !beginStudioProperties(table, propertyLabelWidth())) { return; }
    for (std::size_t index = 0; index < rows.size(); ++index) {
        const Kataglyphis::EditRow &row = rows[index];
        std::array<float, 3> value = row.value;
        studioBeginDisabled(!row.enabled);
        studioPropertyLabel(row.label.c_str(), row.tooltip.empty() ? nullptr : row.tooltip.c_str());
        ImGui::PushID(row.label.c_str());
        bool changed = false;
        if (row.isColor) {
            changed = studioColorEdit3("##value", value, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_DisplayHex);
        } else {
            const std::string format = "%." + std::to_string(row.decimals) + "f" + row.suffix;
            changed = studioSlider("##value", value.data(), row.min, row.max, format.c_str());
        }
        ImGui::PopID();
        studioEndDisabled();
        if (changed) { take(index, value); }
    }
    endStudioProperties();
}

// True for a click; grey while there is nothing to take back.
bool resetButton(const char *label, bool edited)
{
    studioBeginDisabled(!edited);
    const bool pressed = ImGui::Button(label, ImVec2(-FLT_MIN, 0.0F));
    studioEndDisabled();
    return pressed;
}
}// namespace

// Rust's MATERIAL section: what the picked part is made of; a scene without a part has none.
void GUI::renderMaterialRows()
{
    const Kataglyphis::EditableScene *const scene = rendererFeedback.editable.get();
    if (scene == nullptr || scene->materialOfPart(0) < 0) { return; }
    sectionHeader("MATERIAL");
    const int found = studio->picked.has_value() ? scene->materialOfPart(studio->picked->part) : -1;
    if (found < 0) {
        mutedWrappedText("Click a part of the model to edit its material.");
        return;
    }
    const auto material = static_cast<std::size_t>(found);
    Kataglyphis::SceneEdits &edits = renderSettings.edits;
    mutedWrappedText(scene->materialTitle(material).c_str());
    // By index, so a drag never goes on in another material's row.
    ImGui::PushID(found);
    editRows("##material",
      edits.materialRows(*scene, material),
      [&](std::size_t row, const std::array<float, 3> &value) { edits.setMaterialRow(*scene, material, row, value); });
    ImGui::PopID();
    for (const std::string &note : scene->materialNotes(material)) { mutedWrappedText(note.c_str()); }
    if (resetButton("Reset material", edits.isMaterialEdited(material))) { edits.resetMaterial(material); }
}

// Rust's LIGHTS section: the scene's own lights beside the Sun, and the chosen one's values.
void GUI::renderLightRows()
{
    const Kataglyphis::EditableScene *const scene = rendererFeedback.editable.get();
    const std::size_t count = scene != nullptr ? scene->lightCount() : 0;
    if (count == 0) { return; }
    Kataglyphis::SceneEdits &edits = renderSettings.edits;
    sectionHeader("LIGHTS");
    // Another scene may have fewer.
    studio->chosenLight = std::min(studio->chosenLight, count - 1U);
    for (std::size_t index = 0; index < count; ++index) {
        const std::string title = scene->lightTitle(index);
        const std::string kind = scene->lightKind(index);
        const bool was_on = edits.isLightOn(index);
        bool on = was_on;
        RowSpec spec;
        spec.name = title;
        spec.detail = kind;
        spec.highlighted = index == studio->chosenLight;
        spec.marked = spec.highlighted;
        spec.visible = &on;
        spec.visibilityTooltip = "Turn the light off or on";
        ImGui::PushID(static_cast<int>(index));
        const bool chosen = listRow("light_row", spec).clicked;
        ImGui::PopID();
        if (on != was_on) {
            edits.switchLight(*scene, index, on);
        } else if (chosen) {
            studio->chosenLight = index;
        }
    }
    if (count > static_cast<std::size_t>(MAX_PUNCTUAL_LIGHTS)) {
        mutedWrappedText(("Only the first " + std::to_string(MAX_PUNCTUAL_LIGHTS) + " shine.").c_str());
    }

    const std::size_t light = studio->chosenLight;
    ImGui::PushID(static_cast<int>(light));
    editRows("##light", edits.lightRows(*scene, light), [&](std::size_t row, const std::array<float, 3> &value) {
        edits.setLightRow(*scene, light, row, value);
    });
    ImGui::PopID();
    if (resetButton("Reset light", edits.isLightEdited(light))) { edits.resetLight(light); }
}

// Rust's ANIMATION section: the loaded model's clips and the clock they play on; a model without one has no section.
void GUI::renderAnimationRows()
{
    const std::vector<Kataglyphis::AnimationClip> &clips = rendererFeedback.animationClips;
    if (clips.empty()) { return; }
    Kataglyphis::AnimationClock &clock = guiSceneSharedVars.animation;

    sectionHeader("ANIMATION", "##animation_playing", &clock.playing);
    ImGui::SetItemTooltip("Off holds the pose, so the path tracer's image can settle");
    float duration = 0.0F;
    for (std::size_t index = 0; index < clips.size(); ++index) {
        const Kataglyphis::AnimationClip &clip = clips[index];
        const bool playing = index == clock.clip;
        if (playing) { duration = clip.durationS; }
        std::array<char, 32> length{};
        std::snprintf(length.data(), length.size(), "%.2f s", static_cast<double>(clip.durationS));
        RowSpec spec;
        spec.name = clip.name;
        spec.detail = length.data();
        spec.highlighted = playing;
        spec.marked = playing;
        // By index: a file may give two clips one name.
        ImGui::PushID(static_cast<int>(index));
        if (listRow("clip", spec).clicked && !playing) {
            clock.clip = index;
            clock.timeS = 0.0F;
        }
        ImGui::PopID();
    }
    if (beginStudioProperties("##animation", propertyLabelWidth())) {
        studioPropertyLabel("Time", "Seconds into the clip");
        studioSlider("##animation_time", &clock.timeS, 0.0F, duration, "%.2f s");
        studioPropertyLabel("Speed", "Clip seconds per second");
        const Kataglyphis::AnimationSpeedRange speeds = Kataglyphis::animationSpeedRange();
        studioSlider("##animation_speed", &clock.speed, speeds.min, speeds.max, "%.2f\xC3\x97");
        endStudioProperties();
    }
}

namespace {
using Kataglyphis::VulkanRendererInternals::ParticleEmitter;
using Kataglyphis::VulkanRendererInternals::ParticleRange;
using Kataglyphis::VulkanRendererInternals::ParticleRanges;

// How large a new emitter's fountain is, in shares of the way to what the camera looks at; OxidANT's.
constexpr float kNewEmitterSize = 0.2F;
constexpr int kMaxEmitterSeed = 999;

void emitterSlider(const char *label, const char *tooltip, float *value, ParticleRange range, const char *format)
{
    studioPropertyLabel(label, tooltip);
    ImGui::PushID(label);
    studioSlider("##value", value, range.min, range.max, format);
    ImGui::PopID();
}

// The same as a drag field, for a range that spans a table and a town: a pixel is a hundredth of the value.
void emitterField(const char *label, const char *tooltip, float *value, ParticleRange range)
{
    studioPropertyLabel(label, tooltip);
    ImGui::PushID(label);
    const float speed = 0.01F * std::max(std::abs(*value), 0.1F);
    ImGui::DragFloat("##value", value, speed, range.min, range.max, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::PopID();
}

void emitterBirthRows(ParticleEmitter &emitter, const ParticleRanges &ranges)
{
    studioPropertyLabel("Position", "The middle of the ball particles are born in");
    studioDragAxes("##emitter_position",
      emitter.position,
      0.05F,
      ranges.position.min,
      ranges.position.max,
      "%.2f",
      ImGuiSliderFlags_AlwaysClamp);
    emitterField("Radius", "The ball's, in scene units", &emitter.radius, ranges.radius);
    emitterField("Rate", "Births a second", &emitter.rate, ranges.rate);
    if (const float drawn = Kataglyphis::VulkanRendererInternals::drawnParticleRate(emitter); drawn < emitter.rate) {
        std::array<char, 64> note{};
        std::snprintf(note.data(), note.size(), "The budget has room for %.0f a second.", static_cast<double>(drawn));
        studioPropertyLabel("");
        mutedWrappedText(note.data());
    }
    emitterSlider("Life", "Seconds from birth to death", &emitter.life, ranges.life, "%.2f");
    emitterSlider(
      "Life spread", "The share a life may be shorter or longer", &emitter.life_spread, ranges.life_spread, "%.2f");
    studioPropertyLabel("Budget", "The most that live at once; another one starts all particles over");
    int budget = static_cast<int>(emitter.budget);
    if (studioSlider("##budget",
          &budget,
          static_cast<int>(ranges.min_budget),
          static_cast<int>(ranges.max_budget),
          "%d",
          ImGuiSliderFlags_Logarithmic)) {
        emitter.budget = static_cast<std::uint32_t>(budget);
    }
    studioPropertyLabel("Seed", "Another one draws other random numbers");
    int seed = static_cast<int>(emitter.seed);
    if (studioSlider("##seed", &seed, 0, kMaxEmitterSeed)) { emitter.seed = static_cast<std::uint32_t>(seed); }
}

void emitterMotionRows(ParticleEmitter &emitter, const ParticleRanges &ranges)
{
    studioPropertyLabel("Direction", "The axis of the cone they leave in");
    studioDragAxes("##emitter_direction", emitter.direction, 0.01F, -1.0F, 1.0F, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    emitterSlider("Cone",
      "Degrees from the axis to its edge; 180 is every direction",
      &emitter.cone_deg,
      ranges.cone_deg,
      "%.0f\xC2\xB0");
    emitterField("Speed", "At birth, in scene units a second", &emitter.speed, ranges.speed);
    emitterSlider(
      "Speed spread", "The share a speed may be lower or higher", &emitter.speed_spread, ranges.speed_spread, "%.2f");
    emitterField("Gravity", "Downwards; a negative one lifts", &emitter.gravity, ranges.gravity);
    emitterSlider("Drag", "The share of its speed the air takes a second", &emitter.drag, ranges.drag, "%.2f");
}

void emitterLookRows(ParticleEmitter &emitter, const ParticleRanges &ranges)
{
    constexpr ImGuiColorEditFlags kColorFlags = ImGuiColorEditFlags_Float | ImGuiColorEditFlags_DisplayHex;
    emitterField("Start size", "At birth", &emitter.size[0], ranges.size);
    emitterField("End size", "At death", &emitter.size[1], ranges.size);
    studioPropertyLabel("Start color");
    studioColorEdit3("##start_color", emitter.color_start, kColorFlags);
    studioPropertyLabel("End color");
    studioColorEdit3("##end_color", emitter.color_end, kColorFlags);
    emitterSlider("Brightness", "Multiplies both colors", &emitter.brightness, ranges.brightness, "%.1f");
    emitterSlider("Start opacity", "At birth, after a short fade in", &emitter.opacity[0], ranges.opacity, "%.2f");
    emitterSlider("End opacity", "At death, before the last fade out", &emitter.opacity[1], ranges.opacity, "%.2f");
    studioPropertyLabel("Adds light", "As fire does; off covers what is behind, as smoke does");
    studioToggle("##additive", &emitter.additive);
    studioPropertyLabel("Lit", "The Sun and the sky light it; no shadow falls on it");
    studioToggle("##lit", &emitter.lit);
    emitterField("Softness", "How far before a surface it begins to fade", &emitter.softness, ranges.softness);
}
}// namespace

// Rust's PARTICLES section: the scene's emitters, the chosen one's values, and their clock.
void GUI::renderParticleRows()
{
    Kataglyphis::VulkanRendererInternals::ParticleSettings &particles = renderSettings.particles;
    const ParticleRanges &ranges = Kataglyphis::VulkanRendererInternals::particleRanges();
    const ImVec2 wide(-FLT_MIN, 0.0F);

    if (particles.count > 0) {
        sectionHeader("PARTICLES", "##particles_playing", &particles.playing);
        ImGui::SetItemTooltip("Off holds every particle where it is");
    } else {
        sectionHeader("PARTICLES");
    }

    const glm::vec3 target = studio->toolCamera.target;
    const float size = kNewEmitterSize * glm::distance(target, studio->toolCamera.position);
    studioBeginDisabled(particles.count >= ranges.max_emitters);
    const bool sparks = ImGui::Button("Add sparks", wide);
    const bool smoke = ImGui::Button("Add smoke", wide);
    studioEndDisabled();
    if (sparks || smoke) {
        studio->chosenEmitter = particles.count;
        addEmitter(particles,
          sparks ? Kataglyphis::VulkanRendererInternals::sparksEmitter(target, size)
                 : Kataglyphis::VulkanRendererInternals::smokeEmitter(target, size));
    }
    if (particles.count == 0) {
        mutedWrappedText("A new emitter stands where the camera looks.");
        return;
    }
    if (renderMode() != 0) { mutedWrappedText("Drawn over the traced picture: no ray meets them."); }

    // Another scene may have taken some.
    studio->chosenEmitter = std::min<std::size_t>(studio->chosenEmitter, particles.count - 1U);
    for (std::size_t index = 0; index < particles.count; ++index) {
        const std::string name = "Emitter " + std::to_string(index + 1);
        RowSpec spec;
        spec.name = name;
        spec.detail = particles.emitters[index].additive ? "Additive" : "Blended";
        spec.highlighted = index == studio->chosenEmitter;
        spec.marked = spec.highlighted;
        ImGui::PushID(static_cast<int>(index));
        if (listRow("emitter_row", spec).clicked) { studio->chosenEmitter = index; }
        ImGui::PopID();
    }

    ParticleEmitter &emitter = particles.emitters[studio->chosenEmitter];
    // By index, so a drag never goes on in another emitter's field.
    ImGui::PushID(static_cast<int>(studio->chosenEmitter));
    if (beginStudioProperties("##emitter", propertyLabelWidth())) {
        emitterBirthRows(emitter, ranges);
        emitterMotionRows(emitter, ranges);
        emitterLookRows(emitter, ranges);
        endStudioProperties();
    }
    ImGui::PopID();
    if (ImGui::Button("Remove emitter", wide)) {
        removeEmitter(particles, studio->chosenEmitter);
        return;
    }

    if (beginStudioProperties("##particle_clock", propertyLabelWidth())) {
        emitterSlider("Clock", "Particle seconds per second", &particles.speed, ranges.clock, "%.2f");
        endStudioProperties();
    }
    if (ImGui::Button("Restart particles", wide)) { ++particles.restarts; }
    studioBeginDisabled(particles.playing);
    if (ImGui::Button("Step particles", wide)) {
        particles.seconds += Kataglyphis::VulkanRendererInternals::kParticleStepSeconds;
    }
    studioEndDisabled();
}

void GUI::renderSkyInspector()
{
    sectionHeader("SKYBOX", "##skybox_enabled", &guiSceneSharedVars.skybox_enabled);
    studioBeginDisabled(!guiSceneSharedVars.skybox_enabled);
    if (beginStudioProperties("##skybox", propertyLabelWidth())) {
        static constexpr std::array<const char *, 2> kSkies = { "Photo", "Atmosphere" };
        studioPropertyLabel(
          "Sky", "Atmosphere computes the sky from the sun's height and the air; it dims and reddens a low sun");
        int sky = guiSceneSharedVars.atmosphere_enabled ? 1 : 0;
        if (studioSegmented("##sky", &sky, kSkies, {}, -1.0F)) { guiSceneSharedVars.atmosphere_enabled = sky == 1; }
        studioBeginDisabled(!guiSceneSharedVars.atmosphere_enabled);
        studioPropertyLabel("Haze", "Dust and water in the air, as a multiple of a clear day's");
        studioSlider("##haze", &guiSceneSharedVars.atmosphere_haze, 0.0F, kMaxAtmosphereHaze, "%.2f");
        studioPropertyLabel(
          "Distance", "How many kilometres of air the scene's size stands for: it dims and blues what is far away");
        studioSlider(
          "##air_distance", &guiSceneSharedVars.atmosphere_distance, 0.0F, kMaxAtmosphereDistance, "%.1f km");
        studioEndDisabled();
        endStudioProperties();
    }
    studioEndDisabled();
    if (const char *note = skyNote(); note != nullptr) { mutedWrappedText(note); }

    // Rust's Sky tab holds it too: the value is the Sun's, the light the sky's.
    sectionHeader("ENVIRONMENT");
    if (beginStudioProperties("##environment", propertyLabelWidth())) {
        studioPropertyLabel("Ambient", "How strongly the sky lights the scene");
        studioSlider("##ambient", &guiSceneSharedVars.directional_light_ambient, kMinUnitSetting, kMaxAmbient, "%.2f");
        studioPropertyLabel(
          "Occluded", "The sky lights a place only as far as the scene lets it see the sky; baked once per scene");
        studioToggle("##sky_visibility", &guiSceneSharedVars.sky_visibility_enabled);
        endStudioProperties();
    }

    sectionHeader("FOG", "##fog_enabled", &guiSceneSharedVars.fog_enabled);
    studioBeginDisabled(!guiSceneSharedVars.fog_enabled);
    if (beginStudioProperties("##fog", propertyLabelWidth())) {
        studioPropertyLabel(
          "Density", "The share of what stands as far away as the scene is large that the fog hides at the ground");
        studioSlider("##fog_density", &guiSceneSharedVars.fog_density, kMinUnitSetting, kMaxFogDensity, "%.2f");
        studioPropertyLabel("Height", "How high the fog reaches before it thins out, in sizes of the scene");
        studioSlider("##fog_height", &guiSceneSharedVars.fog_height, kMinFogHeight, kMaxFogHeight, "%.2f");
        studioPropertyLabel("Glow", "How much brighter the fog is towards the sun than away from it");
        studioSlider("##fog_glow", &guiSceneSharedVars.fog_glow, kMinUnitSetting, kMaxFogGlow, "%.2f");
        endStudioProperties();
    }
    studioEndDisabled();

    sectionHeader("CLOUDS", "##clouds_enabled", &guiSceneSharedVars.clouds_enabled);
    studioBeginDisabled(!guiSceneSharedVars.clouds_enabled);
    if (beginStudioProperties("##clouds", propertyLabelWidth())) {
        studioPropertyLabel("March steps", "Samples along each view ray through the cloud box (cloud.num_march_steps)");
        studioSlider("##march_steps",
          &guiSceneSharedVars.cloud_num_march_steps,
          Kataglyphis::kMinCloudMarchSteps,
          Kataglyphis::kMaxCloudMarchSteps);
        studioPropertyLabel(
          "Light steps", "Samples from each view sample toward the sun (cloud.num_march_steps_to_light)");
        studioSlider("##light_steps",
          &guiSceneSharedVars.cloud_num_march_steps_to_light,
          Kataglyphis::kMinCloudLightMarchSteps,
          Kataglyphis::kMaxCloudLightMarchSteps);
        studioPropertyLabel("Density", "Multiplies every noise sample; the box keeps its size (cloud.scale)");
        studioSlider("##density",
          &guiSceneSharedVars.cloud_density_multiplier,
          Kataglyphis::kMinCloudDensityMultiplier,
          kMaxCloudDensityMultiplier,
          "%.3f");
        studioPropertyLabel("Coverage", "Noise below this threshold is clear sky (cloud.threshold)");
        studioSlider(
          "##coverage", &guiSceneSharedVars.cloud_coverage_threshold, kMinUnitSetting, kMaxUnitSetting, "%.3f");
        studioPropertyLabel("Pillowness", "cloud.pillowness");
        studioSlider("##pillowness", &guiSceneSharedVars.cloud_pillowness, kMinUnitSetting, kMaxUnitSetting, "%.3f");
        studioPropertyLabel("Cirrus", "cloud.cirrus_effect");
        studioSlider("##cirrus", &guiSceneSharedVars.cloud_cirrus_effect, kMinUnitSetting, kMaxUnitSetting, "%.3f");
        studioPropertyLabel("Powder effect", "cloud.powder_effect");
        studioToggle("##powder_effect", &guiSceneSharedVars.cloud_powder_effect);
        studioPropertyLabel(
          "Half resolution", "March a quarter of the pixels and fill the rest by depth: faster, softer at cloud edges");
        studioToggle("##cloud_half_resolution", &guiSceneSharedVars.cloud_half_resolution);
        studioPropertyLabel("Cloud shadows",
          "The clouds dim the sun on what lies below them; the path tracer averages their drift in the wind");
        studioToggle("##cloud_shadows", &guiSceneSharedVars.cloud_shadows);
        // Logarithmic drags step in the normalized range, so 2.5 crosses 0.001..1000 in about 400 px.
        studioPropertyLabel("Scale", "Half extent of the cloud box in tens of units (cloud.radius)");
        studioDragAxes("##cloud_scale",
          guiSceneSharedVars.cloud_mesh_scale,
          2.5F,
          Kataglyphis::kMinCloudMeshExtent,
          kMaxCloudMeshExtent,
          "%.1f",
          ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        studioPropertyLabel("Offset", "Centre of the cloud box (cloud.offset)");
        studioDragAxes("##cloud_offset",
          guiSceneSharedVars.cloud_mesh_offset,
          1.0F,
          kMinCloudMeshOffset,
          kMaxCloudMeshOffset,
          "%.1f",
          ImGuiSliderFlags_AlwaysClamp);
        studioPropertyLabel("Wind", "Units per second the noise drifts through the box (cloud.wind_offset)");
        studioDragAxes("##cloud_wind",
          guiSceneSharedVars.cloud_wind,
          0.1F,
          -kMaxCloudWindSpeed,
          kMaxCloudWindSpeed,
          "%.1f",
          ImGuiSliderFlags_AlwaysClamp);
        endStudioProperties();
    }
    studioEndDisabled();
}

// Rust's QUALITY row: the preset the settings are at, Custom after an edit of a knob one sets; Custom cannot be picked.
void GUI::renderQualityRows()
{
    // OxidANT's four, then Custom; QualityPresetDrift holds the count.
    static const std::vector<std::string> presets = Kataglyphis::qualityPresetLabels();
    std::array<const char *, kQualityPresetCount + 1> labels{};
    labels.fill("");
    for (std::size_t index = 0; index < std::min(presets.size(), kQualityPresetCount); ++index) {
        labels[index] = presets[index].c_str();
    }
    labels.back() = "Custom";
    constexpr std::array<bool, kQualityPresetCount + 1> pickable = { true, true, true, true, false };

    sectionHeader("QUALITY");
    if (beginStudioProperties("##quality", propertyLabelWidth())) {
        studioPropertyLabel(
          "Preset", "Low and Medium render deferred with FXAA and steer the render scale; High is the default");
        const std::optional<std::size_t> matching =
          Kataglyphis::matchingQualityPreset(guiRendererSharedVars, guiSceneSharedVars);
        int picked = static_cast<int>(matching.value_or(kQualityPresetCount));
        if (studioSegmented("##quality_preset", &picked, labels, pickable, -1.0F)) {
            std::ignore = Kataglyphis::applyQualityPreset(
              static_cast<std::size_t>(picked), guiRendererSharedVars, guiSceneSharedVars);
        }
        endStudioProperties();
    }
}

// Rust's render-scale rows: the scene's share of the output, by hand or steered toward a frame rate.
void GUI::renderRenderScaleRows()
{
    const Kataglyphis::RenderScaleRanges ranges = Kataglyphis::renderScaleRanges();
    if (beginStudioProperties("##render_scale", propertyLabelWidth())) {
        studioBeginDisabled(guiRendererSharedVars.render_scale_auto);
        studioPropertyLabel("Render scale",
          "The scene's resolution against the viewport; temporal AA fills it up, else the tonemap does");
        studioSlider("##render_scale", &guiRendererSharedVars.render_scale, ranges.minScale, ranges.maxScale, "%.2f");
        studioEndDisabled();
        studioPropertyLabel(
          "Auto scale", "Lowers the scale while frames miss the target and raises it while they have room");
        studioToggle("##render_scale_auto", &guiRendererSharedVars.render_scale_auto);
        studioBeginDisabled(!guiRendererSharedVars.render_scale_auto);
        studioPropertyLabel("Target", "The frame rate Auto aims at");
        studioSlider("##render_scale_target_fps",
          &guiRendererSharedVars.render_scale_target_fps,
          ranges.minTargetFps,
          ranges.maxTargetFps,
          "%.0f FPS");
        studioEndDisabled();
        endStudioProperties();
    }
    const ImGuiIO &io = ImGui::GetIO();
    const auto width = static_cast<uint32_t>(io.DisplaySize.x * io.DisplayFramebufferScale.x);
    const auto height = static_cast<uint32_t>(io.DisplaySize.y * io.DisplayFramebufferScale.y);
    mutedWrappedText(Kataglyphis::renderScaleSummary(guiRendererSharedVars, width, height).c_str());
}

void GUI::renderRenderInspector()
{
    const int mode = displayedRenderMode();
    renderModeSwitch("##render_mode", -1.0F);
    if (!renderUserSelectionForRRT) {
        mutedWrappedText("This device lacks what ray and path tracing need.");
    } else if (renderMode() != 0 && guiRendererSharedVars.debug_view != VulkanRendererInternals::DebugView::Off) {
        mutedWrappedText((std::string(kRenderModeLabels[static_cast<std::size_t>(renderMode())])
                          + " rasters: a debug view is drawn by the rasteriser.")
            .c_str());
    } else if (!rendererFeedback.tracingReady) {
        mutedWrappedText(renderMode() != 0 ? "Your pick starts once a model has loaded; Raster cancels it."
                                           : "Ray and path tracing start once a model has loaded.");
    }

    renderQualityRows();
    renderRenderScaleRows();

    studioBeginDisabled(mode != 0);
    if (beginStudioProperties("##raster", propertyLabelWidth())) {
        studioPropertyLabel("Raster path", "Forward shades while drawing; deferred shades a G-buffer afterwards");
        int raster_path = (guiRendererSharedVars.rasterizationMode == RasterizationMode::Deferred) ? 1 : 0;
        if (studioSegmented("##raster_path", &raster_path, kRasterPathLabels, {}, -1.0F)) {
            guiRendererSharedVars.rasterizationMode =
              (raster_path == 1) ? RasterizationMode::Deferred : RasterizationMode::Forward;
        }
        endStudioProperties();
    }
    studioEndDisabled();

    sectionHeader("ANTI-ALIASING");
    if (beginStudioProperties("##anti_aliasing", propertyLabelWidth())) {
        // Rust has no such row, as its forward pass always takes four samples.
        studioBeginDisabled(mode != 0 || guiRendererSharedVars.rasterizationMode == RasterizationMode::Deferred);
        studioPropertyLabel("MSAA", "Four samples a pixel smooth the edges the forward path draws");
        int msaa_mode = static_cast<int>(guiRendererSharedVars.msaaMode);
        if (studioSegmented("##msaa_mode", &msaa_mode, MSAA_MODE_LABELS, {}, -1.0F)) {
            guiRendererSharedVars.msaaMode = static_cast<MsaaMode>(msaa_mode);
        }
        studioEndDisabled();
        // The path tracer averages its own samples.
        studioBeginDisabled(mode == 2);
        studioPropertyLabel(
          "Temporal AA", "Averages the last frames, each sampled at another place in its pixels, in place of FXAA");
        studioToggle("##temporal_aa", &guiRendererSharedVars.temporal_aa);
        studioEndDisabled();
        studioBeginDisabled(temporalResolves(guiRendererSharedVars, mode));
        studioPropertyLabel("FXAA", "After the tonemap: never, on raster frames only, or on every frame");
        int fxaa_mode = static_cast<int>(guiRendererSharedVars.fxaaMode);
        if (studioSegmented("##fxaa_mode", &fxaa_mode, FXAA_MODE_LABELS, {}, -1.0F)) {
            guiRendererSharedVars.fxaaMode = static_cast<FxaaMode>(fxaa_mode);
        }
        studioEndDisabled();
        endStudioProperties();
    }

    // Rust's POST rows, ranges and defaults.
    sectionHeader("POST");
    if (beginStudioProperties("##post", propertyLabelWidth())) {
        studioPropertyLabel("Bloom", "The glow around radiance past white; 0 turns it off");
        studioSlider("##bloom_strength", &guiRendererSharedVars.bloom_strength, 0.0F, kMaxBloomStrength, "%.2f");
        studioPropertyLabel("SSAO", "Ambient occlusion strength; 0 turns it off");
        studioSlider("##ssao_strength", &guiRendererSharedVars.ssao_strength, 0.0F, kMaxSsaoStrength, "%.2f");
        studioBeginDisabled(guiRendererSharedVars.ssao_strength <= 0.0F);
        studioPropertyLabel("SSAO radius", "How far away an occluder still darkens a surface, in scene units");
        studioSlider("##ssao_radius", &guiRendererSharedVars.ssao_radius, kMinSsaoRadius, kMaxSsaoRadius, "%.2f");
        const char *no_rays =
          tracedOcclusionHint(rendererFeedback.offersTracedOcclusion, mode, guiRendererSharedVars.rasterizationMode);
        studioBeginDisabled(no_rays != nullptr);
        studioPropertyLabel("AO", no_rays != nullptr ? no_rays : "From the depth buffer, or by rays into the scene");
        tracedPick("##occlusion_source", guiRendererSharedVars.traced_ao, kOcclusionSourceLabels);
        studioEndDisabled();
        const bool traced_ao = no_rays == nullptr && guiRendererSharedVars.traced_ao;
        const char *bent_hint =
          "Takes the sky's diffuse light from where SSAO finds it open, not from about the normal";
        if (traced_ao) {
            bent_hint = "Traced AO tells how much of the sky is hidden, not where; pick GTAO for bent normals";
        }
        if (!rendererFeedback.offersBentNormals) {
            bent_hint = "This device shows a shader too few textures at once for bent normals";
        }
        studioBeginDisabled(traced_ao || !rendererFeedback.offersBentNormals);
        studioPropertyLabel("Bent normals", bent_hint);
        studioToggle("##bent_normals", &guiRendererSharedVars.bent_normals);
        studioEndDisabled();
        studioEndDisabled();
        studioBeginDisabled(
          no_rays != nullptr || !(guiRendererSharedVars.traced_shadows || guiRendererSharedVars.traced_ao));
        studioPropertyLabel("Rays", "What a pixel casts a frame for traced shadows, and again for traced AO");
        studioSlider("##traced_rays", &guiRendererSharedVars.traced_rays_per_pixel, 1, kMaxTracedRaysPerPixel);
        studioEndDisabled();
        // The forward path keeps no picture of its surfaces that a mirror could ask.
        studioBeginDisabled(!rendererFeedback.offersReflections
                            || guiRendererSharedVars.rasterizationMode != RasterizationMode::Deferred);
        studioPropertyLabel("Reflections",
          rendererFeedback.offersReflections
            ? "Smooth surfaces mirror what the picture shows, on the deferred path; the sky fills the rest"
            : "This device shows a shader too few textures at once for reflections");
        studioToggle("##reflections", &guiRendererSharedVars.reflections);
        studioBeginDisabled(!guiRendererSharedVars.reflections);
        studioPropertyLabel("Mirror roughness", "Surfaces rougher than this mirror the sky alone");
        studioSlider("##reflection_roughness",
          &guiRendererSharedVars.reflection_roughness,
          kMinReflectionRoughness,
          kMaxReflectionRoughness,
          "%.2f");
        studioEndDisabled();
        studioEndDisabled();
        studioBeginDisabled(guiRendererSharedVars.auto_exposure);
        studioPropertyLabel("Exposure", "In stops; auto exposure overrides it");
        studioSlider("##exposure_ev", &guiRendererSharedVars.exposure_ev, kMinExposureEv, kMaxExposureEv, "%.1f EV");
        studioEndDisabled();
        studioPropertyLabel("Auto exposure", "Meters the frame's histogram");
        studioToggle("##auto_exposure", &guiRendererSharedVars.auto_exposure);
        studioBeginDisabled(!guiRendererSharedVars.auto_exposure);
        studioPropertyLabel("Adaptation", "Higher settles faster");
        studioSlider("##auto_exposure_speed",
          &guiRendererSharedVars.auto_exposure_speed,
          kMinAutoExposureSpeed,
          kMaxAutoExposureSpeed,
          "%.1f");
        studioPropertyLabel("Adapted", "The EV auto exposure settled on, a few frames late");
        const std::string adapted = adaptedExposureLabel();
        ImGui::AlignTextToFramePadding();
        mutedText(adapted.empty() ? "-" : adapted.c_str());
        studioEndDisabled();
        studioPropertyLabel(
          "Tonemapper", "ACES keeps the photo sky as shot; PBR Neutral keeps base colours; AgX desaturates highlights");
        int tonemapper = static_cast<int>(guiRendererSharedVars.tonemapper);
        if (studioSegmented("##tonemapper", &tonemapper, TONEMAPPER_LABELS, {}, -1.0F)) {
            guiRendererSharedVars.tonemapper = static_cast<Tonemapper>(tonemapper);
        }
        studioPropertyLabel("Dither", "Breaks the bands of an 8-bit gradient with under half a code of noise");
        studioToggle("##dither", &guiRendererSharedVars.dither);
        studioBeginDisabled(!rendererFeedback.gradesColors);
        studioPropertyLabel(
          "Grade", "How much of the colour table's grade shows; KATAGLYPHIS_COLOR_LUT names its .cube file");
        studioSlider(
          "##color_table_strength", &guiRendererSharedVars.color_table_strength, 0.0F, kMaxColorTableStrength, "%.2f");
        studioEndDisabled();
        studioBeginDisabled(!rendererFeedback.offersHdr);
        studioPropertyLabel(
          "HDR", "Shows highlights brighter than white, where the display and the system's HDR mode offer it");
        studioToggle("##hdr", &guiRendererSharedVars.hdr);
        studioEndDisabled();
        studioBeginDisabled(!rendererFeedback.offersHdr || !guiRendererSharedVars.hdr);
        studioPropertyLabel("Paper white", "How bright white and the editor show, in nits");
        studioSlider(
          "##hdr_paper_white", &guiRendererSharedVars.hdr_paper_white, kMinPaperWhite, kMaxPaperWhite, "%.0f");
        studioPropertyLabel("Peak", "The brightest the display shows, in nits");
        studioSlider("##hdr_peak", &guiRendererSharedVars.hdr_peak, kMinPeak, kMaxPeak, "%.0f");
        studioEndDisabled();
        endStudioProperties();
    }

    sectionHeader("DISPLAY");
    if (beginStudioProperties("##display", propertyLabelWidth())) {
        studioPropertyLabel("VSync", "On waits for the display's refresh; off presents each frame as it finishes");
        studioToggle("##vsync", &guiRendererSharedVars.vsync);
        endStudioProperties();
    }

    sectionHeader("PATH TRACING");
    studioBeginDisabled(mode != 2);
    if (beginStudioProperties("##path_tracing", propertyLabelWidth())) {
        studioPropertyLabel("Samples / pixel", "Paths per pixel and frame; a change restarts the accumulation");
        studioSlider("##samples_per_pixel", &guiRendererSharedVars.pathTracingSamplesPerPixel, 1, 64);
        studioPropertyLabel("Max bounces", "Segments per path; a change restarts the accumulation");
        studioSlider("##max_bounces", &guiRendererSharedVars.pathTracingMaxBounces, 1, 16);
        studioPropertyLabel(
          "Stop at", "Samples per pixel after which the picture is done and the GPU rests; 0 goes on");
        studioSlider("##target_samples", &guiRendererSharedVars.pathTracingTargetSamples, 0, 4096);
        studioPropertyLabel(
          "Firefly clamp", "The brightest a sample may be: less noise, but a darker picture; 0 turns it off");
        studioSlider("##clamp_sample", &guiRendererSharedVars.pathTracingClampSample, 0.0F, 100.0F, "%.1f");
        studioPropertyLabel(
          "Denoise", "Filters the picture along its surfaces while it holds few samples; a grown mean stays as it is");
        studioToggle("##denoise", &guiRendererSharedVars.pathTracingDenoise);
        studioPropertyLabel(
          "Lens radius", "Depth of field, in scene units: a wider lens blurs more off the focus; 0 is a pinhole");
        studioSlider("##lens_radius", &guiRendererSharedVars.pathTracingLensRadius, 0.0F, 1.0F, "%.3f");
        studioPropertyLabel(
          "Focus distance", "From the camera to what stays sharp, in scene units; it needs a lens radius");
        studioSlider("##focus_distance", &guiRendererSharedVars.pathTracingFocusDistance, 0.1F, 100.0F, "%.2f");
        studioPropertyLabel(
          "Sample the sky", "Light from the bright parts of the sky: the same picture with less noise");
        studioToggle("##sample_sky", &guiRendererSharedVars.pathTracingSampleSky);
        studioPropertyLabel(
          "Sample glowing surfaces", "Light from lamps and other glowing surfaces: the same picture with less noise");
        studioToggle("##sample_emitters", &guiRendererSharedVars.pathTracingSampleEmitters);
        studioPropertyLabel(
          "White furnace", "A white surface everywhere under a uniform sky of radiance 1, without the sun");
        studioToggle("##white_furnace", &guiRendererSharedVars.pathTracingFurnace);
        studioPropertyLabel("Accumulated", "Samples per pixel in the running mean");
        const std::uint64_t held = rendererFeedback.pathTracingAccumulatedSamples;
        const int target = guiRendererSharedVars.pathTracingTargetSamples;
        std::string accumulated = std::to_string(held);
        if (target > 0 && held < static_cast<std::uint64_t>(target)) { accumulated += " of " + std::to_string(target); }
        accumulated += " samples";
        if (target > 0 && held >= static_cast<std::uint64_t>(target)) { accumulated += ", done"; }
        ImGui::AlignTextToFramePadding();
        mutedText(accumulated.c_str());
        endStudioProperties();
    }
    if (ImGui::Button("Restart accumulation", ImVec2(-FLT_MIN, 0.0F))) {
        guiRendererSharedVars.pathTracingRestartRequested = true;
    }
    studioEndDisabled();
    if (ImGui::Button("Save as .hdr", ImVec2(-FLT_MIN, 0.0F))) { guiRendererSharedVars.hdr_save_requested = true; }
    ImGui::SetItemTooltip("The view's light before exposure and tonemap, into screenshots/");

    // Wrong culling has no visual signature beyond missing geometry; the switch tells whether it is the cause.
    sectionHeader("FRUSTUM CULLING", "##frustum_culling", &guiRendererSharedVars.frustum_culling_enabled);
    mutedWrappedText("Off draws every mesh and shadow caster. The profiler's Visibility tab counts both.");

    sectionHeader("OCCLUSION CULLING");
    if (beginStudioProperties("##occlusion_culling", propertyLabelWidth())) {
        studioBeginDisabled(!rendererFeedback.offersOcclusionCulling);
        studioPropertyLabel("Occlusion", "Skips what nearer surfaces hide");
        studioToggle("##occlusion", &guiRendererSharedVars.occlusion_culling_enabled);
        studioEndDisabled();
        endStudioProperties();
    }
    const auto &visibility = rendererFeedback.visibility;
    mutedWrappedText(Kataglyphis::occlusionSummary(
      rendererFeedback.offersOcclusionCulling && guiRendererSharedVars.occlusion_culling_enabled,
      visibility.occlusion_drawn,
      visibility.occlusion_considered)
        .c_str());

    const VulkanRendererInternals::LodRow &levels = VulkanRendererInternals::lodRow();
    sectionHeader(levels.label.c_str(), "##lod", &guiRendererSharedVars.lod_enabled);
    mutedWrappedText(levels.hint.c_str());

    renderDebugRows();
    renderAdapterRows();

    sectionHeader("SHADERS");
    if (ImGui::Button("Reload all shaders", ImVec2(-FLT_MIN, 0.0F))) {
        guiRendererSharedVars.shader_hot_reload_triggered = true;
    }
    ImGui::SetItemTooltip("F5");
}

// Rust's DEBUG section; too many views to stand beside each other, so they drop down.
void GUI::renderDebugRows()
{
    using namespace VulkanRendererInternals;
    sectionHeader("DEBUG");
    const DebugViewRow &shown = debugViewRow(guiRendererSharedVars.debug_view);
    if (beginStudioProperties("##debug", propertyLabelWidth())) {
        studioPropertyLabel("Debug view",
          "One value of the surfaces, as stored, in place of the lit picture; the traced modes raster meanwhile");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##debug_view", shown.label.c_str(), ImGuiComboFlags_HeightLargest)) {
            for (const DebugViewRow &row : debugViewRows()) {
                const bool picked = row.view == guiRendererSharedVars.debug_view;
                if (ImGui::Selectable(row.label.c_str(), picked)) { guiRendererSharedVars.debug_view = row.view; }
                ImGui::SetItemTooltip("%s", row.hint.c_str());
                if (picked) { ImGui::SetItemDefaultFocus(); }
            }
            ImGui::EndCombo();
        }
        endStudioProperties();
    }
    if (shown.view != DebugView::Off) {
        mutedWrappedText((shown.hint + ".").c_str());
        mutedWrappedText("Without light, sky, clouds, fog, bloom, exposure, tonemapper and temporal AA or FXAA.");
    }
    renderDebugLineRows();
}

// Lines over whatever the scene shows, each kind with its own switch.
void GUI::renderDebugLineRows()
{
    using namespace VulkanRendererInternals;
    std::uint8_t &sets = guiRendererSharedVars.debug_lines;
    if (beginStudioProperties("##debug_lines", propertyLabelWidth())) {
        for (const DebugLineRow &row : debugLineRows()) {
            studioPropertyLabel(row.label.c_str(), row.hint.c_str());
            bool on = hasLines(sets, row.set);
            if (studioToggle(("##" + row.label).c_str(), &on)) { sets = withLines(sets, row.set, on); }
        }
        endStudioProperties();
    }
    if (hasLines(sets, DebugLineSet::CullingFrustum) && displayedRenderMode() != 0) {
        mutedWrappedText("The traced modes cull nothing, so nothing is left out.");
    }
}

// Rust's ADAPTER section, every physical device listed; Use moves the renderer to one, where Rust's viewer restarts.
void GUI::renderAdapterRows()
{
    sectionHeader("ADAPTER");
    std::array<char, 32> api{};
    formatApiVersion(api, studio->apiVersion);
    mutedWrappedText((std::string(api.data()) + "  \xC2\xB7  " + studio->deviceName).c_str());
    if (!device) { return; }
    const std::vector<Kataglyphis::AdapterEntry> &adapters = device->adapters();
    const std::size_t in_use = device->adapterInUse();
    if (const std::optional<Kataglyphis::AdapterHint> hint = Kataglyphis::adapterHint(adapters, in_use);
      hint.has_value()) {
        mutedWrappedText(hint->tooltip);
    }
    for (std::size_t row = 0; row < adapters.size(); ++row) {
        const Kataglyphis::AdapterEntry &entry = adapters[row];
        ImGui::PushID(static_cast<int>(row));
        if (row == in_use) {
            ImGui::AlignTextToFramePadding();
            mutedText("In use");
        } else {
            studioBeginDisabled(!entry.usable());
            if (ImGui::Button("Use")) { studio->adapterRequest = entry.relaunchName; }
            studioEndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip(
                  "%s", entry.usable() ? "Moves the renderer to this adapter" : "The renderer cannot use it");
            }
        }
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextUnformatted(entry.entryLabel.c_str());
        const std::string detail = entry.usable() ? std::string(Kataglyphis::adapterClassName(entry.type))
                                                  : std::string(Kataglyphis::adapterClassName(entry.type))
                                                      + "  \xC2\xB7  " + entry.unusableReason;
        mutedWrappedText(detail.c_str());
        ImGui::EndGroup();
        ImGui::PopID();
    }
}

auto GUI::takeAdapterRequest() -> std::string { return std::exchange(studio->adapterRequest, {}); }

auto GUI::layout() const -> const EditorLayout & { return studio->layout; }

void GUI::setLayout(const EditorLayout &wanted) { studio->layout = wanted; }

auto GUI::takePreferencesRequest() -> PreferencesRequest
{ return std::exchange(studio->preferencesRequest, PreferencesRequest::None); }

auto GUI::drawnNotice() const -> std::string_view { return studio->drawnNotice; }

auto GUI::drawnNoticeTone() const -> std::optional<NoticeTone> { return studio->drawnNoticeTone; }

auto GUI::drawnChip() const -> std::string_view { return studio->drawnChip; }

void GUI::renderProfilerDock(float height)
{
    if (beginStudioDock("##studio_profiler", ImGuiDir_Down, height)) {
        if (ImGui::BeginTabBar("##profiler_tabs")) {
            if (studioTabItem("Performance")) {
                renderProfilerTab();
                ImGui::EndTabItem();
            }
            if (studioTabItem("Visibility")) {
                renderVisibilityTab();
                ImGui::EndTabItem();
            }
            if (studioTabItem("Memory")) {
                renderMemoryTab();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    }
    endStudioDock();
}

void GUI::renderProfilerTab()
{
    const ImGuiIO &io = ImGui::GetIO();
    const ImGuiStyle &style = ImGui::GetStyle();
    constexpr ImGuiTableFlags kFlags =
      ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoSavedSettings;
    if (!ImGui::BeginTable("##performance", 2, kFlags)) { return; }
    ImGui::TableSetupColumn("frame", ImGuiTableColumnFlags_WidthStretch, 0.4F);
    ImGui::TableSetupColumn("gpu", ImGuiTableColumnFlags_WidthStretch, 0.6F);

    // Captions get their own row: a cell's baseline offset would otherwise carry into its neighbour.
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    studioCaption("FRAME");
    ImGui::TableSetColumnIndex(1);
    studioCaption("GPU PASSES");

    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    const float frame_ms = (io.Framerate > 0.0F) ? 1000.0F / io.Framerate : 0.0F;
    const int decimals = (frame_ms >= 100.0F) ? 0 : ((frame_ms >= 10.0F) ? 1 : 2);
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%.*f", decimals, static_cast<double>(frame_ms));
    ImGui::PushFont(nullptr, kKataglyphisUiFontPixels * kStudioFigureScale);
    const float figure_ascent = ImGui::GetFontBaked()->Ascent;
    ImGui::TextUnformatted(text.data());
    ImGui::PopFont();
    ImGui::SameLine(0.0F, style.ItemInnerSpacing.x);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::round(figure_ascent - ImGui::GetFontBaked()->Ascent));
    mutedText("ms");
    std::snprintf(text.data(), text.size(), "%.0f FPS", static_cast<double>(io.Framerate));
    mutedText(text.data());

    if (studio->frameTimeCount > 0) {
        float peak = 1.0F;
        for (std::size_t sample = 0; sample < studio->frameTimeCount; ++sample) {
            peak = std::max(peak, studio->frameTimesMs[sample]);
        }
        const bool full = studio->frameTimeCount == studio->frameTimesMs.size();
        const float graph_height =
          std::max(ImGui::GetContentRegionAvail().y - style.CellPadding.y, ImGui::GetFrameHeight() * 1.5F);
        ImGui::PlotLines("##frame_times",
          studio->frameTimesMs.data(),
          static_cast<int>(studio->frameTimeCount),
          full ? static_cast<int>(studio->nextFrameTime) : 0,
          nullptr,
          0.0F,
          peak * 1.25F,
          ImVec2(-FLT_MIN, graph_height));
    }

    ImGui::TableSetColumnIndex(1);
    ImGui::PushStyleVarY(ImGuiStyleVar_CellPadding, std::round(style.CellPadding.y * 0.5F));
    renderGpuPassTimings(
      rendererFeedback.gpuTimings.supported, rendererFeedback.gpuTimings.pass_ms, GPU_TIMED_PASS_NAMES, frame_ms);
    ImGui::PopStyleVar();

    ImGui::EndTable();
}

void GUI::renderVisibilityTab()
{
    const auto &visibility = rendererFeedback.visibility;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Frustum culling");
    ImGui::SameLine();
    studioToggle("##visibility_culling", &guiRendererSharedVars.frustum_culling_enabled);

    ImGui::PushStyleVarY(ImGuiStyleVar_CellPadding, std::round(ImGui::GetStyle().CellPadding.y * 0.5F));
    if (ImGui::BeginTable("##visibility", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings)) {
        ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("bar", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("count", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("00000 / 00000").x);
        countRow("Meshes drawn", visibility.meshes_drawn, visibility.meshes_total);
        countRow("Shadow casters drawn", visibility.shadow_casters_drawn, visibility.shadow_casters_total);
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
    ImGui::PushStyleColor(ImGuiCol_Text, studio_palette::kTextMuted);
    ImGui::Text("Culled: %u meshes (%.1f %%), %u shadow casters (%.1f %%). Draws: %u",
      visibility.meshes_total - visibility.meshes_drawn,
      culledPercent(visibility.meshes_drawn, visibility.meshes_total),
      visibility.shadow_casters_total - visibility.shadow_casters_drawn,
      culledPercent(visibility.shadow_casters_drawn, visibility.shadow_casters_total),
      visibility.mesh_draw_calls);
    ImGui::PopStyleColor();
}

void GUI::renderMemoryTab()
{
    const auto &memory = rendererFeedback.memory;
    // The dock's default height is short of the rows and the text under them.
    if (ImGui::BeginChild("##memory_rows", ImVec2(0.0F, 0.0F), ImGuiChildFlags_NavFlattened)) {
        ImGui::PushStyleVarY(ImGuiStyleVar_CellPadding, std::round(ImGui::GetStyle().CellPadding.y * 0.5F));
        if (ImGui::BeginTable("##memory", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings)) {
            ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("bar", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("size", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("00000.0 MiB").x);
            memoryRow("In use", memory.inUse, memory.reserved);
            memoryRow("Reserved from the driver", memory.reserved, memory.reserved);
            memoryRow("Pass targets", memory.passTargets, memory.reserved);
            if (memory.cardBudget > 0U) { memoryRow("Of the card's budget", memory.cardUse, memory.cardBudget); }
            ImGui::EndTable();
        }
        ImGui::PopStyleVar();
        std::array<char, 192> text{};
        std::snprintf(text.data(),
          text.size(),
          "%u allocations in %u blocks, this renderer's alone.",
          memory.allocations,
          memory.blocks);
        mutedWrappedText(text.data());
        if (memory.cardBudget > 0U) {
            std::snprintf(text.data(),
              text.size(),
              "The driver counts %.1f MiB for this program on the card and leaves it %.1f MiB in all.",
              mebibytes(memory.cardUse),
              mebibytes(memory.cardBudget));
            mutedWrappedText(text.data());
        } else {
            mutedWrappedText("The driver tells no budget of the card (VK_EXT_memory_budget).");
        }
    }
    ImGui::EndChild();
}

void GUI::renderViewportOverlay(float sceneX0, float sceneY0, float sceneX1, float sceneY1)
{
    const ImGuiStyle &style = ImGui::GetStyle();
    const ImGuiIO &io = ImGui::GetIO();
    const int mode = displayedRenderMode();
    studio->drawnChip.clear();

    std::array<char, 96> mode_text{};
    if (mode == 2) {
        std::snprintf(mode_text.data(),
          mode_text.size(),
          "Path traced  \xC2\xB7  %d spp  \xC2\xB7  %d bounces",
          guiRendererSharedVars.pathTracingSamplesPerPixel,
          guiRendererSharedVars.pathTracingMaxBounces);
    } else if (mode == 1) {
        std::snprintf(mode_text.data(), mode_text.size(), "Ray traced");
    } else {
        const VulkanRendererInternals::DebugView view = guiRendererSharedVars.debug_view;
        const bool shows_view = view != VulkanRendererInternals::DebugView::Off;
        std::snprintf(mode_text.data(),
          mode_text.size(),
          "Raster  \xC2\xB7  %s%s%s",
          (guiRendererSharedVars.rasterizationMode == RasterizationMode::Deferred) ? "Deferred" : "Forward",
          shows_view ? "  \xC2\xB7  " : "",
          shows_view ? VulkanRendererInternals::debugViewRow(view).label.c_str() : "");
    }
    // A load in flight takes the chip, amber, as in Rust's.
    const bool loading = !rendererFeedback.loadProgress.empty();
    const std::string label = loading ? rendererFeedback.loadProgress : std::string(mode_text.data());
    // Rust's chip: the scene's own size and its percentage under a render scale.
    const auto viewport_width = static_cast<uint32_t>((sceneX1 - sceneX0) * io.DisplayFramebufferScale.x);
    const auto viewport_height = static_cast<uint32_t>((sceneY1 - sceneY0) * io.DisplayFramebufferScale.y);
    const std::string extent = Kataglyphis::renderScaleChipText(guiRendererSharedVars, viewport_width, viewport_height);

    const ImVec2 label_size = ImGui::CalcTextSize(label.c_str());
    const float extent_width = ImGui::CalcTextSize(extent.c_str()).x;
    const float dot = ImGui::GetFontSize() * 0.5F;
    const float chip_height = ImGui::GetFrameHeight();
    const float chip_width = style.FramePadding.x * 2.0F + dot + style.ItemInnerSpacing.x + label_size.x
                             + style.ItemSpacing.x * 1.5F + extent_width;
    // The same top band as the dock headers: the vertical window padding, not the horizontal one.
    const ImVec2 chip_max(sceneX1 - style.WindowPadding.x, sceneY0 + style.WindowPadding.y + chip_height);
    const ImVec2 chip_min(chip_max.x - chip_width, sceneY0 + style.WindowPadding.y);
    if (chip_min.x < sceneX0 + style.WindowPadding.x || chip_max.y > sceneY1 - style.WindowPadding.y) { return; }

    // The background list draws above the scene and below every window, and takes no input.
    ImDrawList *drawList = ImGui::GetBackgroundDrawList();
    drawList->AddRectFilled(chip_min, chip_max, ImGui::GetColorU32(studioWithAlpha(studio_palette::kPanel, 0.86F)));
    drawList->AddRect(chip_min, chip_max, ImGui::GetColorU32(studio_palette::kBorder));
    float x = chip_min.x + style.FramePadding.x;
    const float text_y = chip_min.y + (chip_height - label_size.y) * 0.5F;
    drawList->AddCircleFilled(ImVec2(x + dot * 0.5F, chip_min.y + chip_height * 0.5F),
      dot * 0.36F,
      ImGui::GetColorU32(loading ? studio_palette::kWarning : studio_palette::kAccent));
    x += dot + style.ItemInnerSpacing.x;
    drawList->AddText(ImVec2(x, text_y), ImGui::GetColorU32(studio_palette::kText), label.c_str());
    studio->drawnChip = label;
    x += label_size.x + style.ItemSpacing.x * 1.5F;
    drawList->AddText(ImVec2(x, text_y), ImGui::GetColorU32(studio_palette::kTextMuted), extent.c_str());
    if (!loading) { return; }

    // No C++ stage counts what it has done, so Rust's bar along the chip's foot only ever sweeps.
    const LoadSweep sweep = loadSweep(ImGui::GetTime());
    const float bar_width = chip_max.x - chip_min.x;
    const float bar_y = chip_max.y - 2.0F * studio->appliedScale;
    drawList->AddRectFilled(
      ImVec2(chip_min.x, bar_y), chip_max, ImGui::GetColorU32(studioWithAlpha(studio_palette::kAccent, 0.2F)));
    drawList->AddRectFilled(ImVec2(chip_min.x + bar_width * sweep.from, bar_y),
      ImVec2(chip_min.x + bar_width * sweep.to, chip_max.y),
      ImGui::GetColorU32(studio_palette::kAccent));
}

void GUI::renderFloatingWindows()
{
    const float font_size = ImGui::GetFontSize();
    if (studio->showStyleEditor) {
        ImGui::SetNextWindowSize(ImVec2(font_size * 30.0F, font_size * 40.0F), ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Style editor", &studio->showStyleEditor)) { ImGui::ShowStyleEditor(); }
        ImGui::End();
    }
    if (studio->showMetrics) { ImGui::ShowMetricsWindow(&studio->showMetrics); }

    if (studio->openAbout) {
        ImGui::OpenPopup("About##studio_about");
        studio->openAbout = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5F, 0.5F));
    if (ImGui::BeginPopupModal(
          "About##studio_about", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        const float mark = font_size * 2.4F;
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        drawStudioIcon(
          ImGui::GetWindowDrawList(), StudioIcon::Cube, origin, mark, ImGui::GetColorU32(studio_palette::kAccent));
        ImGui::Dummy(ImVec2(mark, mark));
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::PushFont(nullptr, kKataglyphisUiFontPixels * kStudioTitleScale);
        ImGui::TextUnformatted("BeschleunigerBallett");
        ImGui::PopFont();
        mutedText("A Vulkan graphics engine playground");
        ImGui::EndGroup();
        ImGui::Spacing();

        std::array<char, 32> api{};
        formatApiVersion(api, studio->apiVersion);
        const float value_x = font_size * 6.5F;
        const auto about_row = [value_x](const char *name, const char *value) {
            mutedText(name);
            ImGui::SameLine(value_x);
            ImGui::TextUnformatted(value);
        };
        about_row("Version", PROJECT_VERSION);
        about_row("OxidANT", studio->oxidantVersion.c_str());
        about_row("Build", kBuildType);
        about_row("GPU", studio->deviceName.c_str());
        about_row("API", api.data());
        about_row("Dear ImGui", IMGUI_VERSION);
        // CC BY asks for the credit wherever the scene is shown; OxidANT's About shows it the same way.
        if (!rendererFeedback.loadedModelCredit.empty()) {
            mutedText("Scene");
            ImGui::SameLine(value_x);
            ImGui::PushTextWrapPos(value_x + font_size * 22.0F);
            ImGui::TextUnformatted(rendererFeedback.loadedModelCredit.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::Spacing();
        ImGui::TextLinkOpenURL("github.com/Kataglyphis/BeschleunigerBallett", kRepositoryUrl);
        ImGui::Spacing();
        if (ImGui::Button("Close", ImVec2(font_size * 8.0F, 0.0F))
            || ImGui::IsKeyPressed(imguiKeyOf(Control::Quit), false)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void GUI::detachRenderer()
{
    if (!device) { return; }
    // ImGui keeps its atlas's pixels and uploads them again in the next backend's first frame.
    ImGui_ImplVulkan_Shutdown();
    device->getLogicalDevice().destroyDescriptorPool(gui_descriptor_pool);
    gui_descriptor_pool = nullptr;
    device.reset();
}

void GUI::cleanUp()
{
    detachRenderer();
    // Runs even without a device, or a device-lost shutdown leaks the ImGui context; the guard keeps it idempotent.
    if (ImGui::GetCurrentContext() != nullptr) {
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
    }
}

void GUI::create_gui_context()
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();

    // The layout is code; an imgui.ini would only pin the floating tool windows into the working directory.
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    // A focused panel would otherwise hold WASD until the scene is clicked; Esc leaves it (render()).
    io.ConfigNavCaptureKeyboard = false;

    studio->fonts = Kataglyphis::Frontend::configureKataglyphisImGuiFonts(io);
    // render() rescales the theme on its first frame, once the window's content scale is known.
    Kataglyphis::Frontend::applyKataglyphisImGuiDarkTheme();
    studio->oxidantVersion = Kataglyphis::oxidantVersion();

    ImGui_ImplGlfw_InitForVulkan(window->get_window(), false);
}

void GUI::create_vulkan_backend(const vk::Instance &instance, vk::Format post_color_format, uint32_t image_count)
{
    const vk::PhysicalDeviceProperties properties = device->getPhysicalDevice().getProperties();
    studio->deviceName = std::string(properties.deviceName.data());
    studio->apiVersion = properties.apiVersion;
    studio->cpuDevice = properties.deviceType == vk::PhysicalDeviceType::eCpu;

    // Create Descriptor Pool
    std::array<vk::DescriptorPoolSize, 11> gui_pool_sizes = { { { vk::DescriptorType::eSampler, 10 },
      { vk::DescriptorType::eCombinedImageSampler, 10 },
      { vk::DescriptorType::eSampledImage, 10 },
      { vk::DescriptorType::eStorageImage, 10 },
      { vk::DescriptorType::eUniformTexelBuffer, 10 },
      { vk::DescriptorType::eStorageTexelBuffer, 10 },
      { vk::DescriptorType::eUniformBuffer, 10 },
      { vk::DescriptorType::eStorageBuffer, 10 },
      { vk::DescriptorType::eUniformBufferDynamic, 10 },
      { vk::DescriptorType::eStorageBufferDynamic, 10 },
      { vk::DescriptorType::eInputAttachment, 100 } } };

    vk::DescriptorPoolCreateInfo gui_pool_info{};
    gui_pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    gui_pool_info.maxSets = 10 * static_cast<uint32_t>(gui_pool_sizes.size());
    gui_pool_info.poolSizeCount = static_cast<uint32_t>(gui_pool_sizes.size());
    gui_pool_info.pPoolSizes = gui_pool_sizes.data();

    gui_descriptor_pool = vkCheck(
      device->getLogicalDevice().createDescriptorPool(gui_pool_info), "Failed to create a gui descriptor pool!");
    debug::nameObject(device->getLogicalDevice(), gui_descriptor_pool, "imgui");

    Kataglyphis::VulkanRendererInternals::QueueFamilyIndices const indices = device->getQueueFamilies();

    ImGui_ImplVulkan_InitInfo init_info = {};
    init_info.Instance = instance;
    init_info.PhysicalDevice = device->getPhysicalDevice();
    init_info.Device = device->getLogicalDevice();
    init_info.QueueFamily = static_cast<uint32_t>(indices.graphics_family);
    init_info.Queue = device->getGraphicsQueue();
    // Core 1.3 vkCmdBeginRendering, not the KHR alias: the device requires Vulkan 1.3.
    init_info.ApiVersion = vk::makeApiVersion(0, 1, 3, 0);
    // Drawn inside the post pass's vkCmdBeginRendering; imgui deep-copies the format array.
    init_info.UseDynamicRendering = true;
    init_info.PipelineInfoMain.PipelineRenderingCreateInfo = {};
    init_info.PipelineInfoMain.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    const VkFormat color_format = static_cast<VkFormat>(post_color_format);
    init_info.PipelineInfoMain.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    init_info.PipelineInfoMain.PipelineRenderingCreateInfo.pColorAttachmentFormats = &color_format;
    init_info.DescriptorPool = gui_descriptor_pool;
    init_info.PipelineCache = device->getPipelineCache();
    init_info.MinImageCount = 2;
    init_info.ImageCount = image_count;
    init_info.Allocator = VK_NULL_HANDLE;
    init_info.CheckVkResultFn = VK_NULL_HANDLE;
    init_info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;

    if (!ImGui_ImplVulkan_LoadFunctions(
          init_info.ApiVersion, init_info.Device, &Kataglyphis::imguiVulkanFunction, init_info.Instance)) {
        vkFail("Failed to load the Vulkan functions Dear ImGui draws with!");
    }
    ImGui_ImplVulkan_Init(&init_info);
}

GUI::~GUI() { cleanUp(); }
