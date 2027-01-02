// Build integrity: the editor has a control for every setting and binding, and times passes as the Rust GUI.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include "BuildIntegrityScan.hpp"
#include "gui/LoadSweep.hpp"
#include "renderer/OcclusionSummary.hpp"
#include "renderer/PathTracingDispatch.hpp"
#include "renderer/PathTracingHistory.hpp"

import kataglyphis.shared.frontend.key_bindings;
import kataglyphis.vulkan.adapter_choices;
import kataglyphis.vulkan.command_line;
import kataglyphis.vulkan.gui_renderer_shared_vars;
import kataglyphis.vulkan.gui_scene_shared_vars;
import kataglyphis.vulkan.render_scale;

using namespace Kataglyphis::TestSupport::BuildIntegrity;

namespace {

// Declared member names of a plain C++ struct: the identifier before its initializer, array bound or semicolon.
std::vector<std::string> parse_cpp_struct_member_names(const fs::path &header_path, const std::string &decl)
{
    const auto struct_body = cpp_struct_body(readFileText(header_path).value_or(std::string{}), decl);
    if (!struct_body) { return {}; }
    // A type of words, scopes, templates and pointers first: a static_assert or its continuation never matches.
    static const std::regex kMemberDecl(R"(^\s*[\w:<>,\s\*&]+?\s+(\w+)\s*(=|;|\{|\[))");
    std::vector<std::string> names;
    std::istringstream body_stream(*struct_body);
    std::string line;
    while (std::getline(body_stream, line)) {
        const auto comment_pos = line.find("//");
        if (comment_pos != std::string::npos) { line.resize(comment_pos); }
        std::smatch match;
        if (std::regex_search(line, match, kMemberDecl)) { names.push_back(match[1].str()); }
    }
    return names;
}

}// namespace

// The menu bar's and the inspector's mode controls show the drawn mode, so only a reselectable switch can cancel a pick.
TEST(BuildIntegrity, BothRenderModeControlsShareTheReselectableSwitch)
{
    const fs::path gui_path = repoRoot() / "Src" / "GraphicsEngineVulkan" / "gui" / "GUI.cpp";
    const auto lines = readFileLines(gui_path);
    ASSERT_TRUE(lines.has_value()) << "could not open " << gui_path.string();

    std::size_t switch_calls = 0;
    std::vector<std::string> segmented_mode_controls;
    for (const std::string &raw : *lines) {
        const std::string line = strip_line_comment(raw);
        if (line.find("renderModeSwitch(\"##renderer_switch\"") != std::string::npos
            || line.find("renderModeSwitch(\"##render_mode\"") != std::string::npos) {
            ++switch_calls;
        }
        if (line.find("studioSegmented(") != std::string::npos && line.find("kRenderModeLabels") != std::string::npos) {
            segmented_mode_controls.push_back(line);
        }
    }
    EXPECT_EQ(switch_calls, 2U)
      << gui_path.string() << " draws the menu bar's or the inspector's render-mode control outside renderModeSwitch";
    ASSERT_EQ(segmented_mode_controls.size(), 1U)
      << gui_path.string()
      << " builds a render-mode control outside renderModeSwitch:" << joinViolations(segmented_mode_controls);
    EXPECT_NE(segmented_mode_controls.front().find(", true)"), std::string::npos)
      << "renderModeSwitch's control is not reselectable, so Raster cannot cancel a pick that waits for a TLAS";
}

// ImGui's colour picker leaves a typed RGB or HSV value unclamped, so an editor colour goes through studioColorEdit3.
TEST(BuildIntegrity, EditorColourEditsHoldTheirRange)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";
    const fs::path widgets = repo_root / "Src" / "shared" / "imgui" / "KataglyphisImGuiWidgets.ixx";
    ASSERT_TRUE(sourceExists(widgets)) << "missing " << widgets.string();

    std::vector<std::string> violations;
    std::error_code error;
    for (fs::recursive_directory_iterator it(repo_root / "Src", error), end; it != end; it.increment(error)) {
        if (error) { break; }
        const fs::path &path = it->path();
        if (!it->is_regular_file(error) || fs::equivalent(path, widgets, error)) { continue; }
        if (path.extension() != ".cpp" && path.extension() != ".ixx" && path.extension() != ".hpp") { continue; }
        const auto lines = readFileLines(path);
        if (!lines) { continue; }
        for (std::size_t i = 0; i < lines->size(); ++i) {
            const std::string line = strip_line_comment((*lines)[i]);
            if (line.find("ImGui::ColorEdit") != std::string::npos
                || line.find("ImGui::ColorPicker") != std::string::npos) {
                violations.push_back(fs::relative(path, repo_root).generic_string() + ":" + std::to_string(i + 1));
            }
        }
    }
    EXPECT_TRUE(violations.empty()) << "a colour edit outside studioColorEdit3 takes a typed value outside [0, 1]:"
                                    << joinViolations(violations);
}

namespace {

// GUI.cpp (or <consumer_rel>) must name every member of a shared-vars struct, or the member has a reason in <exempt>.
void expect_every_member_has_a_gui_control(const std::string &struct_name,
  const std::string &header_rel,
  const std::string &gui_prefix,
  std::size_t min_members,
  const std::map<std::string, std::string> &exempt,
  const std::string &consumer_rel = "Src/GraphicsEngineVulkan/gui/GUI.cpp")
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const fs::path header_path = repo_root / fs::path(header_rel);
    const fs::path gui_path = repo_root / fs::path(consumer_rel);
    const auto gui_text = readFileText(gui_path);
    ASSERT_TRUE(gui_text.has_value()) << "could not open " << gui_path.string();

    const std::vector<std::string> members = parse_cpp_struct_member_names(header_path, "struct " + struct_name);
    // A regex that silently matches nothing would pass every member below.
    ASSERT_GE(members.size(), min_members) << "parsed only " << members.size() << " member(s) of " << struct_name
                                           << " from " << header_path.string() << " - the parse broke, not the GUI";

    std::vector<std::string> missing;
    for (const auto &member : members) {
        if (exempt.contains(member)) { continue; }
        if (gui_text->find(gui_prefix + member) == std::string::npos) { missing.push_back(member); }
    }
    std::vector<std::string> stale;
    for (const auto &[name, reason] : exempt) {
        if (std::find(members.begin(), members.end(), name) == members.end()) {
            stale.push_back(name + " (" + reason + ")");
        }
    }

    EXPECT_TRUE(missing.empty()) << gui_path.string() << " does not read/write the following " << struct_name
                                 << " member(s) - add a control, or an exemption with its reason in this test:"
                                 << joinViolations(missing);
    EXPECT_TRUE(stale.empty()) << "exempted member(s) no longer in " << struct_name
                               << " - delete the exemption:" << joinViolations(stale);
}

}// namespace

// Every tunable scene var needs a GUI control; the member list is the header's, so a new member is checked on arrival.
TEST(BuildIntegrity, EveryTunableGuiSceneVarHasAControl)
{
    const std::map<std::string, std::string> kExempt{
        { "shadow_resolution_changed", "a latch the resolution combo raises for the renderer, not a tunable" },
        { "model_reload_requested", "a latch the model picker raises, not a tunable" },
        { "model_transform_changed", "a latch the transform controls raise, not a tunable" },
        { "selected_model_index", "the model picker's selection, not a tunable" },
        { "available_shadow_map_resolutions", "the resolution combo's labels, a constant table" },
    };
    expect_every_member_has_a_gui_control("GUISceneSharedVars",
      "Src/GraphicsEngineVulkan/scene/GUISceneSharedVars.ixx",
      "guiSceneSharedVars.",
      20,
      kExempt);
}

// A scene var OxidANT's settings also carry is compared with them; the rest name why not (plan B10).
TEST(BuildIntegrity, EveryGuiSceneVarIsComparedWithOxidantsSettingsOrExempt)
{
    const std::map<std::string, std::string> kExempt{
        { "shadow_resolution_changed", "a latch the resolution combo raises for the renderer, not a setting" },
        { "model_reload_requested", "a latch the model picker raises, not a setting" },
        { "frame_scene_requested", "a latch the Frame the scene button raises, not a setting" },
        { "view_request", "a latch the Camera tab's VIEWS raise, not a setting" },
        { "model_transform_changed", "a latch the transform controls raise, not a setting" },
        { "selected_model_index", "the model picker's selection, not a setting" },
        { "available_shadow_map_resolutions",
          "the combo's labels; the texels are compared through kShadowMapResolutions" },
        { "camera_fov", "the camera, which OxidANT's settings do not carry" },
        { "camera_fly_speed", "the camera; TheFlySpeedTakesOxidantsDefaultAndRange compares it with render_core's" },
        { "model_position",
          "the Model tab's pose, which OxidANT's model_transform turns into a matrix (FrameMath.cpp)" },
        { "model_rotation",
          "the Model tab's pose, which OxidANT's model_transform turns into a matrix (FrameMath.cpp)" },
    };
    expect_every_member_has_a_gui_control("GUISceneSharedVars",
      "Src/GraphicsEngineVulkan/scene/GUISceneSharedVars.ixx",
      "defaults.",
      20,
      kExempt,
      "Test/commit/VulkanEngine/sceneSettingsDriftSuite.cpp");
}

// The renderer's shared vars had no gate; all of them are read or written by the GUI today, and this keeps it so.
TEST(BuildIntegrity, EveryGuiRendererSharedVarHasAControl)
{
    expect_every_member_has_a_gui_control("GUIRendererSharedVars",
      "Src/GraphicsEngineVulkan/renderer/GUIRendererSharedVars.ixx",
      "guiRendererSharedVars.",
      8,
      {});
}

// A setting UserSettings.cpp does not map is lost by "Save as my defaults" and by undo, and nothing else would say so.
TEST(BuildIntegrity, EverySettingIsKeptAndTakenBackOrExempt)
{
    const std::string mapping = "Src/GraphicsEngineVulkan/gui/UserSettings.cpp";
    const std::map<std::string, std::string> kSceneExempt{
        { "model_reload_requested", "a latch the model picker raises, not a setting" },
        { "frame_scene_requested", "a latch the Frame the scene button raises, not a setting" },
        { "view_request", "a latch the Camera tab's VIEWS raise, not a setting" },
        { "selected_model_index", "the model picker's selection; another scene starts the steps over" },
        { "available_shadow_map_resolutions", "the combo's labels" },
        { "camera_fov", "the camera, which a saved view keeps" },
        { "camera_fly_speed", "the camera; a load fits the speed to its scene" },
    };
    expect_every_member_has_a_gui_control("GUISceneSharedVars",
      "Src/GraphicsEngineVulkan/scene/GUISceneSharedVars.ixx",
      "scene.",
      20,
      kSceneExempt,
      mapping);
    const std::map<std::string, std::string> kRendererExempt{
        { "scene_viewport", "where the editor leaves room for the scene, from the docks" },
        { "editor_scale", "the UI's scale, which the editor keeps itself" },
        { "shader_hot_reload_triggered", "a latch of a key, not a setting" },
        { "screenshot_requested", "a latch of a key, not a setting" },
        { "hdr_save_requested", "a latch of a button, not a setting" },
        { "pathTracingRestartRequested", "a latch of a button, not a setting" },
    };
    expect_every_member_has_a_gui_control("GUIRendererSharedVars",
      "Src/GraphicsEngineVulkan/renderer/GUIRendererSharedVars.ixx",
      "renderer.",
      20,
      kRendererExempt,
      mapping);
}

// The renderer reports through RendererFeedback alone; a field the editor never shows is output nobody reads.
TEST(BuildIntegrity, EveryRendererFeedbackFieldReachesTheEditor)
{
    const std::map<std::string, std::string> kExempt{
        { "publishedModelIndex", "applyRendererFeedback moves the editor's selection to it; nothing displays it" },
        { "publishedSun", "applyRendererFeedback writes it into the editor's Sun, which the Sun inspector shows" },
        { "publishedShadowDistance", "applyRendererFeedback writes it into the Sun tab's shadow Distance slider" },
        { "publishedFov", "applyRendererFeedback writes it into the Camera tab's Field of view slider" },
        { "publishedFlySpeed", "applyRendererFeedback writes it into the Camera tab's Fly speed slider" },
        { "publishedView", "applyRendererFeedback writes its lens, sun and mode into the editor's own controls" },
        { "notice", "noticeLine puts it on the status bar, which GUI::renderStatusBar draws" },
        { "noticeKind", "noticeLine colours the status bar's notice by it" },
    };
    expect_every_member_has_a_gui_control("RendererFeedback",
      "Src/GraphicsEngineVulkan/renderer/GUIRendererSharedVars.ixx",
      "rendererFeedback.",
      5,
      kExempt);
}

// The renderer gets the app's settings by const reference; a GUI import or pointer would couple it to the editor again.
TEST(BuildIntegrity, RendererAndItsStagesDoNotReachTheEditor)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";
    const fs::path engine_root = repo_root / "Src" / "GraphicsEngineVulkan";
    ASSERT_TRUE(sourceExists(engine_root)) << "missing " << engine_root.string();

    static const std::regex kGuiImport(R"((^|\n)\s*(export\s+)?import\s+kataglyphis\.vulkan\.gui\s*;)");
    // The settings owner takes them mutably to spend the requests; everywhere else the renderer only reads them.
    const fs::path settings_owner = engine_root / "renderer" / "RenderSettings.ixx";
    const std::array<std::string, 3> kSettingsTypes = {
        "RenderSettings", "GUISceneSharedVars", "GUIRendererSharedVars"
    };

    std::vector<std::string> violations;
    std::size_t scanned = 0;
    std::error_code error;
    for (fs::recursive_directory_iterator it(engine_root, error), end; it != end; it.increment(error)) {
        if (error) { break; }
        const fs::path &path = it->path();
        if (!it->is_regular_file(error)) { continue; }
        if (path.extension() != ".cpp" && path.extension() != ".ixx" && path.extension() != ".hpp") { continue; }
        const std::string relative = fs::relative(path, engine_root).generic_string();
        if (relative.starts_with("gui/") || relative.starts_with("app/")) { continue; }
        const auto contents = readFileText(path);
        if (!contents) { continue; }
        ++scanned;

        if (std::regex_search(*contents, kGuiImport)) { violations.push_back(relative + ": imports the GUI module"); }
        if (contents->find("Frontend::GUI") != std::string::npos) {
            violations.push_back(relative + ": names Frontend::GUI");
        }
        if (path == settings_owner) { continue; }
        for (const std::string &type : kSettingsTypes) {
            const std::regex reference(R"((^|[^\w:])(const\s+)?(?:\w+::)*)" + type + R"(\s*&)");
            for (auto match = std::sregex_iterator(contents->begin(), contents->end(), reference);
              match != std::sregex_iterator();
              ++match) {
                if (!(*match)[2].matched) { violations.push_back(relative + ": takes a mutable " + type + " &"); }
            }
        }
    }

    // A wrong root or extension filter would scan nothing and pass.
    EXPECT_GE(scanned, 50U) << "scanned only " << scanned << " engine source(s) under " << engine_root.string();
    EXPECT_TRUE(violations.empty()) << "only app/ and gui/ may reach the editor, and the renderer reads settings "
                                       "by const reference (RenderSettings, applyRendererFeedback):"
                                    << joinViolations(violations);
}

namespace {

fs::path keyTablePath() { return repoRoot() / "Src" / "shared" / "frontend" / "KeyBindings.ixx"; }

// Every source that reads an input: the camera's keys, the window's callbacks, the frame's input and the editor.
std::vector<fs::path> keyHandlerPaths()
{
    const fs::path frontend = repoRoot() / "Src" / "shared" / "frontend";
    const fs::path engine = repoRoot() / "Src" / "GraphicsEngineVulkan";
    return { frontend / "CameraController.ixx",
        frontend / "WindowInputCallbacks.ixx",
        frontend / "FrameInput.ixx",
        frontend / "CommonGuiPanels.ixx",
        engine / "gui" / "GUI.cpp",
        engine / "gui" / "SceneTools.cpp",
        engine / "window" / "Window.cpp",
        engine / "scene" / "Camera.cpp" };
}

}// namespace

// One table binds the keys: a handler that names a key or button of its own would bypass the CONTROLS list.
TEST(BuildIntegrity, OnlyTheKeyTableNamesABoundKey)
{
    const auto table = readFileText(keyTablePath());
    ASSERT_TRUE(table.has_value()) << "could not read KeyBindings.ixx";
    // ImGui's widgets click with its left button, so only its other buttons are a binding's.
    static const std::regex kBound(
      R"(GLFW_(?:KEY|MOUSE_BUTTON)_\w+|ImGuiKey_(?:F\d+|Escape|[A-Z])\b|ImGuiMouseButton_(?!Left\b)\w+)");
    std::vector<std::string> violations;
    for (const fs::path &handler : keyHandlerPaths()) {
        const auto text = readFileText(handler);
        ASSERT_TRUE(text.has_value()) << "could not read " << handler.string();
        for (auto it = std::sregex_iterator(text->begin(), text->end(), kBound); it != std::sregex_iterator(); ++it) {
            violations.push_back(handler.filename().string() + ": " + it->str());
        }
    }
    EXPECT_TRUE(violations.empty()) << "name the Control in KeyBindings.ixx instead:" << joinViolations(violations);
    // A wrong pattern would find nothing anywhere and pass.
    EXPECT_TRUE(std::regex_search(*table, kBound)) << "KeyBindings.ixx names no GLFW key - the scan broke";
    // It catches ImGui's names for the table's inputs and leaves the widgets' Enter and left button.
    EXPECT_TRUE(std::regex_match(std::string("ImGuiKey_W"), kBound));
    EXPECT_TRUE(std::regex_match(std::string("ImGuiKey_F12"), kBound));
    EXPECT_TRUE(std::regex_match(std::string("ImGuiKey_Escape"), kBound));
    EXPECT_TRUE(std::regex_match(std::string("ImGuiMouseButton_Right"), kBound));
    EXPECT_FALSE(std::regex_search(std::string("ImGuiKey_Enter"), kBound));
    EXPECT_FALSE(std::regex_search(std::string("ImGuiMouseButton_Left"), kBound));
}

// A control no handler reads would show in the CONTROLS list and do nothing.
TEST(BuildIntegrity, EveryControlInTheKeyTableHasAHandler)
{
    const auto table = readFileText(keyTablePath());
    ASSERT_TRUE(table.has_value()) << "could not read KeyBindings.ixx";
    std::smatch body;
    ASSERT_TRUE(std::regex_search(*table, body, std::regex(R"(enum class Control\b[^{]*\{([^}]*)\})")))
      << "KeyBindings.ixx declares no enum class Control";
    std::string handlers;
    for (const fs::path &handler : keyHandlerPaths()) {
        const auto text = readFileText(handler);
        ASSERT_TRUE(text.has_value()) << "could not read " << handler.string();
        handlers += *text;
    }
    const std::string enumerators = std::regex_replace(body[1].str(), std::regex(R"(//[^\n]*)"), "");
    static const std::regex kEnumerator(R"(\b[A-Z]\w*\b)");
    std::size_t controls = 0;
    std::vector<std::string> unread;
    for (auto it = std::sregex_iterator(enumerators.begin(), enumerators.end(), kEnumerator);
      it != std::sregex_iterator();
      ++it) {
        ++controls;
        if (!std::regex_search(handlers, std::regex("Control::" + it->str() + R"(\b)"))) {
            unread.push_back(it->str());
        }
    }
    EXPECT_EQ(controls, Kataglyphis::Frontend::kControlCount) << "the scan read a different enum than the table's";
    EXPECT_TRUE(unread.empty()) << "no handler reads these controls:" << joinViolations(unread);
}

// Compare-RendererTimings lines the passes up by name and nesting; both GUIs smooth over one window of frames.
TEST(BuildIntegrity, GpuTimingMatchesTheRustRenderersTaxonomy)
{
    namespace FrontendShared = Kataglyphis::VulkanRendererInternals::FrontendShared;
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";
    const fs::path rust_path =
      repo_root / "third_party" / "OxidANT" / "crates" / "webgpu_renderer" / "src" / "render" / "gpu_timing.rs";
    if (!sourceExists(rust_path)) { GTEST_SKIP() << "the OxidANT submodule is not checked out here"; }
    const auto rust = readFileText(rust_path);
    ASSERT_TRUE(rust.has_value()) << "could not read " << rust_path.string();

    std::smatch name_fn;
    ASSERT_TRUE(std::regex_search(*rust, name_fn, std::regex(R"(fn name\(self\)[^{]*\{\s*match self \{([^}]*)\})")))
      << rust_path.string() << " has no TimedPass::name() match";
    std::set<std::string> rust_names;
    const std::string arms = name_fn[1].str();
    static const std::regex kArm(R"re(=>\s*"([A-Za-z]+)")re");
    for (std::sregex_iterator it(arms.begin(), arms.end(), kArm), end; it != end; ++it) {
        rust_names.insert((*it)[1].str());
    }
    ASSERT_GE(rust_names.size(), 10U) << "parsed only " << rust_names.size() << " Rust pass names - the scan broke";

    // The C++ renderer's own scopes; other passes carry Rust's name for the same work. Rust poses in vertex shaders.
    static const std::set<std::string> kCppOnly = { "Post", "CloudUpsample", "Pose" };
    for (const char *name : FrontendShared::GPU_TIMED_PASS_EXPORT_NAMES) {
        if (kCppOnly.contains(name)) {
            EXPECT_FALSE(rust_names.contains(name)) << name << " is a Rust pass too: drop it from kCppOnly";
        } else {
            EXPECT_TRUE(rust_names.contains(name)) << "C++ times " << name << ", which no Rust TimedPass is named";
        }
    }
    for (const char *shared : { "Forward", "GBuffer", "DeferredLighting", "RayTrace", "PathTrace" }) {
        EXPECT_NE(std::ranges::find_if(FrontendShared::GPU_TIMED_PASS_EXPORT_NAMES,
                    [shared](const char *name) { return std::string_view(name) == shared; }),
          FrontendShared::GPU_TIMED_PASS_EXPORT_NAMES.end())
          << "the C++ renderer no longer times " << shared << " inside Main";
    }

    // A frame sums its top-level passes, so a shared scope must nest in the same parent in both renderers.
    std::smatch nested_fn;
    ASSERT_TRUE(
      std::regex_search(*rust, nested_fn, std::regex(R"(fn nested_in\(self\)[^{]*\{\s*match self \{([^}]*)\})")))
      << rust_path.string() << " has no TimedPass::nested_in() match";
    std::map<std::string, std::string> rust_parents;
    const std::string nested_arms = nested_fn[1].str();
    static const std::regex kNestedArm(R"re(((?:\|?\s*TimedPass::\w+\s*)+)=>\s*Some\(TimedPass::(\w+)\))re");
    static const std::regex kVariant(R"re(TimedPass::(\w+))re");
    for (std::sregex_iterator arm(nested_arms.begin(), nested_arms.end(), kNestedArm), end; arm != end; ++arm) {
        const std::string children = (*arm)[1].str();
        for (std::sregex_iterator child(children.begin(), children.end(), kVariant); child != end; ++child) {
            rust_parents[(*child)[1].str()] = (*arm)[2].str();
        }
    }
    ASSERT_FALSE(rust_parents.empty()) << rust_path.string() << " nests no pass - the scan broke";
    for (std::size_t pass = 0; pass < FrontendShared::GPU_TIMED_PASS_EXPORT_NAMES.size(); ++pass) {
        const std::string name = FrontendShared::GPU_TIMED_PASS_EXPORT_NAMES[pass];
        if (kCppOnly.contains(name)) { continue; }
        const FrontendShared::GpuTimedPass parent = FrontendShared::GPU_TIMED_PASS_PARENTS[pass];
        const std::string cpp_parent =
          parent == FrontendShared::GpuTimedPass::Count
            ? std::string()
            : FrontendShared::GPU_TIMED_PASS_EXPORT_NAMES[static_cast<std::size_t>(parent)];
        const auto found = rust_parents.find(name);
        EXPECT_EQ(found == rust_parents.end() ? std::string() : found->second, cpp_parent)
          << name << " nests in another parent in the Rust renderer";
    }

    std::smatch window;
    ASSERT_TRUE(std::regex_search(*rust, window, std::regex(R"(const AVERAGE_WINDOW: usize = (\d+);)")))
      << rust_path.string() << " has no AVERAGE_WINDOW";
    EXPECT_EQ(std::to_string(FrontendShared::GPU_PASS_AVERAGE_WINDOW), window[1].str())
      << "the C++ GUI averages its pass times over another window than the Rust renderer's";
}

// The post settings take the Rust renderer's defaults and its Renderer tab's ranges; a change there must reach here.
TEST(BuildIntegrity, PostSettingsTakeTheRustRenderersDefaultsAndRanges)
{
    namespace FrontendShared = Kataglyphis::VulkanRendererInternals::FrontendShared;
    const fs::path renderer = repoRoot() / "third_party" / "OxidANT" / "crates" / "webgpu_renderer" / "src";
    if (!sourceExists(renderer)) { GTEST_SKIP() << "the OxidANT submodule is not checked out here"; }
    const fs::path core = repoRoot() / "third_party" / "OxidANT" / "crates" / "render_core" / "src";
    const auto picture = readFileText(core / "picture_settings.rs");
    const auto preferences = readFileText(core / "preferences.rs");
    const auto inspector = readFileText(renderer / "ui" / "editor" / "inspector" / "renderer.rs");
    ASSERT_TRUE(picture && preferences && inspector) << "could not read OxidANT's settings and editor sources";

    // `field: value,` in the type's default(), the first rows after its impl.
    const auto rust_default = [](const std::string &source, const std::string &type, const std::string &field) {
        std::smatch match;
        const std::string text = source.substr(std::min(source.find("impl Default for " + type), source.size()));
        const std::regex row("\\n\\s*" + field + R"(:\s*([\w.]+),)");
        return std::regex_search(text, match, row) ? match[1].str() : std::string{};
    };
    // The range constant that `FillSlider::new(&mut settings.field, RANGE)` names in the Renderer tab.
    const auto rust_range = [&](const std::string &field) -> std::pair<double, double> {
        std::smatch name;
        std::smatch match;
        const std::regex slider("settings\\." + field + R"(,\s*(\w+_RANGE)\))");
        if (!std::regex_search(*inspector, name, slider)) { return { 0.0, -1.0 }; }
        const std::regex range(name[1].str() + R"(: RangeInclusive<f32> = (-?[\d.]+)\.\.=(-?[\d.]+);)");
        if (!std::regex_search(*picture, match, range)) { return { 0.0, -1.0 }; }
        return { std::stod(match[1].str()), std::stod(match[2].str()) };
    };

    const FrontendShared::GUIRendererSharedVars defaults{};
    EXPECT_EQ(rust_default(*picture, "PictureSettings", "auto_exposure"), defaults.auto_exposure ? "true" : "false");
    EXPECT_EQ(rust_default(*preferences, "DrawSettings", "temporal"), defaults.temporal_aa ? "true" : "false");
    // Compared as floats: the Rust literal is an f32, the C++ constant a float.
    const std::vector<std::tuple<std::string, float, float, float>> floats = {
        { "exposure_ev", defaults.exposure_ev, FrontendShared::kMinExposureEv, FrontendShared::kMaxExposureEv },
        { "auto_exposure_speed",
          defaults.auto_exposure_speed,
          FrontendShared::kMinAutoExposureSpeed,
          FrontendShared::kMaxAutoExposureSpeed },
        { "bloom_strength", defaults.bloom_strength, 0.0F, FrontendShared::kMaxBloomStrength },
        { "color_table_strength", defaults.color_table_strength, 0.0F, FrontendShared::kMaxColorTableStrength },
        { "ssao_strength", defaults.ssao_strength, 0.0F, FrontendShared::kMaxSsaoStrength },
        { "ssao_radius", defaults.ssao_radius, FrontendShared::kMinSsaoRadius, FrontendShared::kMaxSsaoRadius },
    };
    for (const auto &[field, value, lowest, highest] : floats) {
        const std::string rust = rust_default(*picture, "PictureSettings", field);
        ASSERT_FALSE(rust.empty()) << "PictureSettings::default() sets no " << field << " - the scan broke";
        EXPECT_FLOAT_EQ(std::stof(rust), value) << field << "'s default";
        const auto [rust_lowest, rust_highest] = rust_range(field);
        ASSERT_LE(rust_lowest, rust_highest) << "the Renderer tab has no " << field << " slider - the scan broke";
        EXPECT_FLOAT_EQ(static_cast<float>(rust_lowest), lowest) << field << "'s lowest value";
        EXPECT_FLOAT_EQ(static_cast<float>(rust_highest), highest) << field << "'s highest value";
    }

    // NaN and the infinities fall back to the default, the rest clamps into the range.
    EXPECT_EQ(FrontendShared::sanitizePostSetting(std::nanf(""), -4.0F, 4.0F, 0.5F), 0.5F);
    EXPECT_EQ(FrontendShared::sanitizePostSetting(-std::numeric_limits<float>::infinity(), -4.0F, 4.0F, 0.5F), 0.5F);
    EXPECT_EQ(FrontendShared::sanitizePostSetting(9.0F, -4.0F, 4.0F, 0.5F), 4.0F);
    EXPECT_EQ(FrontendShared::sanitizePostSetting(-1.5F, -4.0F, 4.0F, 0.5F), -1.5F);
}

// Off as in Rust until asked, and the roughness a frame uses stays in range whatever a file held.
TEST(BuildIntegrity, BentNormalsAndReflectionsAreOffUntilPickedAndSayWhatTheyNeed)
{
    namespace FrontendShared = Kataglyphis::VulkanRendererInternals::FrontendShared;
    FrontendShared::GUIRendererSharedVars vars{};
    EXPECT_FALSE(vars.bent_normals);
    EXPECT_FALSE(vars.reflections);
    EXPECT_EQ(FrontendShared::frameReflectionRoughness(vars), 0.0F);
    vars.reflections = true;
    EXPECT_EQ(FrontendShared::frameReflectionRoughness(vars), FrontendShared::kDefaultReflectionRoughness);
    for (const auto &[asked, used] : std::vector<std::pair<float, float>>{
           { std::nanf(""), 0.0F }, { -1.0F, 0.0F }, { 7.0F, 1.0F }, { 0.25F, 0.25F } }) {
        vars.reflection_roughness = asked;
        EXPECT_EQ(FrontendShared::frameReflectionRoughness(vars), used) << asked;
    }

    const auto gui = readFileText(repoRoot() / "Src" / "GraphicsEngineVulkan" / "gui" / "GUI.cpp");
    ASSERT_TRUE(gui.has_value()) << "could not read GUI.cpp";
    const auto block_before = [&gui](const char *row) {
        const std::size_t at = gui->find(row);
        const std::size_t block = gui->rfind("studioBeginDisabled(", at);
        return at == std::string::npos || block == std::string::npos ? std::string() : gui->substr(block, at - block);
    };
    EXPECT_TRUE(block_before("##bent_normals")
        .starts_with("studioBeginDisabled(traced_ao || !rendererFeedback.offersBentNormals);"));
    const std::string mirrors = block_before("##reflections");
    EXPECT_NE(mirrors.find("offersReflections"), std::string::npos) << "a device without them shows a live row";
    EXPECT_NE(mirrors.find("RasterizationMode::Deferred"), std::string::npos);
    EXPECT_TRUE(
      block_before("##reflection_roughness").starts_with("studioBeginDisabled(!guiRendererSharedVars.reflections);"));
}

// Rays replace the maps and SSAO only where they can run and only when asked; the editor says why not elsewhere.
TEST(BuildIntegrity, TracedShadowsAndAoAreOffUntilPickedAndSayWhatTheyNeed)
{
    namespace FrontendShared = Kataglyphis::VulkanRendererInternals::FrontendShared;
    using FrontendShared::RasterizationMode;
    FrontendShared::GUIRendererSharedVars vars{};
    EXPECT_FALSE(vars.traced_shadows);
    EXPECT_FALSE(vars.traced_ao);
    EXPECT_EQ(FrontendShared::frameTracedRays(vars), 1U);
    vars.traced_rays_per_pixel = -3;
    EXPECT_EQ(FrontendShared::frameTracedRays(vars), 1U);
    vars.traced_rays_per_pixel = 1000;
    EXPECT_EQ(FrontendShared::frameTracedRays(vars), static_cast<unsigned>(FrontendShared::kMaxTracedRaysPerPixel));

    EXPECT_EQ(FrontendShared::tracedOcclusionHint(true, 0, RasterizationMode::Deferred), nullptr);
    const auto hint = [](bool rays, int mode, RasterizationMode path) {
        const char *text = FrontendShared::tracedOcclusionHint(rays, mode, path);
        return std::string(text != nullptr ? text : "");
    };
    EXPECT_NE(hint(false, 0, RasterizationMode::Deferred).find("hardware ray tracing"), std::string::npos);
    EXPECT_NE(hint(true, 0, RasterizationMode::Forward).find("deferred"), std::string::npos);
    EXPECT_NE(hint(true, 2, RasterizationMode::Deferred).find("path tracing"), std::string::npos);

    const auto gui = readFileText(repoRoot() / "Src" / "GraphicsEngineVulkan" / "gui" / "GUI.cpp");
    ASSERT_TRUE(gui.has_value()) << "could not read GUI.cpp";
    // Each pick stands between a disabled block that asks for the reason and its end.
    for (const char *pick : { "##shadow_source", "##occlusion_source" }) {
        const std::size_t row = gui->find(pick);
        ASSERT_NE(row, std::string::npos) << "the editor has no " << pick;
        const std::size_t block = gui->rfind("studioBeginDisabled(", row);
        ASSERT_NE(block, std::string::npos);
        EXPECT_EQ(gui->compare(block, 40, "studioBeginDisabled(no_rays != nullptr);"), 0) << pick << " is never greyed";
    }
}

// The tonemapper pick is OxidANT's: its names in the editor's order, tonemappers.slang's indices and its defaults.
TEST(BuildIntegrity, TonemappersTakeOxidantsNamesIndicesAndDefaults)
{
    namespace FrontendShared = Kataglyphis::VulkanRendererInternals::FrontendShared;
    const fs::path core = repoRoot() / "third_party" / "OxidANT" / "crates" / "render_core" / "src";
    if (!sourceExists(core)) { GTEST_SKIP() << "the OxidANT submodule is not checked out here"; }
    const auto tonemap = readFileText(core / "picture_settings.rs");
    const auto slang = readFileText(sharedSlangRoot() / "common" / "tonemappers.slang");
    ASSERT_TRUE(tonemap && slang) << "could not read OxidANT's tonemap sources";

    std::smatch match;
    ASSERT_TRUE(std::regex_search(*tonemap, match, std::regex(R"(pub const ALL: \[Self; \d+\] = \[([^\]]*)\];)")))
      << "picture_settings.rs has no Tonemapper::ALL - the scan broke";
    const std::string all = match[1].str();
    std::vector<std::string> order;
    static const std::regex kVariant(R"(Self::(\w+))");
    for (std::sregex_iterator it(all.begin(), all.end(), kVariant), end; it != end; ++it) {
        order.push_back((*it)[1].str());
    }
    ASSERT_EQ(order.size(), FrontendShared::TONEMAPPER_LABELS.size()) << "the two editors list other tonemappers";
    const std::array<const char *, 3> slang_names = { "ACES", "PBR_NEUTRAL", "AGX" };
    for (std::size_t i = 0; i < order.size(); ++i) {
        EXPECT_TRUE(std::regex_search(
          *tonemap, std::regex("Self::" + order[i] + " => \"" + FrontendShared::TONEMAPPER_LABELS[i] + "\"")))
          << "the Rust editor does not call Tonemapper::" << order[i] << " \"" << FrontendShared::TONEMAPPER_LABELS[i]
          << '"';
        EXPECT_TRUE(std::regex_search(*tonemap, std::regex("Self::" + order[i] + " => " + std::to_string(i) + ",")))
          << "Tonemapper::" << order[i] << " carries another shader index than its place " << i;
        EXPECT_NE(
          slang->find(std::string("static const uint TONEMAPPER_") + slang_names[i] + " = " + std::to_string(i) + "u;"),
          std::string::npos)
          << "tonemappers.slang's TONEMAPPER_" << slang_names[i] << " is not " << i;
    }
    EXPECT_EQ(static_cast<int>(FrontendShared::Tonemapper::PbrNeutral), 1);
    EXPECT_EQ(static_cast<int>(FrontendShared::Tonemapper::Agx), 2);

    const std::size_t default_impl = tonemap->find("impl Default for PictureSettings");
    ASSERT_NE(default_impl, std::string::npos) << "picture_settings.rs has no default for PictureSettings";
    const std::string defaults_text = tonemap->substr(default_impl);
    const FrontendShared::GUIRendererSharedVars defaults{};
    EXPECT_EQ(defaults.tonemapper, FrontendShared::Tonemapper::Aces);
    EXPECT_NE(defaults_text.find("tonemapper: Tonemapper::Aces,"), std::string::npos) << "Rust's default is not ACES";
    ASSERT_TRUE(std::regex_search(defaults_text, match, std::regex(R"(\n\s*dither:\s*(\w+),)")))
      << "PictureSettings::default() sets no dither - the scan broke";
    EXPECT_EQ(match[1].str(), defaults.dither ? "true" : "false") << "the dither's default";
}

// The path tracer takes the Rust tracer's dispatch budget, its editor's defaults and furnace, and its PATH TRACING rows.
TEST(BuildIntegrity, PathTracingTakesTheRustTracersPlanDefaultsAndRows)
{
    const fs::path renderer = repoRoot() / "third_party" / "OxidANT" / "crates" / "webgpu_renderer" / "src";
    if (!sourceExists(renderer)) { GTEST_SKIP() << "the OxidANT submodule is not checked out here"; }
    const fs::path modes = renderer / "render" / "tracer" / "modes";
    const auto dispatch = readFileText(modes / "dispatch.rs");
    const auto settings =
      readFileText(repoRoot() / "third_party" / "OxidANT" / "crates" / "render_core" / "src" / "trace_settings.rs");
    const auto inspector = readFileText(renderer / "ui" / "editor" / "inspector" / "renderer.rs");
    const fs::path gui_path = repoRoot() / "Src" / "GraphicsEngineVulkan" / "gui" / "GUI.cpp";
    const auto gui = readFileText(gui_path);
    ASSERT_TRUE(dispatch && settings && inspector) << "could not read OxidANT's tracer and editor sources";
    ASSERT_TRUE(gui.has_value()) << "could not open " << gui_path.string();

    std::smatch match;
    ASSERT_TRUE(std::regex_search(*dispatch, match, std::regex(R"(pub const TILE_SIZE: u32 = (\d+);)")))
      << "dispatch.rs has no TILE_SIZE - the scan broke";
    EXPECT_EQ(match[1].str(), std::to_string(Kataglyphis::kPathTracingTileSize)) << "the tile side";
    ASSERT_TRUE(std::regex_search(*dispatch, match, std::regex(R"(pub const DISPATCH_SEGMENTS: u64 = 1 << (\d+);)")))
      << "dispatch.rs has no DISPATCH_SEGMENTS - the scan broke";
    EXPECT_EQ(uint64_t{ 1 } << std::stoul(match[1].str()), Kataglyphis::kPathTracingDispatchSegments)
      << "the segment budget of one dispatch";

    // The ranges in settings.rs against the C++ sliders, the defaults against GUIRendererSharedVars'.
    const std::size_t trace_impl = settings->find("impl Default for TraceSettings");
    ASSERT_NE(trace_impl, std::string::npos) << "trace_settings.rs no longer implements Default for TraceSettings";
    const std::string trace_defaults = settings->substr(trace_impl);
    const Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars defaults{};
    const std::vector<std::tuple<std::string, std::string, std::string, int>> quality = {
        { "SAMPLES_PER_PIXEL", "samples_per_pixel", "pathTracingSamplesPerPixel", defaults.pathTracingSamplesPerPixel },
        { "MAX_BOUNCES", "max_bounces", "pathTracingMaxBounces", defaults.pathTracingMaxBounces },
    };
    for (const auto &[range, field, member, cpp_default] : quality) {
        ASSERT_TRUE(
          std::regex_search(*settings, match, std::regex(range + R"(: RangeInclusive<u32> = (\d+)\.\.=(\d+);)")))
          << "trace_settings.rs has no " << range << " - the scan broke";
        const std::string rust_range = match[1].str() + ", " + match[2].str();
        EXPECT_TRUE(
          std::regex_search(*gui, std::regex("&guiRendererSharedVars\\." + member + ",\\s*" + rust_range + "\\)")))
          << "the editor's " << member << " slider does not span the Rust range " << rust_range;
        ASSERT_TRUE(std::regex_search(trace_defaults, match, std::regex("\\n\\s*" + field + R"(:\s*(\d+),)")))
          << "TraceSettings::default() sets no " << field << " - the scan broke";
        EXPECT_EQ(match[1].str(), std::to_string(cpp_default)) << field << "'s default";
    }

    // Both kernels seed a sample by its index in the mean, past the stream a moved view gives the denoiser.
    const auto traced = readFileText(repoRoot() / "third_party" / "OxidANT" / "shaders" / "tracer" / "traced.slang");
    const auto kernel = readFileText(repoRoot() / "Resources" / "ShadersSlang" / "path_tracing" / "path_tracing.slang");
    ASSERT_TRUE(traced && kernel) << "could not read traced.slang or path_tracing.slang";
    for (const char *line :
      { "uint stream = max(traceFrame.size.w, 1u) - 1u + traceTile.samples.z;", "path_rng_seed(index, stream + i)" }) {
        EXPECT_NE(traced->find(line), std::string::npos)
          << "traced.slang no longer seeds each sample from its index in the mean: no `" << line << "`";
    }
    for (const char *line : { "uint stream = max(pc_ray.denoise, 1u) - 1u + pc_ray.accumulated;",
           "path_rng_seed(pixelIndex, stream + sampleIdx)" }) {
        EXPECT_NE(kernel->find(line), std::string::npos)
          << "path_tracing.slang no longer seeds each sample from its index in the mean: no `" << line << "`";
    }

    const std::size_t furnace_impl = settings->find("impl Default for FurnaceSettings");
    ASSERT_NE(furnace_impl, std::string::npos) << "trace_settings.rs no longer implements Default for FurnaceSettings";
    const std::string furnace_text = settings->substr(furnace_impl);
    const Kataglyphis::VulkanRendererInternals::PathTracingFurnace furnace{};
    for (const auto &[field, value] : { std::pair{ "radiance", furnace.radiance },
           std::pair{ "metallic", furnace.metallic },
           std::pair{ "roughness", furnace.roughness } }) {
        ASSERT_TRUE(
          std::regex_search(furnace_text, match, std::regex(std::string(R"(\n\s*)") + field + R"(:\s*([\d.]+),)")))
          << "FurnaceSettings::default() sets no " << field << " - the scan broke";
        EXPECT_FLOAT_EQ(std::stof(match[1].str()), value) << "the White furnace's " << field;
    }
    EXPECT_FALSE(defaults.pathTracingFurnace) << "TraceSettings::default() starts without the furnace";

    // Every row of Rust's path_tracing() and its lens(), its label and its hover text, and the restart button.
    const std::size_t section = inspector->find("fn path_tracing(");
    ASSERT_NE(section, std::string::npos) << "renderer.rs has no path_tracing() section - the scan broke";
    const std::string rows = inspector->substr(section, inspector->find("\nfn save_hdr(", section) - section);
    const std::regex row(R"re(property_row\(\s*ui,\s*"([^"]+)",\s*Some\(\s*"([^"]+)",?\s*\))re");
    const auto literal = [](const std::string &text) {
        return std::regex_replace(text, std::regex(R"([.^$|()\[\]{}*+?\\])"), R"(\$&)");
    };
    std::size_t rows_found = 0;
    for (auto it = std::sregex_iterator(rows.begin(), rows.end(), row); it != std::sregex_iterator(); ++it) {
        ++rows_found;
        const std::string label = (*it)[1].str();
        const std::regex cpp_row(
          "studioPropertyLabel\\(\\s*\"" + literal(label) + "\",\\s*\"" + literal((*it)[2].str()) + "\"\\)");
        EXPECT_TRUE(std::regex_search(*gui, cpp_row)) << "the editor's PATH TRACING has no '" << label
                                                      << "' row with the Rust hover text '" << (*it)[2].str() << "'";
    }
    EXPECT_EQ(rows_found, 11U)
      << "renderer.rs's path_tracing() changed its rows - the scan or this list needs updating";
    ASSERT_TRUE(
      std::regex_search(*settings, match, std::regex(R"(CLAMP_SAMPLE: RangeInclusive<f32> = ([\d.]+)\.\.=([\d.]+);)")))
      << "trace_settings.rs has no CLAMP_SAMPLE - the scan broke";
    EXPECT_NE(
      gui->find("&guiRendererSharedVars.pathTracingClampSample, " + match[1].str() + "F, " + match[2].str() + "F"),
      std::string::npos)
      << "the editor's Firefly clamp does not span the Rust range";
    for (const auto &[constant, member] : { std::pair{ "LENS_RADIUS", "pathTracingLensRadius" },
           std::pair{ "FOCUS_DISTANCE", "pathTracingFocusDistance" } }) {
        const std::regex range(std::string(constant) + R"(: RangeInclusive<f32> = ([\d.]+)\.\.=([\d.]+);)");
        ASSERT_TRUE(std::regex_search(*settings, match, range)) << "trace_settings.rs has no " << constant;
        EXPECT_NE(gui->find("&guiRendererSharedVars." + std::string(member) + ", " + match[1].str() + "F, "
                            + match[2].str() + "F"),
          std::string::npos)
          << "the editor's slider for " << member << " does not span the Rust range";
    }
    EXPECT_FLOAT_EQ(defaults.pathTracingLensRadius, 0.0F);
    ASSERT_TRUE(std::regex_search(*settings, match, std::regex(R"(focus_distance: ([\d.]+),)")));
    EXPECT_FLOAT_EQ(defaults.pathTracingFocusDistance, std::stof(match[1].str()));
    ASSERT_TRUE(std::regex_search(rows, match, std::regex(R"(target_samples,\s*(\d+)\.\.=(\d+),?\s*\))")))
      << "the Rust Stop at row moved";
    EXPECT_NE(gui->find("&guiRendererSharedVars.pathTracingTargetSamples, " + match[1].str() + ", " + match[2].str()),
      std::string::npos)
      << "the editor's Stop at does not span the Rust range";
    EXPECT_EQ(defaults.pathTracingTargetSamples, 0);
    EXPECT_FLOAT_EQ(defaults.pathTracingClampSample, 0.0F);
    EXPECT_FALSE(defaults.pathTracingDenoise) << "TraceSettings::default() starts without the denoiser";
    ASSERT_TRUE(std::regex_search(
      *settings, match, std::regex(R"(impl Default for TraceSettings[\s\S]*?\n\s*sample_sky: (true|false),)")))
      << "TraceSettings::default() sets no sample_sky - the scan broke";
    EXPECT_EQ(defaults.pathTracingSampleSky, match[1].str() == "true") << "the Sample the sky switch's start";
    ASSERT_TRUE(std::regex_search(
      *settings, match, std::regex(R"(impl Default for TraceSettings[\s\S]*?\n\s*sample_emitters: (true|false),)")))
      << "TraceSettings::default() sets no sample_emitters - the scan broke";
    EXPECT_EQ(defaults.pathTracingSampleEmitters, match[1].str() == "true") << "the glowing surfaces' switch's start";
    EXPECT_NE(inspector->find("Button::new(\"Save as .hdr\")"), std::string::npos) << "the Rust save button moved";
    EXPECT_NE(gui->find("ImGui::Button(\"Save as .hdr\""), std::string::npos) << "the editor cannot save an .hdr file";
    ASSERT_NE(rows.find("Button::new(\"Restart accumulation\")"), std::string::npos) << "the Rust restart button moved";
    EXPECT_NE(gui->find("ImGui::Button(\"Restart accumulation\""), std::string::npos)
      << "the editor has no Restart accumulation button";
    // The labels alone could front other settings: the toggle must set the furnace, the button the one-shot restart.
    EXPECT_TRUE(std::regex_search(*gui,
      std::regex(
        R"re("White furnace",[^;]*\);\s*studioToggle\("[^"]*",\s*&guiRendererSharedVars\.pathTracingFurnace\);)re")))
      << "the editor's White furnace row does not toggle pathTracingFurnace";
    EXPECT_TRUE(std::regex_search(*gui,
      std::regex(
        R"re(ImGui::Button\("Restart accumulation"[^{]*\{\s*guiRendererSharedVars\.pathTracingRestartRequested = true;)re")))
      << "the editor's Restart accumulation button does not request pathTracingRestartRequested";
}

// Rust's Occlusion row and its text both ways; its GPU culling row picks between two ways Rust has and C++ has not.
TEST(BuildIntegrity, TheOcclusionRowAndTextsAreTheRustEditors)
{
    const fs::path editor =
      repoRoot() / "third_party" / "OxidANT" / "crates" / "webgpu_renderer" / "src" / "ui" / "editor";
    if (!sourceExists(editor)) { GTEST_SKIP() << "the OxidANT submodule is not checked out here"; }
    const auto inspector = readFileText(editor / "inspector" / "renderer.rs");
    const auto gui = readFileText(repoRoot() / "Src" / "GraphicsEngineVulkan" / "gui" / "GUI.cpp");
    ASSERT_TRUE(inspector && gui) << "could not read the editors' sources";
    const std::size_t start = inspector->find("fn culling(");
    ASSERT_NE(start, std::string::npos) << "renderer.rs has no culling() section - the scan broke";
    const std::string rows = inspector->substr(start, inspector->find("\n}", start) - start);

    std::smatch match;
    ASSERT_TRUE(std::regex_search(rows,
      match,
      std::regex(
        R"re(section_header\(ui,\s*"(OCCLUSION[^"]*)"[\s\S]*?property_row\(\s*ui,\s*"([^"]+)",\s*Some\("([^"]+)"\))re")))
      << "culling() lost its occlusion row - the scan broke";
    EXPECT_NE(gui->find("sectionHeader(\"" + match[1].str() + "\")"), std::string::npos);
    EXPECT_TRUE(std::regex_search(*gui,
      std::regex("studioPropertyLabel\\(\\s*\"" + match[2].str() + "\",\\s*\"" + match[3].str()
                 + "\"\\);\\s*studioToggle\\(\"[^\"]*\",\\s*&guiRendererSharedVars\\.occlusion_culling_enabled\\)")))
      << "the Renderer tab has no '" << match[2].str() << "' row with Rust's hover text and the culling switch";

    ASSERT_TRUE(std::regex_search(rows, match, std::regex(R"re(format!\(\s*"([^"]+)"\))re")));
    std::string counted = match[1].str();
    const std::array<std::pair<std::string, std::string>, 3> values = { {
      { "{drawn}", "3" },
      { "{considered}", "27" },
      { "{culled}", "24" },
    } };
    for (const auto &[name, value] : values) {
        const std::size_t at = counted.find(name);
        ASSERT_NE(at, std::string::npos) << name;
        counted.replace(at, name.size(), value);
    }
    EXPECT_EQ(Kataglyphis::occlusionSummary(true, 3U, 27U), counted);
    ASSERT_TRUE(std::regex_search(rows, match, std::regex(R"re("(Off: [^"]+)")re")));
    EXPECT_EQ(Kataglyphis::occlusionSummary(false, 3U, 27U), match[1].str());
}

// Rust's switch for the levels of detail, at the same place and with the shared texts; both editors start with it off.
TEST(BuildIntegrity, TheLevelsOfDetailSwitchIsTheRustEditors)
{
    const fs::path crates = repoRoot() / "third_party" / "OxidANT" / "crates";
    if (!sourceExists(crates)) { GTEST_SKIP() << "the OxidANT submodule is not checked out here"; }
    const auto inspector =
      readFileText(crates / "webgpu_renderer" / "src" / "ui" / "editor" / "inspector" / "renderer.rs");
    const auto gui = readFileText(repoRoot() / "Src" / "GraphicsEngineVulkan" / "gui" / "GUI.cpp");
    ASSERT_TRUE(inspector && gui) << "could not read the editors' sources";
    EXPECT_TRUE(std::regex_search(*inspector,
      std::regex(R"re(section_header\(ui, lod::LABEL, Some\(&mut settings\.lod_enabled\)\);\s*)re"
                 R"re(muted_wrapped\(ui, lod::HINT\);)re")))
      << "the Rust editor's switch moved - the scan broke";
    EXPECT_TRUE(std::regex_search(*gui,
      std::regex(R"re(sectionHeader\(levels\.label\.c_str\(\), "##lod", &guiRendererSharedVars\.lod_enabled\);\s*)re"
                 R"re(mutedWrappedText\(levels\.hint\.c_str\(\)\);)re")))
      << "the Renderer tab has no switch with the shared title and hint";
    EXPECT_LT(gui->find("sectionHeader(\"OCCLUSION CULLING\")"), gui->find("&guiRendererSharedVars.lod_enabled"));
    EXPECT_FALSE(Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars{}.lod_enabled);
}

// Rust's render_scale() rows, their hover texts, bindings and disabled states, and its two texts with values filled in.
TEST(BuildIntegrity, TheRenderScaleRowsAndTextsAreTheRustEditors)
{
    const fs::path editor =
      repoRoot() / "third_party" / "OxidANT" / "crates" / "webgpu_renderer" / "src" / "ui" / "editor";
    if (!sourceExists(editor)) { GTEST_SKIP() << "the OxidANT submodule is not checked out here"; }
    const auto inspector = readFileText(editor / "inspector" / "renderer.rs");
    const auto chip = readFileText(editor / "chip.rs");
    const auto gui = readFileText(repoRoot() / "Src" / "GraphicsEngineVulkan" / "gui" / "GUI.cpp");
    ASSERT_TRUE(inspector && chip && gui) << "could not read the editors' sources";
    const auto section_of = [](const std::string &text, const std::string &head) {
        const std::size_t start = text.find(head);
        return start == std::string::npos ? std::string{} : text.substr(start, text.find("\n}", start) - start);
    };
    const std::string rows = section_of(*inspector, "fn render_scale(");
    ASSERT_FALSE(rows.empty()) << "renderer.rs has no render_scale() section - the scan broke";

    const std::regex row(R"re(property_row\(\s*ui,\s*"([^"]+)",\s*Some\(\s*"([^"]+)",?\s*\))re");
    const auto literal = [](const std::string &text) {
        return std::regex_replace(text, std::regex(R"([.^$|()\[\]{}*+?\\])"), R"(\$&)");
    };
    std::vector<std::string> labels;
    for (auto it = std::sregex_iterator(rows.begin(), rows.end(), row); it != std::sregex_iterator(); ++it) {
        labels.push_back((*it)[1].str());
        const std::regex cpp_row(
          "studioPropertyLabel\\(\\s*\"" + literal(labels.back()) + "\",\\s*\"" + literal((*it)[2].str()) + "\"\\)");
        EXPECT_TRUE(std::regex_search(*gui, cpp_row)) << "the Renderer tab has no '" << labels.back()
                                                      << "' row with the Rust hover text '" << (*it)[2].str() << "'";
    }
    EXPECT_EQ(labels, (std::vector<std::string>{ "Render scale", "Auto scale", "Target" }))
      << "renderer.rs's render_scale() changed its rows - the scan or this list needs updating";

    // Auto greys the scale out and the target in, in both editors; each row writes its own setting at Rust's format.
    EXPECT_TRUE(std::regex_search(rows, std::regex(R"re(enabled_ui\(ui, !scale\.auto,[^}]*"Render scale")re")));
    EXPECT_TRUE(std::regex_search(rows, std::regex(R"re(enabled_ui\(ui, scale\.auto,[^}]*"Target")re")));
    EXPECT_TRUE(std::regex_search(rows, std::regex(R"re(RENDER_SCALE_RANGE\)\.decimals\(2\))re")));
    EXPECT_TRUE(
      std::regex_search(rows, std::regex(R"re(TARGET_FPS_RANGE\)\s*\.decimals\(0\)\s*\.suffix\(" FPS"\))re")));
    EXPECT_TRUE(std::regex_search(*gui,
      std::regex(
        R"re(studioBeginDisabled\(guiRendererSharedVars\.render_scale_auto\);\s*studioPropertyLabel\("Render scale",\s*"[^"]*"\);\s*studioSlider\("[^"]*",\s*&guiRendererSharedVars\.render_scale,\s*ranges\.minScale,\s*ranges\.maxScale,\s*"%\.2f"\);)re")))
      << "the Render scale row does not slide render_scale over Rust's range, greyed out under Auto";
    EXPECT_TRUE(std::regex_search(*gui,
      std::regex(
        R"re("Auto scale",\s*"[^"]*"\);\s*studioToggle\("[^"]*",\s*&guiRendererSharedVars\.render_scale_auto\);)re")))
      << "the Auto scale row does not toggle render_scale_auto";
    EXPECT_TRUE(std::regex_search(*gui,
      std::regex(
        R"re(studioBeginDisabled\(!guiRendererSharedVars\.render_scale_auto\);\s*studioPropertyLabel\("Target",\s*"[^"]*"\);\s*studioSlider\("[^"]*",\s*&guiRendererSharedVars\.render_scale_target_fps,\s*ranges\.minTargetFps,\s*ranges\.maxTargetFps,\s*"%\.0f FPS"\);)re")))
      << "the Target row does not slide render_scale_target_fps over Rust's range, live only under Auto";

    // Rust's format strings with the C++ helpers' values: a reworded or reordered text fails here.
    const auto filled = [](std::string format, const std::map<std::string, std::string> &values) {
        for (const auto &[name, value] : values) {
            for (std::size_t at = format.find("{" + name + "}"); at != std::string::npos;
              at = format.find("{" + name + "}")) {
                format.replace(at, name.size() + 2U, value);
            }
        }
        return format;
    };
    const std::map<std::string, std::string> values = {
        { "inner_w", "1200" }, { "inner_h", "675" }, { "width", "1600" }, { "height", "900" }, { "percent", "75" }
    };
    Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars scaled{};
    scaled.render_scale = 0.75F;
    const Kataglyphis::VulkanRendererInternals::FrontendShared::GUIRendererSharedVars full{};
    const std::regex format(R"re(format!\(\s*"([^"]+)")re");
    std::smatch match;
    ASSERT_TRUE(std::regex_search(rows, match, format)) << "render_scale() formats no Renders line - the scan broke";
    EXPECT_EQ(filled(match[1].str(), values), Kataglyphis::renderScaleSummary(scaled, 1600, 900));
    const std::string extent_text = section_of(*chip, "fn extent_text(");
    std::vector<std::string> chip_formats;
    for (auto it = std::sregex_iterator(extent_text.begin(), extent_text.end(), format); it != std::sregex_iterator();
      ++it) {
        chip_formats.push_back((*it)[1].str());
    }
    ASSERT_EQ(chip_formats.size(), 2U) << "chip.rs's extent_text() changed its formats - the scan broke";
    EXPECT_EQ(filled(chip_formats[0], values), Kataglyphis::renderScaleChipText(full, 1600, 900));
    EXPECT_EQ(filled(chip_formats[1], values), Kataglyphis::renderScaleChipText(scaled, 1600, 900));
}

// Rust's chip under a load: the load's line on an amber dot, and a sweeping quarter along the foot.
TEST(BuildIntegrity, TheChipsLoadLooksAsTheRustEditors)
{
    const fs::path editor =
      repoRoot() / "third_party" / "OxidANT" / "crates" / "webgpu_renderer" / "src" / "ui" / "editor";
    if (!sourceExists(editor)) { GTEST_SKIP() << "the OxidANT submodule is not checked out here"; }
    const auto chip = readFileText(editor / "chip.rs");
    ASSERT_TRUE(chip) << "could not read chip.rs";
    std::smatch sweep;
    ASSERT_TRUE(std::regex_search(*chip, sweep, std::regex(R"re(const SWEEP_S: f64 = ([0-9.]+);)re")))
      << "chip.rs has no SWEEP_S - the scan broke";
    EXPECT_DOUBLE_EQ(std::stod(sweep[1].str()), Kataglyphis::Frontend::kLoadSweepSeconds);
    for (const char *rule : { "Some(progress) => (progress.text(), pal::WARNING)",
           "((phase * 1.25 - 0.25).max(0.0), (phase * 1.25).min(1.0))",
           "let thickness = 2.0;",
           "pal::with_alpha(pal::ACCENT, 0.2)" }) {
        EXPECT_NE(chip->find(rule), std::string::npos)
          << "chip.rs no longer reads '" << rule << "': bring GUI::renderViewportOverlay and LoadSweep.hpp along";
    }
}

// Rust's QUALITY row before the render scale: Preset with its hover text, the four presets and Custom, never pickable.
TEST(BuildIntegrity, TheQualityRowIsTheRustEditors)
{
    const fs::path inspector =
      repoRoot() / "third_party" / "OxidANT" / "crates" / "webgpu_renderer" / "src" / "ui" / "editor" / "inspector";
    if (!sourceExists(inspector)) { GTEST_SKIP() << "the OxidANT submodule is not checked out here"; }
    const auto rust = readFileText(inspector / "renderer.rs");
    const auto gui = readFileText(repoRoot() / "Src" / "GraphicsEngineVulkan" / "gui" / "GUI.cpp");
    ASSERT_TRUE(rust && gui) << "could not read the editors' sources";
    const std::size_t start = rust->find("fn quality(");
    ASSERT_NE(start, std::string::npos) << "renderer.rs has no quality() section - the scan broke";
    const std::string row = rust->substr(start, rust->find("\n}", start) - start);

    EXPECT_NE(row.find(R"(section_header(ui, "QUALITY", None))"), std::string::npos);
    EXPECT_NE(row.find(R"(&["Custom"])"), std::string::npos);
    EXPECT_NE(row.find("[true, true, true, true, false]"), std::string::npos) << "Rust's Custom became pickable";
    std::smatch hover;
    ASSERT_TRUE(std::regex_search(row, hover, std::regex(R"re("Preset",\s*Some\(\s*"([^"]+)",?\s*\))re")));
    // C++'s High takes one sample too, so there is no 4x MSAA to leave and its text says the rest.
    const std::string msaa = " instead of 4x MSAA";
    std::string cpp_hover = hover[1].str();
    const std::size_t at = cpp_hover.find(msaa);
    ASSERT_NE(at, std::string::npos) << "Rust's hover text changed: '" << cpp_hover << "'";
    cpp_hover.erase(at, msaa.size());

    EXPECT_NE(gui->find(R"(sectionHeader("QUALITY");)"), std::string::npos);
    EXPECT_TRUE(
      std::regex_search(*gui, std::regex(R"re(studioPropertyLabel\(\s*"Preset",\s*")re" + cpp_hover + "\"\\)")))
      << "the Renderer tab has no Preset row with the hover text '" << cpp_hover << "'";
    EXPECT_NE(gui->find(R"(labels.back() = "Custom";)"), std::string::npos);
    EXPECT_NE(gui->find("pickable = { true, true, true, true, false };"), std::string::npos);
    const std::size_t inspector_body = gui->find("void GUI::renderRenderInspector()");
    ASSERT_NE(inspector_body, std::string::npos);
    const std::size_t quality = gui->find("renderQualityRows();", inspector_body);
    EXPECT_LT(quality, gui->find("renderRenderScaleRows();", inspector_body)) << "Rust shows QUALITY first";
    EXPECT_LT(rust->find("quality(ui, cx);"), rust->find("render_scale(ui, cx);"));
}

// Save and Forget my defaults, and the steps back and forth: Rust's labels, hover texts and place in the menus.
TEST(BuildIntegrity, TheMenusKeepTheUsersDefaultsAndUndoAsTheRustEditors)
{
    const fs::path menus =
      repoRoot() / "third_party" / "OxidANT" / "crates" / "webgpu_renderer" / "src" / "ui" / "editor" / "menu_bar.rs";
    if (!sourceExists(menus)) { GTEST_SKIP() << "the OxidANT submodule is not checked out here"; }
    const auto rust = readFileText(menus);
    const auto gui = readFileText(repoRoot() / "Src" / "GraphicsEngineVulkan" / "gui" / "GUI.cpp");
    ASSERT_TRUE(rust && gui) << "could not read the editors' sources";

    // `.button("Save as my defaults")\n .on_hover_text("The next start ...")`
    static const std::regex kEntry(R"re(\.button\("(\w+(?: as)? my defaults)"\)\s*\.on_hover_text\("([^"]+)"\))re");
    std::size_t entries = 0;
    for (auto it = std::sregex_iterator(rust->begin(), rust->end(), kEntry); it != std::sregex_iterator(); ++it) {
        ++entries;
        const std::string row = R"re(ImGui::MenuItem\(")re" + (*it)[1].str()
                                + R"re("\)\) \{[^}]*\}\s*ImGui::SetItemTooltip\(")re" + (*it)[2].str() + R"re("\);)re";
        EXPECT_TRUE(std::regex_search(*gui, std::regex(row)))
          << "the View menu has no '" << (*it)[1].str() << "' with the hover text '" << (*it)[2].str() << "'";
    }
    EXPECT_EQ(entries, 2U) << "menu_bar.rs changed its two entries - the scan or the C++ menu needs updating";
    EXPECT_LT(gui->find(R"(MenuItem("Reset layout"))"), gui->find(R"(MenuItem("Save as my defaults"))"));

    for (const auto &[label, keys] : { std::pair{ "Undo", "Ctrl+Z" }, std::pair{ "Redo", "Ctrl+Y" } }) {
        const std::string row = "\"" + std::string(label) + "\", \"" + keys + "\"";
        EXPECT_NE(rust->find("(" + row), std::string::npos) << "Rust's Edit menu has no " << label;
        EXPECT_NE(gui->find("MenuItem(" + row), std::string::npos) << "the Edit menu has no " << label;
    }
    EXPECT_LT(gui->find(R"(BeginMenu("File"))"), gui->find(R"(BeginMenu("Edit"))"));
    EXPECT_LT(gui->find(R"(BeginMenu("Edit"))"), gui->find(R"(BeginMenu("View"))"));
}

// Rust's forward pass always takes four samples and has no row; C++'s row offers one, its default, and those four.
TEST(BuildIntegrity, TheMsaaRowOffersRustsSampleCountOnTheForwardPathAlone)
{
    using namespace Kataglyphis::VulkanRendererInternals::FrontendShared;
    const fs::path renderer = repoRoot() / "third_party" / "OxidANT" / "crates" / "webgpu_renderer" / "src";
    if (!sourceExists(renderer)) { GTEST_SKIP() << "the OxidANT submodule is not checked out here"; }
    const auto forward = readFileText(renderer / "render" / "forward.rs");
    const auto inspector = readFileText(renderer / "ui" / "editor" / "inspector" / "renderer.rs");
    const auto gui = readFileText(repoRoot() / "Src" / "GraphicsEngineVulkan" / "gui" / "GUI.cpp");
    ASSERT_TRUE(forward && inspector && gui) << "could not read the renderers' sources";
    std::smatch match;
    ASSERT_TRUE(std::regex_search(*forward, match, std::regex(R"(const MSAA_SAMPLE_COUNT: u32 = (\d+);)")));
    EXPECT_EQ(std::stoul(match[1].str()), msaaSamples(MsaaMode::Four));
    EXPECT_EQ(inspector->find(R"("MSAA")"), std::string::npos) << "Rust has an MSAA row now: take its text and place";

    const std::size_t section = gui->find(R"(sectionHeader("ANTI-ALIASING");)");
    ASSERT_NE(section, std::string::npos);
    const std::size_t row = gui->find(R"(studioPropertyLabel("MSAA", )", section);
    ASSERT_NE(row, std::string::npos) << "the ANTI-ALIASING section has no MSAA row";
    EXPECT_LT(row, gui->find(R"("Temporal AA")", section)) << "Rust's rows follow, in Rust's order";
    EXPECT_NE(gui->substr(section, row - section)
                .find("studioBeginDisabled(mode != 0 || guiRendererSharedVars.rasterizationMode == "
                      "RasterizationMode::Deferred);"),
      std::string::npos)
      << "the row is live where no sample is taken";
}

// Rust's VIEWS section stands between Frame the scene and CONTROLS, and says the same in every row, button and hover.
TEST(BuildIntegrity, TheViewRowsAreTheRustEditors)
{
    const fs::path inspector =
      repoRoot() / "third_party" / "OxidANT" / "crates" / "webgpu_renderer" / "src" / "ui" / "editor" / "inspector";
    if (!sourceExists(inspector)) { GTEST_SKIP() << "the OxidANT submodule is not checked out here"; }
    const auto rust = readFileText(inspector / "camera.rs");
    const auto gui = readFileText(repoRoot() / "Src" / "GraphicsEngineVulkan" / "gui" / "GUI.cpp");
    ASSERT_TRUE(rust && gui) << "could not read the editors' sources";
    const auto section_of = [](const std::string &text, const std::string &head) {
        const std::size_t start = text.find(head);
        return start == std::string::npos ? std::string{} : text.substr(start, text.find("\n}", start) - start);
    };
    const auto in_order = [](const std::string &text, const std::vector<std::string> &parts) {
        std::size_t from = 0;
        for (const std::string &part : parts) {
            const std::size_t found = text.find(part, from);
            if (found == std::string::npos) { return part; }
            from = found + part.size();
        }
        return std::string{};
    };
    EXPECT_EQ(in_order(*rust, { "\"Frame the scene\"", "\"VIEWS\"", "\"CONTROLS\"" }), "");
    EXPECT_EQ(in_order(section_of(*gui, "void GUI::renderCameraInspector()"),
                { "\"Frame the scene\"", "sectionHeader(\"VIEWS\")", "renderViewRows();", "\"CONTROLS\"" }),
      "");

    const std::string rust_rows = section_of(*rust, "fn views(");
    const std::string cpp_rows = section_of(*gui, "void GUI::renderViewRows()");
    ASSERT_FALSE(rust_rows.empty() || cpp_rows.empty()) << "a VIEWS section moved - the scan broke";
    static const std::regex kText(R"re("([^"]*)")re");
    std::set<std::string> texts;
    for (auto it = std::sregex_iterator(rust_rows.begin(), rust_rows.end(), kText); it != std::sregex_iterator();
      ++it) {
        if ((*it)[1].length() == 0) { continue; }
        texts.insert((*it)[1].str());
        EXPECT_NE(cpp_rows.find("\"" + (*it)[1].str() + "\""), std::string::npos)
          << "the Camera tab's VIEWS do not say '" << (*it)[1].str() << "'";
    }
    EXPECT_EQ(texts.size(), 8U) << "camera.rs's views() changed its texts - the scan or the C++ rows need updating";
}

// The fly speed is OxidANT's (render_core's fly_speed.rs, which both renderers' framing fits to a scene).
TEST(BuildIntegrity, TheFlySpeedTakesOxidantsDefaultAndRange)
{
    const fs::path source = repoRoot() / "third_party" / "OxidANT" / "crates" / "render_core" / "src" / "fly_speed.rs";
    if (!sourceExists(source)) { GTEST_SKIP() << "the OxidANT submodule is not checked out here"; }
    const auto rust = readFileText(source);
    ASSERT_TRUE(rust.has_value()) << "could not read " << source.string();
    const auto number = [](std::string text) {
        text.erase(std::remove(text.begin(), text.end(), '_'), text.end());
        return std::stof(text);
    };
    std::smatch match;
    ASSERT_TRUE(std::regex_search(*rust, match, std::regex(R"(pub const DEFAULT_SPEED: f32 = ([\d_.]+);)")))
      << source.string() << " has no DEFAULT_SPEED";
    EXPECT_FLOAT_EQ(number(match[1].str()), kDefaultCameraFlySpeed);
    ASSERT_TRUE(std::regex_search(
      *rust, match, std::regex(R"(pub const SPEED_RANGE: RangeInclusive<f32> = ([\d_.]+)\.\.=([\d_.]+);)")))
      << source.string() << " has no SPEED_RANGE";
    EXPECT_FLOAT_EQ(number(match[1].str()), kMinCameraFlySpeed);
    EXPECT_FLOAT_EQ(number(match[2].str()), kMaxCameraFlySpeed);
}

// The CONTROLS list is the Rust editor's KEY_BINDINGS row for row; ESC's words differ by the hosts' focus models.
TEST(BuildIntegrity, TheKeyTableIsTheRustEditors)
{
    const fs::path keys_path =
      repoRoot() / "third_party" / "OxidANT" / "crates" / "webgpu_renderer" / "src" / "ui" / "editor" / "keys.rs";
    if (!sourceExists(keys_path)) { GTEST_SKIP() << "the OxidANT submodule is not checked out here"; }
    const auto rust = readFileText(keys_path);
    ASSERT_TRUE(rust.has_value()) << "could not read " << keys_path.string();

    // `keys: &["W", "A", "S", "D"],\n action: "Move forward, back and sideways",`
    static const std::regex kRow(R"rx(keys: &\[((?:"[^"]+",?\s*)+)\],\s*action: "([^"]+)")rx");
    static const std::regex kKey(R"rx("([^"]+)")rx");
    std::vector<std::pair<std::vector<std::string>, std::string>> rust_rows;
    for (auto it = std::sregex_iterator(rust->begin(), rust->end(), kRow); it != std::sregex_iterator(); ++it) {
        const std::string keys = (*it)[1].str();
        std::vector<std::string> labels;
        for (auto key = std::sregex_iterator(keys.begin(), keys.end(), kKey); key != std::sregex_iterator(); ++key) {
            labels.push_back((*key)[1].str());
        }
        rust_rows.emplace_back(labels, (*it)[2].str());
    }
    ASSERT_EQ(rust_rows.size(), Kataglyphis::Frontend::kKeyBindings.size()) << "keys.rs and KeyBindings.ixx list "
                                                                               "different rows";
    for (std::size_t row = 0; row < rust_rows.size(); ++row) {
        const Kataglyphis::Frontend::KeyBinding &binding = Kataglyphis::Frontend::kKeyBindings.at(row);
        std::vector<std::string> labels;
        for (const auto &input : binding.inputs) {
            if (input.label != nullptr) { labels.emplace_back(input.label); }
        }
        EXPECT_EQ(labels, rust_rows[row].first) << "row " << row;
        if (labels != std::vector<std::string>{ "ESC" }) {
            EXPECT_EQ(std::string(binding.action), rust_rows[row].second) << "row " << row;
        }
    }
    EXPECT_NE(rust->find(R"(action: "Leave the focused field or menu; pressed again, quit")"), std::string::npos)
      << "Rust's ESC row changed: say the C++ one's way too";
}

// AdapterChoices.ixx is adapter.rs in Vulkan terms: its names, texts, label shape and relaunch, and its cases.
TEST(BuildIntegrity, AdapterChoicesFollowRustsAdapterRs)
{
    const fs::path renderer = repoRoot() / "third_party" / "OxidANT" / "crates" / "webgpu_renderer" / "src";
    if (!sourceExists(renderer)) { GTEST_SKIP() << "the OxidANT submodule is not checked out here"; }
    const auto rust = readFileText(renderer / "adapter.rs");
    const auto inspector = readFileText(renderer / "ui" / "editor" / "inspector" / "renderer.rs");
    const auto gui = readFileText(repoRoot() / "Src" / "GraphicsEngineVulkan" / "gui" / "GUI.cpp");
    const auto suite = readFileText(repoRoot() / "Test" / "commit" / "VulkanEngine" / "adapterChoicesSuite.cpp");
    const auto guide = readFileText(repoRoot() / "docs" / "source" / "getting_started.md");
    ASSERT_TRUE(rust.has_value() && inspector.has_value() && gui.has_value() && suite.has_value() && guide.has_value())
      << "could not read adapter.rs, the Renderer tabs, the suite or the guide";

    std::smatch match;
    ASSERT_TRUE(std::regex_search(*rust, match, std::regex(R"x(pub const ADAPTER_FLAG: &str = "([^"]+)";)x")));
    EXPECT_EQ(match[1].str(), Kataglyphis::kAdapterFlag);
    ASSERT_TRUE(std::regex_search(*rust, match, std::regex(R"x(pub const ADAPTER_ENV: &str = "([^"]+)";)x")));
    EXPECT_EQ(match[1].str(), Kataglyphis::kAdapterEnv);

    // A Rust string's `\` at a line end drops the line break and the next line's indent; a Windows checkout has CRLF.
    const auto hint_field = [&](const std::string &field) -> std::string {
        const std::size_t hint = rust->find("const NATIVE_INTEGRATED: AdapterHint");
        if (hint == std::string::npos) { return {}; }
        const std::string block = rust->substr(hint, rust->find("};", hint) - hint);
        std::smatch literal;
        if (!std::regex_search(block, literal, std::regex(field + R"x(:\s*"((?:[^"\\]|\\[\s\S])*)")x"))) { return {}; }
        return std::regex_replace(literal[1].str(), std::regex(R"x(\\\r?\n\s*)x"), "");
    };
    EXPECT_EQ(hint_field("text"), Kataglyphis::nativeIntegratedHint().text);
    // Rust's Use restarts the program and C++'s does not, so only the names of the other ways are the same.
    EXPECT_NE(hint_field("tooltip").find("Use restarts the viewer on it"), std::string::npos)
      << "Rust's Use restarts nothing any more: take its text";
    for (const char *way :
      { "A discrete GPU is available: Renderer > Adapter > Use ", "--adapter <name> or KATAGLYPHIS_ADAPTER=<name>" }) {
        EXPECT_NE(hint_field("tooltip").find(way), std::string::npos) << way;
        EXPECT_NE(std::string(Kataglyphis::nativeIntegratedHint().tooltip).find(way), std::string::npos) << way;
    }

    // `0x1002 | 0x1022 => "AMD",` in vendor_name().
    static const std::regex kVendor(R"x((0x[0-9a-f]+)(?:\s*\|\s*(0x[0-9a-f]+))?\s*=>\s*"(\w+)",)x");
    std::size_t vendors = 0;
    for (auto it = std::sregex_iterator(rust->begin(), rust->end(), kVendor); it != std::sregex_iterator(); ++it) {
        for (const std::size_t group : { std::size_t{ 1 }, std::size_t{ 2 } }) {
            if (!(*it)[group].matched) { continue; }
            ++vendors;
            const char *name =
              Kataglyphis::adapterVendorName(static_cast<std::uint32_t>(std::stoul((*it)[group].str(), nullptr, 16)));
            EXPECT_EQ(std::string(name == nullptr ? "" : name), (*it)[3].str()) << (*it)[group].str();
        }
    }
    EXPECT_GE(vendors, 10U) << "found only " << vendors << " vendor ids in adapter.rs - the scan broke";

    // The rules the header restates; a change to any of them must reach AdapterChoices.ixx and its suite.
    for (const char *rule : { R"x(format!("{} ({})", label(info, None), api_name(info.backend)))x",
           R"x(wgpu::Backend::Vulkan => "Vulkan")x",
           "id: info.device_pci_bus_id.clone(),",
           "if arg == FLAG_TERMINATOR {",
           "let (adapter, rest) = split_value_arg(args, ADAPTER_FLAG);",
           "} else if arg == flag {",
           "arg.strip_prefix(flag).and_then(|v| v.strip_prefix('='))",
           "(adapter.filter(|name| !name.trim().is_empty()), rest)",
           "rest.splice(at..at, [ADAPTER_FLAG.to_owned(), entry.to_owned()]);",
           "AdapterClass::Unknown => 3,",
           "AdapterClass::Cpu => 4,",
           "if name.is_some() {" }) {
        EXPECT_NE(rust->find(rule), std::string::npos) << "adapter.rs no longer says: " << rule;
    }
    // Rust's cases that adapterChoicesSuite.cpp repeats, by their inputs and expected results.
    const std::vector<std::pair<std::string, std::string>> cases = {
        { R"x(["scene.glb", "--adapter", "uhd", "--adapter=old"])x",
          R"x({ "scene.glb", "--adapter", "uhd", "--adapter=old" })x" },
        { R"x(assert_eq!(adapter.as_deref(), Some("old"), "the last one wins");)x",
          R"x(EXPECT_EQ(split.adapter, "old") << "the last one wins";)x" },
        { R"x(assert_eq!(label(&info, None), "vendor 0xabcd 0x9a49");)x",
          R"x(adapterLabel("", 0xabcd, 0x9a49, ""), "vendor 0xabcd 0x9a49")x" },
        { R"x("Intel 0x9a49 (Intel open-source Mesa driver)")x",
          R"x("Intel 0x9a49 (Intel open-source Mesa driver)")x" },
        { R"x("NVIDIA GeForce RTX 4090 (Vulkan) [0000:41:00.0]")x",
          R"x("NVIDIA GeForce RTX 4090 (Vulkan) [0000:41:00.0]")x" },
        { R"x(["--adapter=uhd", "--", "--adapter", "scene.glb"])x",
          R"x({ "--adapter=uhd", "--", "--adapter", "scene.glb" })x" },
    };
    for (const auto &[rust_case, cpp_case] : cases) {
        EXPECT_NE(rust->find(rust_case), std::string::npos) << "adapter.rs's tests no longer hold: " << rust_case;
        EXPECT_NE(suite->find(cpp_case), std::string::npos) << "adapterChoicesSuite.cpp no longer holds: " << cpp_case;
    }

    for (const char *text :
      { R"x("In use")x", R"x(ui.button("Use"))x", R"x("Restarts the viewer on this adapter")x" }) {
        EXPECT_NE(inspector->find(text), std::string::npos) << "Rust's ADAPTER rows no longer say " << text;
    }
    for (const char *text : { R"x(sectionHeader("ADAPTER"))x",
           R"x(mutedText("In use"))x",
           R"x(ImGui::Button("Use"))x",
           R"x("Moves the renderer to this adapter")x" }) {
        EXPECT_NE(gui->find(text), std::string::npos) << "the C++ ADAPTER rows do not say " << text;
    }
    EXPECT_NE(gui->find("adapterRequest = entry.relaunchName;"), std::string::npos) << "Use names a twin by its number";
    EXPECT_NE(guide->find("[--adapter=<name>]"), std::string::npos) << "getting_started.md does not list --adapter";
}

// getting_started.md lists the keys the CONTROLS list shows, no more and no fewer.
TEST(BuildIntegrity, GettingStartedListsTheEditorsKeys)
{
    const auto guide = readFileText(repoRoot() / "docs" / "source" / "getting_started.md");
    ASSERT_TRUE(guide.has_value()) << "could not read the guide";

    // `{ "W", "A", "S", "D" }` reads "W A S D" in the guide's first column.
    std::set<std::string> listed;
    for (const Kataglyphis::Frontend::KeyBinding &binding : Kataglyphis::Frontend::kKeyBindings) {
        std::vector<std::string> names;
        for (const auto &input : binding.inputs) {
            if (input.label != nullptr) { names.emplace_back(input.label); }
        }
        listed.insert(joinViolations(names, " ").substr(1));
    }

    std::set<std::string> documented;
    std::istringstream lines(*guide);
    std::string line;
    bool in_table = false;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') { line.pop_back(); }
        if (line.starts_with("| Key | Does |")) {
            in_table = true;
        } else if (in_table && line.starts_with("| ") && !line.starts_with("| ---")) {
            documented.insert(line.substr(2, line.find(" |", 2) - 2));
        } else if (in_table && !line.starts_with("| ---")) {
            break;
        }
    }
    EXPECT_EQ(documented, listed) << "getting_started.md's key table and KeyBindings.ixx disagree";
}

// --help lists every flag: abseil shows only those of files the usage filter accepts.
TEST(BuildIntegrity, EveryFlagIsInAFileHelpLists)
{
    static const std::regex kFlag(R"(ABSL_FLAG\(\s*[^,]+,\s*(\w+))");
    std::size_t flags = 0;
    std::error_code error;
    const fs::path src_root = repoRoot() / "Src";
    for (fs::recursive_directory_iterator it(src_root, error), end; it != end; it.increment(error)) {
        if (error) { break; }
        if (!it->is_regular_file(error)) { continue; }
        const std::string extension = it->path().extension().string();
        if (extension != ".cpp" && extension != ".ixx" && extension != ".hpp") { continue; }
        const auto text = readFileText(it->path());
        if (!text.has_value()) { continue; }
        for (auto flag = std::sregex_iterator(text->begin(), text->end(), kFlag); flag != std::sregex_iterator();
          ++flag) {
            ++flags;
            EXPECT_TRUE(Kataglyphis::helpListsFlagsOf(it->path().generic_string()))
              << "--" << (*flag)[1].str() << " is defined in " << it->path().generic_string() << ", which --help skips";
        }
    }
    ASSERT_FALSE(error) << error.message();
    EXPECT_GE(flags, 2U) << "found only " << flags << " ABSL_FLAG definitions under Src/ - the scan broke";
}
