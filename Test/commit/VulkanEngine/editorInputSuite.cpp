// The editor's main flows driven by mouse and key events, and checked by the state they change.

#include "EngineFrame.hpp"
#include "EngineLoadWait.hpp"
#include "GpuTestGuard.hpp"
#include "ImGuiInputDriver.hpp"
#include "RepoFiles.hpp"
#include "ScopedEnvVar.hpp"
#include "ScopedTempDir.hpp"
#include "app/EditorFrame.hpp"
#include "common/Globals.hpp"
#include "common/SavedViews.hpp"
#include "common/SceneUboMarshal.hpp"
#include "gui/DoubleClickWindow.hpp"
#include "gui/LoadSweep.hpp"
#include "renderer/DebugLines.hpp"
#include "renderer/DebugView.hpp"
#include "renderer/Particles.hpp"
#include "scene/ModelPicker.hpp"
#include "scene/SceneEdits.hpp"
#include <glm/glm.hpp>
#include <gtest/gtest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <stb_image.h>
#include <vulkan/vulkan.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

import kataglyphis.shared.frontend.frame_input;
import kataglyphis.shared.frontend.key_bindings;
import kataglyphis.shared.frontend.window_input_callbacks;
import kataglyphis.shared.util.utf8_path;
import kataglyphis.vulkan.camera;
import kataglyphis.vulkan.command_line;
import kataglyphis.vulkan.gltf_loader;
import kataglyphis.vulkan.gui;
import kataglyphis.vulkan.gui_renderer_shared_vars;
import kataglyphis.vulkan.model;
import kataglyphis.vulkan.quality_preset;
import kataglyphis.vulkan.render_settings;
import kataglyphis.vulkan.renderer;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.scene_config;
import kataglyphis.vulkan.scene_framing;
import kataglyphis.vulkan.user_settings;
import kataglyphis.vulkan.window;

namespace {

using Kataglyphis::TestSupport::activeChildWindow;
using Kataglyphis::TestSupport::ImGuiInputDriver;
using Kataglyphis::TestSupport::ScopedEnvVar;
using Kataglyphis::TestSupport::ScopedTempDir;
using Kataglyphis::VulkanRendererInternals::FrontendShared::NoticeKind;
using Kataglyphis::VulkanRendererInternals::FrontendShared::NoticeTone;
using Kataglyphis::VulkanRendererInternals::FrontendShared::RasterizationMode;

// Nothing loads, so frames stay cheap and no library row is the loaded one, which a click could not pick.
constexpr const char *MISSING_MODEL = "Models/ShadowTest/no_such_model.obj";
constexpr const char *RIG_MODEL = "Models/ShadowTest/shadow_rig.obj";
constexpr const char *CARD_MODEL = "Models/GltfTest/two_primitives.gltf";

// One engine with the editor showing, driven like App::run minus camera input and torn down in the usual order.
struct EditorEngine
{
    Kataglyphis::RenderSettings settings;
    Kataglyphis::RendererFeedback feedback;
    std::unique_ptr<Kataglyphis::Frontend::Window> window;
    std::unique_ptr<Kataglyphis::Scene> scene;
    std::unique_ptr<Kataglyphis::Frontend::GUI> gui;
    std::unique_ptr<Camera> camera;
    std::unique_ptr<Kataglyphis::VulkanRenderer> renderer;

    EditorEngine()
      : window(std::make_unique<Kataglyphis::Frontend::Window>(1200, 768)),
        scene(std::make_unique<Kataglyphis::Scene>()),
        gui(std::make_unique<Kataglyphis::Frontend::GUI>(window.get(), settings, feedback)),
        camera(std::make_unique<Camera>())
    {
        renderer =
          std::make_unique<Kataglyphis::VulkanRenderer>(window.get(), scene.get(), camera.get(), settings, feedback);
        Kataglyphis::TestSupport::attachEditor(*gui, *renderer);
    }
    EditorEngine(const EditorEngine &) = delete;
    EditorEngine &operator=(const EditorEngine &) = delete;

    void frame()
    {
        glfwPollEvents();
        Kataglyphis::TestSupport::renderEditorFrame(*gui, *renderer, scene.get(), camera.get(), settings, feedback);
    }

    // The editor as a frame that the renderer drops leaves it: laid out, and nothing drawn.
    void layOut()
    {
        glfwPollEvents();
        gui->render();
        ImGui::EndFrame();
    }

    void waitForModel()
    {
        Kataglyphis::TestSupport::waitForModelLoad(renderer.get(), [this] { frame(); });
    }

    // Members go in reverse declaration order, the renderer first, as App::run's locals do.
    ~EditorEngine() = default;
};

// The engine plus a driver feeding its window, past the startup frames that release the menu bar's focus.
struct EditorSession
{
    explicit EditorSession(const char *model = MISSING_MODEL) : startup{ "KATAGLYPHIS_MODEL_OVERRIDE", model }
    {
        engine.waitForModel();
        input.frames(2);
    }

    const ScopedEnvVar startup;
    EditorEngine engine;
    ImGuiInputDriver input{ engine.window->get_window(), [this] { engine.frame(); }, [this] { engine.layOut(); } };
};

// From here on each frame runs the app's editor part too: the camera's input, the look the GUI gets, and the pick.
void draw_as_the_app(EditorSession &session)
{
    session.input.drawWith(
      [&engine = session.engine] {
          glfwPollEvents();
          Kataglyphis::Frontend::process_camera_input(engine.window.get(), engine.camera.get(), 0.0F);
          Kataglyphis::renderEditor(*engine.gui, *engine.scene, *engine.camera, *engine.window);
          engine.renderer->updateStateDueToUserInput(engine.settings, engine.feedback);
          applyRendererFeedback(engine.settings, engine.feedback);
          engine.renderer->updateUniforms(engine.scene.get(), engine.camera.get(), engine.settings);
          engine.renderer->drawFrame(engine.settings, engine.feedback);
      },
      [&engine = session.engine] {
          glfwPollEvents();
          Kataglyphis::renderEditor(*engine.gui, *engine.scene, *engine.camera, *engine.window);
          ImGui::EndFrame();
      });
}

ImGuiWindow *scene_dock() { return ImGui::FindWindowByName("##studio_scene"); }

// listRow pushes the row's name, then submits its selectable as "##row".
ImGuiID outliner_row_id(const ImGuiWindow &dock, const char *name)
{ return ImGui::GetIDWithSeed("##row", nullptr, ImGui::GetIDWithSeed(name, nullptr, dock.ID)); }

// renderModelLibrary pushes the model's index, listRow then its "##model" string.
ImGuiID library_row_scope(const ImGuiWindow &library, int row)
{ return ImGui::GetIDWithSeed("##model", nullptr, ImGui::GetIDWithSeed(row, library.ID)); }

std::optional<ImVec2> point_at_outliner_row(ImGuiInputDriver &input, const char *name)
{
    const ImGuiWindow *dock = scene_dock();
    if (dock == nullptr) { return std::nullopt; }
    const ImRect &area = dock->InnerClipRect;
    return input.pointAtOnVertical(outliner_row_id(*dock, name), area, area.Min.x + area.GetWidth() * 0.3F);
}

int rig_row() { return sceneConfig::modelIndexOf(sceneConfig::getAvailableModelPaths(), RIG_MODEL); }

// Opens `menu` of the menu bar and clicks its `item`; false when the pointer finds one of them nowhere.
bool click_menu_item(ImGuiInputDriver &input, const char *menu, const char *item)
{
    const ImGuiWindow *bar = ImGui::FindWindowByName("##MainMenuBar");
    if (bar == nullptr) { return false; }
    const float bar_y = bar->Pos.y + bar->Size.y * 0.5F;
    const std::optional<ImVec2> title =
      input.pointAt(ImGui::GetIDWithSeed(menu, nullptr, ImGui::GetIDWithSeed("##MenuBar", nullptr, bar->ID)),
        ImVec2(bar->Pos.x + 1.0F, bar_y),
        ImVec2(bar->Pos.x + bar->Size.x - 1.0F, bar_y),
        ImGui::GetFontSize() * 0.75F);
    if (!title.has_value()) { return false; }
    input.click(*title);
    // BeginMenu recycles one popup window per depth.
    const ImGuiWindow *popup = ImGui::FindWindowByName("###Menu_00");
    if (popup == nullptr || !popup->Active) { return false; }
    const ImRect area = popup->InnerClipRect;
    const std::optional<ImVec2> row = input.pointAtOnVertical(
      ImGui::GetIDWithSeed(item, nullptr, popup->ID), area, area.Min.x + area.GetWidth() * 0.3F);
    if (!row.has_value()) { return false; }
    input.click(*row);
    return true;
}

// The chord as ImGui gets it: its backend asks the window for Ctrl and Shift, which no callback can hold down.
void press_chord(ImGuiInputDriver &input, ImGuiKeyChord modifiers, ImGuiKey key)
{
    ImGuiIO &io = ImGui::GetIO();
    for (const bool down : { true, false }) {
        for (const ImGuiKey modifier : { ImGuiMod_Ctrl, ImGuiMod_Shift }) {
            if ((modifiers & modifier) != 0) { io.AddKeyEvent(modifier, down); }
        }
        io.AddKeyEvent(key, down);
        input.frames(1);
    }
}

// Scrolls the inspector until the pointer finds `id` at `x`; the tab may be longer than the dock.
std::optional<ImVec2> scroll_to(ImGuiInputDriver &input, ImGuiWindow *body, ImGuiID id, float x)
{
    // SetScrollY clamps the last step to the end.
    const float step = body->InnerClipRect.GetHeight() * 0.5F;
    for (float scroll = 0.0F; scroll < body->ScrollMax.y + step; scroll += step) {
        ImGui::SetScrollY(body, scroll);
        input.layOut(2);
        if (const auto point = input.pointAtOnVertical(id, body->InnerClipRect, x); point.has_value()) { return point; }
    }
    return std::nullopt;
}

// Presses the inspector's `button`; false where the tab has none, or a grey one.
bool press_button(ImGuiInputDriver &input, ImGuiWindow *body, const char *button)
{
    const float middle = body->InnerClipRect.GetCenter().x;
    const auto point = scroll_to(input, body, ImGui::GetIDWithSeed(button, nullptr, body->ID), middle);
    if (!point.has_value()) { return false; }
    // ImGui hovers a grey button too, and pressing it must do nothing.
    const bool enabled = !ImGui::GetCurrentContext()->HoveredIdIsDisabled;
    input.click(*point);
    input.frames(1);
    return enabled;
}

bool shows_the_whole_image(const Kataglyphis::VulkanRendererInternals::FrontendShared::SceneViewport &viewport)
{ return viewport.x0 == 0.0F && viewport.y0 == 0.0F && viewport.x1 == 1.0F && viewport.y1 == 1.0F; }

// The middle of the scene view in ImGui's display coordinates, where the cursor callbacks point.
ImVec2 scene_view_centre(const EditorEngine &engine)
{
    const auto &viewport = engine.settings.renderer.scene_viewport;
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    return { (viewport.x0 + viewport.x1) * 0.5F * display.x, (viewport.y0 + viewport.y1) * 0.5F * display.y };
}

}// namespace

// A load replaces the scene, so a click only picks a library row; Enter on the clicked row then loads it.
TEST(Integration, LibraryClickPicksARowAndEnterLoadsIt)
{
    SKIP_WITHOUT_GPU();

    EditorSession session;
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    ASSERT_EQ(engine.scene->getModelCount(), 0U) << MISSING_MODEL << " loaded after all";
    const int row = rig_row();
    ASSERT_GE(row, 0) << RIG_MODEL << " is not in the model library";

    const ImGuiWindow *library = activeChildWindow("##studio_scene", "##model_library");
    ASSERT_NE(library, nullptr) << "the scene dock drew no model library";
    const ImGuiID row_scope = library_row_scope(*library, row);
    const ImGuiID row_id = ImGui::GetIDWithSeed("##row", nullptr, row_scope);
    const ImRect area = library->InnerClipRect;
    const std::optional<ImVec2> row_point = input.pointAtOnVertical(row_id, area, area.Min.x + area.GetWidth() * 0.3F);
    ASSERT_TRUE(row_point.has_value()) << "no point of the library hovers the shadow rig's row: its ID scope moved";

    input.click(*row_point);
    EXPECT_EQ(ImGui::GetCurrentContext()->LastActiveId, row_id) << "the click reached no library row";
    input.frames(4);
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    EXPECT_EQ(engine.scene->getModelCount(), 0U) << "a single click loaded the row instead of picking it";

    // A picked row that is not the loaded one offers its Load button at the row's right end.
    const ImGuiID load_id = ImGui::GetIDWithSeed("Load", nullptr, row_scope);
    EXPECT_TRUE(
      input.pointAt(load_id, *row_point, ImVec2(area.Max.x - 1.0F, row_point->y), ImGui::GetFontSize()).has_value())
      << "the clicked row offers no Load button, so the click did not pick it";

    input.pressKey(GLFW_KEY_ENTER);
    input.frames(1);
    engine.waitForModel();
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    EXPECT_EQ(engine.scene->getModelCount(), 1U) << "Enter did not load the clicked row";
    EXPECT_TRUE(engine.scene->getLoadedModelPath().ends_with("shadow_rig.obj"))
      << "Enter loaded " << engine.scene->getLoadedModelPath() << ", not the clicked row";
}

// The row's tooltip promises that a double-click loads it.
TEST(Integration, LibraryDoubleClickLoadsTheRow)
{
    SKIP_WITHOUT_GPU();

    EditorSession session;
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    ASSERT_EQ(engine.scene->getModelCount(), 0U) << MISSING_MODEL << " loaded after all";
    const int row = rig_row();
    ASSERT_GE(row, 0) << RIG_MODEL << " is not in the model library";

    const ImGuiWindow *library = activeChildWindow("##studio_scene", "##model_library");
    ASSERT_NE(library, nullptr) << "the scene dock drew no model library";
    const ImGuiID row_id = ImGui::GetIDWithSeed("##row", nullptr, library_row_scope(*library, row));
    const ImRect area = library->InnerClipRect;
    const std::optional<ImVec2> row_point = input.pointAtOnVertical(row_id, area, area.Min.x + area.GetWidth() * 0.3F);
    ASSERT_TRUE(row_point.has_value()) << "no point of the library hovers the shadow rig's row: its ID scope moved";

    input.doubleClick(*row_point);
    input.frames(1);
    engine.waitForModel();
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    EXPECT_EQ(engine.scene->getModelCount(), 1U) << "a double-click on the row did not load it";
    EXPECT_TRUE(engine.scene->getLoadedModelPath().ends_with("shadow_rig.obj"))
      << "the double-click loaded " << engine.scene->getLoadedModelPath();
}

// The window must outlast the two frames between the presses at any frame rate: riscv64's QEMU frames passed a 2 s cap.
TEST(DoubleClickWindowUnit, OutlastsTheTwoFramesBetweenThePressesAtAnyFrameRate)
{
    using Kataglyphis::Frontend::doubleClickWindow;
    EXPECT_FLOAT_EQ(doubleClickWindow(1.0F / 60.0F, 1.0F / 60.0F), 0.3F) << "at 60 FPS it is ImGui's default";
    for (const float frame : { 0.05F, 0.4F, 1.0F, 2.5F, 8.0F }) {
        EXPECT_GT(doubleClickWindow(frame, frame), 2.0F * frame) << "two frames of " << frame << " s";
    }
}

// Rust's bar: a quarter of the foot, in at the left and out at the right, once every 1.5 s.
TEST(LoadSweepUnit, AQuarterRunsInAtTheLeftAndOutAtTheRight)
{
    using Kataglyphis::Frontend::loadSweep;
    const auto expect_sweep = [](double seconds, float from, float to) {
        const Kataglyphis::Frontend::LoadSweep sweep = loadSweep(seconds);
        EXPECT_NEAR(sweep.from, from, 1e-4F) << "at " << seconds << " s";
        EXPECT_NEAR(sweep.to, to, 1e-4F) << "at " << seconds << " s";
    };
    expect_sweep(0.0, 0.0F, 0.0F);
    expect_sweep(0.15, 0.0F, 0.125F);
    expect_sweep(0.75, 0.375F, 0.625F);
    expect_sweep(1.35, 0.875F, 1.0F);
    expect_sweep(1.5 * 4000.0 + 0.75, 0.375F, 0.625F);
}

// Clicking an outliner row opens its inspector tab; the Renderer tab's culling switch then reaches the renderer.
TEST(Integration, OutlinerRendererRowOpensTheTabWhoseSwitchTogglesCulling)
{
    SKIP_WITHOUT_GPU();

    EditorSession session;
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    auto &renderer_vars = engine.settings.renderer;
    ASSERT_TRUE(renderer_vars.frustum_culling_enabled) << "culling must be on at startup";

    const std::optional<ImVec2> renderer_row = point_at_outliner_row(input, "Renderer");
    ASSERT_TRUE(renderer_row.has_value()) << "no point of the scene dock hovers the outliner's Renderer row";
    input.click(*renderer_row);
    // The forced tab switch shows the old tab for one frame.
    input.frames(2);

    const ImGuiWindow *body = activeChildWindow("##studio_inspector", "##inspector_body");
    ASSERT_NE(body, nullptr) << "the inspector drew no tab body";
    // The tab outgrows the dock at 1200 x 768, and DEBUG, ADAPTER and SHADERS are short, so the body's end shows it.
    input.wheel(body->InnerClipRect.GetCenter(), -100.0);
    // captionLine right-aligns the switch, so it ends where the body's work rect does.
    const ImGuiID culling_switch = ImGui::GetIDWithSeed("##frustum_culling", nullptr, body->ID);
    const std::optional<ImVec2> switch_point =
      input.pointAtOnVertical(culling_switch, body->InnerClipRect, body->WorkRect.Max.x - 4.0F);
    ASSERT_TRUE(switch_point.has_value())
      << "the inspector's shown tab has no culling switch: the Renderer row did not open the Renderer tab, or the "
         "wheel left it out of view (scrolled "
      << body->Scroll.y << " of " << body->ScrollMax.y << " px)";

    input.click(*switch_point);
    input.frames(1);
    EXPECT_FALSE(renderer_vars.frustum_culling_enabled) << "the culling switch did not turn culling off";
    input.click(*switch_point);
    input.frames(1);
    EXPECT_TRUE(renderer_vars.frustum_culling_enabled) << "a second press did not turn culling back on";
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// The row drops down every view without a scroll bar, and a press picks one.
TEST(Integration, TheRendererTabPicksADebugView)
{
    SKIP_WITHOUT_GPU();

    using Kataglyphis::VulkanRendererInternals::DebugView;
    EditorSession session;
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    ASSERT_EQ(engine.settings.renderer.debug_view, DebugView::Off) << "the editor does not start at the lit picture";
    const std::optional<ImVec2> renderer_row = point_at_outliner_row(input, "Renderer");
    ASSERT_TRUE(renderer_row.has_value()) << "no point of the scene dock hovers the outliner's Renderer row";
    input.click(*renderer_row);
    input.frames(2);
    const ImGuiWindow *body = activeChildWindow("##studio_inspector", "##inspector_body");
    ASSERT_NE(body, nullptr) << "the inspector drew no tab body";
    input.wheel(body->InnerClipRect.GetCenter(), -100.0);

    // beginStudioProperties' table pushes its id.
    const ImGuiID combo =
      ImGui::GetIDWithSeed("##debug_view", nullptr, ImGui::GetIDWithSeed("##debug", nullptr, body->ID));
    const auto pick = [&](const char *label) -> bool {
        const std::optional<ImVec2> row =
          input.pointAtOnVertical(combo, body->InnerClipRect, body->WorkRect.Max.x - 40.0F);
        if (!row.has_value()) { return false; }
        input.click(*row);
        input.frames(1);
        const ImGuiWindow *list = ImGui::FindWindowByName("##Combo_00");
        if (list == nullptr || !list->Active) { return false; }
        EXPECT_LE(list->ScrollMax.y, 0.0F) << "the list hides some of the views";
        const std::optional<ImVec2> entry = input.pointAtOnVertical(
          ImGui::GetIDWithSeed(label, nullptr, list->ID), list->InnerClipRect, list->InnerClipRect.GetCenter().x);
        if (!entry.has_value()) { return false; }
        input.click(*entry);
        input.frames(2);
        return true;
    };
    ASSERT_TRUE(pick("Shadow cascades")) << "the DEBUG row or its list was not found";
    EXPECT_EQ(engine.settings.renderer.debug_view, DebugView::ShadowCascades);
    // The two lines under a shown view moved the row, so it is looked for again.
    input.wheel(body->InnerClipRect.GetCenter(), -100.0);
    ASSERT_TRUE(pick("Off")) << "the DEBUG row or its list was not found";
    EXPECT_EQ(engine.settings.renderer.debug_view, DebugView::Off);
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// Four rows below the debug view, all off at first, and each flips its own bit.
TEST(Integration, TheRendererTabSwitchesEachKindOfDebugLineByItself)
{
    SKIP_WITHOUT_GPU();

    EditorSession session;
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    std::uint8_t &sets = engine.settings.renderer.debug_lines;
    ASSERT_EQ(sets, 0U) << "the editor starts with lines over the scene";
    const std::optional<ImVec2> renderer_row = point_at_outliner_row(input, "Renderer");
    ASSERT_TRUE(renderer_row.has_value()) << "no point of the scene dock hovers the outliner's Renderer row";
    input.click(*renderer_row);
    input.frames(2);
    const ImGuiWindow *body = activeChildWindow("##studio_inspector", "##inspector_body");
    ASSERT_NE(body, nullptr) << "the inspector drew no tab body";
    input.wheel(body->InnerClipRect.GetCenter(), -100.0);

    const ImGuiID table = ImGui::GetIDWithSeed("##debug_lines", nullptr, body->ID);
    const ImGuiTable *rows = ImGui::TableFindByID(table);
    ASSERT_NE(rows, nullptr) << "the DEBUG section drew no line switches";
    const float knob_x = rows->Columns[1].WorkMinX + 8.0F;
    for (const bool on : { true, false }) {
        std::uint8_t expected = sets;
        for (const auto &row : Kataglyphis::VulkanRendererInternals::debugLineRows()) {
            const std::optional<ImVec2> knob = input.pointAtOnVertical(
              ImGui::GetIDWithSeed(("##" + row.label).c_str(), nullptr, table), body->InnerClipRect, knob_x);
            ASSERT_TRUE(knob.has_value()) << "no switch for " << row.label;
            input.click(*knob);
            input.frames(1);
            expected = Kataglyphis::VulkanRendererInternals::withLines(expected, row.set, on);
            EXPECT_EQ(sets, expected) << row.label;
        }
    }
    EXPECT_EQ(sets, 0U);
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// The profiler's third tab: its rows, and the budget's only where the driver tells one.
TEST(Integration, TheProfilersMemoryTabListsTheRenderersMemory)
{
    SKIP_WITHOUT_GPU();

    EditorSession session;
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    const ImGuiWindow *dock = ImGui::FindWindowByName("##studio_profiler");
    ASSERT_NE(dock, nullptr) << "the editor drew no profiler";
    const ImGuiTabBar *tabs =
      ImGui::GetCurrentContext()->TabBars.GetByKey(ImGui::GetIDWithSeed("##profiler_tabs", nullptr, dock->ID));
    ASSERT_NE(tabs, nullptr) << "the profiler has no tabs";
    ASSERT_EQ(tabs->Tabs.Size, 3) << "Performance, Visibility and Memory";
    const ImGuiTabItem &memory = tabs->Tabs[2];
    input.click(ImVec2(tabs->BarRect.Min.x + memory.Offset + memory.Width * 0.5F, tabs->BarRect.GetCenter().y));
    input.frames(2);

    const ImGuiWindow *rows = activeChildWindow("##studio_profiler", "##memory_rows");
    ASSERT_NE(rows, nullptr) << "the press on Memory did not show it";
    const ImGuiTable *table = ImGui::TableFindByID(ImGui::GetIDWithSeed("##memory", nullptr, rows->ID));
    ASSERT_NE(table, nullptr) << "the Memory tab lists nothing";
    const bool budget = engine.feedback.memory.cardBudget > 0U;
    EXPECT_EQ(table->CurrentRow + 1, budget ? 4 : 3);
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// Rust's QUALITY row: a press on Low sets its knobs, an edit shows Custom, which no press picks, and High is the defaults.
TEST(Integration, AQualityPresetPressSetsItsKnobsAndAnEditIsCustom)
{
    SKIP_WITHOUT_GPU();

    EditorSession session;
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    auto &settings = engine.settings;
    const auto preset = [&settings] { return Kataglyphis::matchingQualityPreset(settings.renderer, settings.scene); };
    ASSERT_EQ(preset(), 2U) << "the editor does not start at High";

    const std::optional<ImVec2> renderer_row = point_at_outliner_row(input, "Renderer");
    ASSERT_TRUE(renderer_row.has_value()) << "no point of the scene dock hovers the outliner's Renderer row";
    input.click(*renderer_row);
    input.frames(2);
    const ImGuiWindow *body = activeChildWindow("##studio_inspector", "##inspector_body");
    ASSERT_NE(body, nullptr) << "the inspector drew no tab body";
    // beginStudioProperties' table pushes its id, the segmented row its own, each segment its index.
    const ImGuiID quality = ImGui::GetIDWithSeed("##quality", nullptr, body->ID);
    const ImGuiTable *table = ImGui::TableFindByID(quality);
    ASSERT_NE(table, nullptr) << "the Renderer tab has no QUALITY row";
    const ImGuiID row = ImGui::GetIDWithSeed("##quality_preset", nullptr, quality);
    const float left = table->Columns[1].WorkMinX;
    const float width = table->Columns[1].WorkMaxX - left;
    // Low, Medium, High, Ultra and Custom share the row.
    const auto segment_x = [&](int index) { return left + width * (static_cast<float>(index) + 0.5F) / 5.0F; };
    const std::optional<ImVec2> low =
      input.pointAtOnVertical(ImGui::GetIDWithSeed(0, row), body->InnerClipRect, segment_x(0));
    ASSERT_TRUE(low.has_value()) << "the QUALITY row has no Low segment";

    input.click(*low);
    input.frames(2);
    EXPECT_EQ(ImGui::GetCurrentContext()->LastActiveId, ImGui::GetIDWithSeed(0, row)) << "the click reached no segment";
    EXPECT_EQ(preset(), 0U) << "the press on Low did not set Low's knobs";
    EXPECT_EQ(settings.renderer.rasterizationMode, RasterizationMode::Deferred);
    EXPECT_TRUE(settings.renderer.render_scale_auto);
    EXPECT_EQ(settings.scene.num_shadow_cascades, 1);
    ASSERT_FALSE(engine.renderer->hasDeviceLost()) << "the rebuilt cascades lost the device";

    settings.renderer.bloom_strength = 0.3F;
    input.frames(1);
    EXPECT_EQ(preset(), std::nullopt) << "an edit of Low's bloom is not Custom";
    input.click(ImVec2(segment_x(4), low->y));
    input.frames(1);
    EXPECT_NE(ImGui::GetCurrentContext()->LastActiveId, ImGui::GetIDWithSeed(4, row)) << "Custom took a press";
    EXPECT_EQ(settings.renderer.bloom_strength, 0.3F) << "a press on Custom changed a knob";

    const std::optional<ImVec2> high =
      input.pointAtOnVertical(ImGui::GetIDWithSeed(2, row), body->InnerClipRect, segment_x(2));
    ASSERT_TRUE(high.has_value()) << "the QUALITY row has no High segment";
    input.click(*high);
    input.frames(2);
    EXPECT_EQ(preset(), 2U);
    const Kataglyphis::RenderSettings defaults{};
    EXPECT_EQ(settings.renderer.rasterizationMode, defaults.renderer.rasterizationMode);
    EXPECT_EQ(settings.renderer.bloom_strength, defaults.renderer.bloom_strength);
    EXPECT_EQ(settings.renderer.render_scale, defaults.renderer.render_scale);
    EXPECT_EQ(settings.renderer.render_scale_auto, defaults.renderer.render_scale_auto);
    EXPECT_EQ(settings.scene.shadow_map_res_index, defaults.scene.shadow_map_res_index);
    EXPECT_EQ(settings.scene.num_shadow_cascades, defaults.scene.num_shadow_cascades);
    EXPECT_EQ(settings.scene.pcf_radius, defaults.scene.pcf_radius);
    EXPECT_EQ(settings.scene.soft_shadow_edges, defaults.scene.soft_shadow_edges);
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// View > Inspector closes the dock, which hands the scene its width; any outliner row brings the inspector back.
TEST(Integration, ViewMenuClosesTheInspectorAndAnOutlinerRowReopensIt)
{
    SKIP_WITHOUT_GPU();

    EditorSession session;
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    const auto &viewport = engine.settings.renderer.scene_viewport;
    ASSERT_LT(viewport.x1, 1.0F) << "the inspector dock must cover the image's right edge at startup";

    ASSERT_TRUE(click_menu_item(input, "View", "Inspector")) << "the View menu shows no Inspector item";
    input.frames(1);
    EXPECT_FLOAT_EQ(viewport.x1, 1.0F) << "View > Inspector left the inspector dock open";

    const std::optional<ImVec2> sun_row = point_at_outliner_row(input, "Sun");
    ASSERT_TRUE(sun_row.has_value()) << "no point of the scene dock hovers the outliner's Sun row";
    input.click(*sun_row);
    input.frames(1);
    EXPECT_LT(viewport.x1, 1.0F) << "selecting an outliner row did not bring the inspector back";
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// The eye is a button inside the Skybox row, so the row's own selectable must not take its press.
TEST(Integration, OutlinerEyeTogglesTheSkybox)
{
    SKIP_WITHOUT_GPU();

    EditorSession session;
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    auto &scene_vars = engine.settings.scene;
    ASSERT_TRUE(scene_vars.skybox_enabled) << "the skybox must show at startup";

    const ImGuiWindow *dock = scene_dock();
    ASSERT_NE(dock, nullptr) << "the editor drew no scene dock";
    const ImGuiID eye = ImGui::GetIDWithSeed("##visible", nullptr, ImGui::GetIDWithSeed("Skybox", nullptr, dock->ID));
    // listRow centres the eye's glyph a frame padding and half a glyph inside the row's right end.
    const float eye_x = dock->WorkRect.Max.x - ImGui::GetStyle().FramePadding.x - ImGui::GetFontSize() * 0.5F;
    const std::optional<ImVec2> eye_point = input.pointAtOnVertical(eye, dock->InnerClipRect, eye_x);
    ASSERT_TRUE(eye_point.has_value()) << "no point of the scene dock hovers the Skybox row's eye";

    input.click(*eye_point);
    input.frames(1);
    EXPECT_FALSE(scene_vars.skybox_enabled) << "the eye did not hide the skybox";
    input.click(*eye_point);
    input.frames(1);
    EXPECT_TRUE(scene_vars.skybox_enabled) << "a second press did not show the skybox again";
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// F1 hides the editor, which gives the scene the whole image, and brings it back, as the status bar says.
TEST(Integration, F1HidesAndRestoresTheEditor)
{
    SKIP_WITHOUT_GPU();

    EditorSession session;
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    const auto &viewport = engine.settings.renderer.scene_viewport;
    ASSERT_FALSE(shows_the_whole_image(viewport)) << "the editor's bars must inset the scene at startup";

    input.pressKey(GLFW_KEY_F1);
    input.frames(1);
    EXPECT_FALSE(engine.gui->isOverlayVisible()) << "F1 did not hide the editor";
    EXPECT_TRUE(shows_the_whole_image(viewport)) << "the hidden editor still insets the scene";

    input.pressKey(GLFW_KEY_F1);
    input.frames(1);
    EXPECT_TRUE(engine.gui->isOverlayVisible()) << "a second F1 did not bring the editor back";
    EXPECT_FALSE(shows_the_whole_image(viewport)) << "the restored editor does not inset the scene";
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// F5 asks for a shader reload in every build, not only Debug (owner 2026-11-19); the Release commit suites run this.
TEST(Integration, F5RequestsAShaderReload)
{
    SKIP_WITHOUT_GPU();

    EditorSession session;
    auto &engine = session.engine;
    // The renderer spends the request in the frame that raised it, so it is read between the editor and the renderer.
    int requests = 0;
    const auto frame = [&engine, &requests] {
        glfwPollEvents();
        engine.gui->render();
        if (engine.settings.renderer.shader_hot_reload_triggered) { ++requests; }
        engine.renderer->updateStateDueToUserInput(engine.settings, engine.feedback);
        Kataglyphis::applyRendererFeedback(engine.settings, engine.feedback);
        engine.renderer->updateUniforms(engine.scene.get(), engine.camera.get(), engine.settings);
        engine.renderer->drawFrame(engine.settings, engine.feedback);
    };
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    input.drawWith(frame);

    input.frames(2);
    ASSERT_EQ(requests, 0) << "a shader reload was requested before any key";
    input.pressKey(GLFW_KEY_F5);
    EXPECT_EQ(requests, 1) << "F5 did not ask the renderer to reload the shaders";
    EXPECT_FALSE(engine.settings.renderer.shader_hot_reload_triggered) << "the renderer did not spend the request";
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// F12 with the editor up renders the shot the hidden editor does: the full-frame camera the docks never move, no editor.
TEST(Integration, F12RendersTheShotWithoutTheEditorOrItsViewport)
{
    SKIP_WITHOUT_GPU();

    EditorSession session(RIG_MODEL);
    auto &engine = session.engine;
    auto &input = session.input;
    SKIP_WITHOUT_FRAME_CAPTURE(*engine.renderer);
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    ASSERT_EQ(engine.scene->getModelCount(), 1U) << "the rig did not load";
    ASSERT_FALSE(shows_the_whole_image(engine.settings.renderer.scene_viewport))
      << "the docks leave the scene the whole image, so the shot proves nothing";
    const ScopedTempDir dir("f12-editor");
    ASSERT_FALSE(dir.path().empty());

    // The window's frame with the editor, before the shot and after it.
    uint32_t width = 0;
    uint32_t height = 0;
    engine.renderer->requestFrameCapture();
    engine.frame();
    const std::vector<uint8_t> before = engine.renderer->takeCapturedFrame(width, height);
    ASSERT_EQ(before.size(), static_cast<size_t>(width) * height * 4U);

    const auto shoot = [&](const char *folder) {
        engine.renderer->setScreenshotDirectory(dir.path() / folder);
        input.pressKey(GLFW_KEY_F12);
        engine.frame();
        engine.frame();
        EXPECT_FALSE(engine.renderer->isScreenshotPending()) << folder << ": the request was not rendered";
        engine.renderer->waitForScreenshots();
    };
    shoot("docked");
    engine.renderer->requestFrameCapture();
    engine.frame();
    const std::vector<uint8_t> after = engine.renderer->takeCapturedFrame(width, height);
    ASSERT_EQ(after.size(), before.size());
    // The scene's part of the window: the docks show the frame time, which the shot's frame raises.
    const auto &viewport = engine.settings.renderer.scene_viewport;
    const auto edge = [](float fraction, uint32_t size) {
        return static_cast<uint32_t>(fraction * static_cast<float>(size));
    };
    const uint32_t margin = 12U;
    size_t compared = 0;
    size_t moved = 0;
    for (uint32_t y = edge(viewport.y0, height) + margin; y + margin < edge(viewport.y1, height); ++y) {
        for (uint32_t x = edge(viewport.x0, width) + margin; x + margin < edge(viewport.x1, width); ++x) {
            const size_t pixel = (static_cast<size_t>(y) * width + x) * 4U;
            for (size_t channel = 0; channel < 3U; ++channel) {
                ++compared;
                if (std::abs(static_cast<int>(after[pixel + channel]) - static_cast<int>(before[pixel + channel]))
                    > 2) {
                    ++moved;
                }
            }
        }
    }
    ASSERT_GT(compared, 0U);
    EXPECT_LE(moved, compared / 1000U) << moved << " of " << compared << " scene channels changed across the shot";

    engine.gui->setOverlayVisible(false);
    input.frames(2);
    ASSERT_TRUE(shows_the_whole_image(engine.settings.renderer.scene_viewport));
    shoot("hidden");
    engine.gui->setOverlayVisible(true);
    ASSERT_FALSE(engine.renderer->hasDeviceLost());

    std::array<std::vector<stbi_uc>, 2> shots;
    for (std::size_t index = 0; index < shots.size(); ++index) {
        const std::filesystem::path path = dir.path() / (index == 0 ? "docked" : "hidden") / "screenshot-000.png";
        int png_width = 0;
        int png_height = 0;
        int channels = 0;
        stbi_uc *png = stbi_load(path.string().c_str(), &png_width, &png_height, &channels, STBI_rgb_alpha);
        ASSERT_NE(png, nullptr) << path.string() << " is missing or no PNG";
        EXPECT_EQ(png_width, 1920);
        EXPECT_EQ(png_height, 1080);
        shots[index].assign(png, png + static_cast<std::ptrdiff_t>(png_width) * png_height * 4);
        stbi_image_free(png);
    }
    ASSERT_EQ(shots[0].size(), shots[1].size());
    size_t off = 0;
    for (size_t i = 0; i < shots[0].size(); ++i) {
        if (std::abs(static_cast<int>(shots[0][i]) - static_cast<int>(shots[1][i])) > 2) { ++off; }
    }
    EXPECT_LE(off, shots[0].size() / 1000U)
      << off << " channels differ: the docked shot drew the editor, or took the projection the docks centre";
}

// A dropped model replaces the scene through the asynchronous load, while the old one draws; a bad drop keeps it.
TEST(Integration, ADroppedModelReplacesTheSceneThroughTheAsynchronousLoad)
{
    SKIP_WITHOUT_GPU();

    EditorSession session(RIG_MODEL);
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    ASSERT_EQ(engine.scene->getLoadedModelPath(), RIG_MODEL) << "the rig did not load";
    const std::filesystem::path card = sceneConfig::resolveModelPath(CARD_MODEL);
    ASSERT_TRUE(std::filesystem::exists(card)) << card.string();
    const int card_row = sceneConfig::modelIndexOf(sceneConfig::getAvailableModelPaths(), CARD_MODEL);
    ASSERT_GE(card_row, 0) << CARD_MODEL << " is not in the model library";

    // The last model of a drop wins; a file that is no model is passed over.
    const std::string card_path = card.string();
    const std::array<const char *, 2> dropped{ "notes.txt", card_path.c_str() };
    input.drop(dropped);
    EXPECT_TRUE(engine.renderer->isModelLoadPending()) << "the drop started no asynchronous load";
    EXPECT_EQ(engine.scene->getLoadedModelPath(), RIG_MODEL) << "the rig must draw until the card is in";
    engine.waitForModel();
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    EXPECT_EQ(engine.scene->getModelCount(), 1U) << "the drop added the card instead of replacing the rig";
    EXPECT_EQ(
      sceneConfig::modelIndexOf(std::array<std::string, 1>{ CARD_MODEL }, engine.scene->getLoadedModelPath()), 0)
      << "loaded " << engine.scene->getLoadedModelPath() << ", not the library's path of the card";
    input.frames(1);
    EXPECT_EQ(engine.settings.scene.selected_model_index, card_row) << "the library does not mark the dropped card";

    const ScopedTempDir dir("drop-missing");
    ASSERT_FALSE(dir.path().empty());
    const std::string missing = (dir.path() / "gone.gltf").string();
    const std::array<const char *, 1> gone{ missing.c_str() };
    input.drop(gone);
    engine.waitForModel();
    EXPECT_EQ(engine.scene->getModelCount(), 1U) << "a drop that does not load emptied the scene";
    EXPECT_EQ(
      sceneConfig::modelIndexOf(std::array<std::string, 1>{ CARD_MODEL }, engine.scene->getLoadedModelPath()), 0);
    ASSERT_FALSE(engine.renderer->hasDeviceLost());

    // No ANSI code page holds the emoji: a Windows narrow path aborted on it; a UTF-8 file system loads it.
    const std::filesystem::path odd = dir.path() / std::filesystem::path(u8"card-\U0001F600.gltf");
    std::error_code error;
    ASSERT_TRUE(std::filesystem::copy_file(card, odd, error)) << error.message();
    const std::optional<std::string> narrow = Kataglyphis::Shared::narrowPath(odd);
    const std::string odd_utf8 = Kataglyphis::Shared::utf8PathText(odd);
    const std::array<const char *, 1> odd_drop{ odd_utf8.c_str() };
    input.drop(odd_drop);
    engine.waitForModel();
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    EXPECT_EQ(engine.scene->getModelCount(), 1U);
    if (narrow.has_value()) {
        EXPECT_TRUE(std::filesystem::equivalent(std::filesystem::path(engine.scene->getLoadedModelPath()), odd, error))
          << "loaded " << engine.scene->getLoadedModelPath() << ", not the emoji-named card";
    } else {
        EXPECT_EQ(
          sceneConfig::modelIndexOf(std::array<std::string, 1>{ CARD_MODEL }, engine.scene->getLoadedModelPath()), 0)
          << "a name the code page cannot hold replaced the scene";
    }
}

// A library pick emptied the scene and loaded in its frame; it now replaces it on the worker, as a drop does.
TEST(Integration, ALibraryPickKeepsTheSceneDrawingUntilItsModelLands)
{
    SKIP_WITHOUT_GPU();

    EditorSession session(RIG_MODEL);
    auto &engine = session.engine;
    ASSERT_EQ(engine.scene->getLoadedModelPath(), RIG_MODEL) << "the rig did not load";
    const int card_row = sceneConfig::modelIndexOf(sceneConfig::getAvailableModelPaths(), CARD_MODEL);
    ASSERT_GE(card_row, 0) << CARD_MODEL << " is not in the model library";

    // The flags the library's Load button sets.
    engine.settings.scene.selected_model_index = card_row;
    engine.settings.scene.model_reload_requested = true;
    engine.frame();
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    EXPECT_TRUE(engine.renderer->isModelLoadPending()) << "the pick loaded on the frame thread";
    EXPECT_EQ(engine.scene->getModelCount(), 1U) << "the pick emptied the scene before its model landed";
    EXPECT_EQ(engine.scene->getLoadedModelPath(), RIG_MODEL) << "the rig must draw until the card is in";

    engine.waitForModel();
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    EXPECT_EQ(engine.scene->getModelCount(), 1U) << "the pick added the card instead of replacing the rig";
    EXPECT_EQ(
      sceneConfig::modelIndexOf(std::array<std::string, 1>{ CARD_MODEL }, engine.scene->getLoadedModelPath()), 0)
      << "loaded " << engine.scene->getLoadedModelPath() << ", not the picked card";
}

// A library pick joined a running parse on the frame thread, which froze the window until the parse ended.
TEST(Integration, ALibraryPickDuringAParseWaitsWithoutBlockingTheFrame)
{
    SKIP_WITHOUT_GPU();

    const ScopedTempDir dir("pick-during-parse");
    ASSERT_FALSE(dir.path().empty());
    // Tens of megabytes of triangles, so the startup parse outlasts the pick's frame by far.
    const std::filesystem::path big = dir.path() / "big.obj";
    {
        constexpr int kSide = 900;
        std::string text = "vn 0 0 1\n";
        for (int y = 0; y < kSide; ++y) {
            for (int x = 0; x < kSide; ++x) { text += "v " + std::to_string(x) + ' ' + std::to_string(y) + " 0\n"; }
        }
        for (int y = 0; y + 1 < kSide; ++y) {
            for (int x = 0; x + 1 < kSide; ++x) {
                const std::string corner = std::to_string(y * kSide + x + 1);
                const std::string right = std::to_string(y * kSide + x + 2);
                const std::string up = std::to_string((y + 1) * kSide + x + 1);
                text += "f " + corner + "//1 " + right + "//1 " + up + "//1\n";
            }
        }
        std::ofstream out(big, std::ios::binary | std::ios::trunc);
        out << text;
        ASSERT_TRUE(static_cast<bool>(out)) << "could not write " << big.string();
    }
    const int row = rig_row();
    ASSERT_GE(row, 0) << RIG_MODEL << " is not in the model library";

    const std::string big_path = big.string();
    const ScopedEnvVar startup("KATAGLYPHIS_MODEL_OVERRIDE", big_path.c_str());
    EditorEngine engine;
    ASSERT_TRUE(engine.renderer->isModelLoadPending()) << "the startup parse did not start";

    // The flags the library's Load button sets.
    engine.settings.scene.selected_model_index = row;
    engine.settings.scene.model_reload_requested = true;
    const auto before = std::chrono::steady_clock::now();
    engine.frame();
    const double frame_ms =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - before).count();
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    GTEST_LOG_(INFO) << "the pick's frame took " << frame_ms << " ms";

    ASSERT_TRUE(engine.scene->queuedModelReplace().has_value())
      << "the pick did not wait for the running parse: the frame joined it, or big.obj parsed within " << frame_ms
      << " ms and needs more triangles";
    EXPECT_EQ(*engine.scene->queuedModelReplace(), sceneConfig::getAvailableModelPaths()[static_cast<size_t>(row)]);
    EXPECT_TRUE(engine.renderer->isModelLoadPending());
    EXPECT_EQ(engine.scene->getModelCount(), 0U) << "the startup model landed in the pick's frame";

    engine.waitForModel();
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    ASSERT_EQ(engine.scene->getModelCount(), 1U) << "the picked rig did not load";
    EXPECT_TRUE(engine.scene->getLoadedModelPath().ends_with("shadow_rig.obj"))
      << "the startup parse the pick superseded landed: " << engine.scene->getLoadedModelPath();
}

// The library lists what one scan found per process, so a row no scan finds is listed by hand for one test.
class ScopedLibraryRow
{
  public:
    explicit ScopedLibraryRow(std::string path)
      : path_(std::move(path)), row_(sceneConfig::addModelRowForTesting(path_))
    {}
    ScopedLibraryRow(const ScopedLibraryRow &) = delete;
    ScopedLibraryRow &operator=(const ScopedLibraryRow &) = delete;
    ~ScopedLibraryRow() { sceneConfig::removeModelRowForTesting(path_); }
    [[nodiscard]] int row() const { return row_; }

  private:
    std::string path_;
    int row_;
};

// A pick that does not load kept the scene only in Scene's own suite; the renderer must keep drawing it too.
TEST(Integration, ALibraryPickThatFailsToLoadKeepsTheSceneDrawing)
{
    SKIP_WITHOUT_GPU();

    const ScopedTempDir dir("broken-pick");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path broken = dir.path() / "broken.gltf";
    {
        std::ofstream out(broken, std::ios::binary | std::ios::trunc);
        out << "{ \"asset\": not a glTF";
        ASSERT_TRUE(static_cast<bool>(out)) << "could not write " << broken.string();
    }
    EditorSession session(RIG_MODEL);
    auto &engine = session.engine;
    ASSERT_EQ(engine.scene->getLoadedModelPath(), RIG_MODEL) << "the rig did not load";
    const std::string credit = engine.feedback.loadedModelCredit;
    const ScopedLibraryRow library_row(broken.string());
    ASSERT_GE(library_row.row(), 0);

    // The flags the library's Load button sets.
    engine.settings.scene.selected_model_index = library_row.row();
    engine.settings.scene.model_reload_requested = true;
    engine.frame();
    engine.waitForModel();
    engine.frame();

    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    EXPECT_FALSE(engine.renderer->hasFatalFrameError()) << "a pick that did not load ended the run";
    EXPECT_FALSE(engine.renderer->isModelLoadPending());
    EXPECT_EQ(engine.scene->getModelCount(), 1U) << "the failed pick emptied the scene";
    EXPECT_EQ(engine.scene->getLoadedModelPath(), RIG_MODEL) << "the failed pick dropped the rig's path";
    EXPECT_EQ(engine.feedback.loadedModelCredit, credit) << "the failed pick changed the scene's credit";
    EXPECT_EQ(engine.renderer->retiredSceneResourceCount(), 0U) << "the failed pick retired the scene it keeps";
}

// A library row shows its scene's credit before a load, as OxidANT's does; an OBJ's comes from its ATTRIBUTION.txt.
TEST(Integration, ALibraryRowsTooltipShowsTheCreditBeforeALoad)
{
    SKIP_WITHOUT_GPU();

    const ScopedTempDir dir("library-tooltip");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path model = dir.path() / "triangle.obj";
    {
        std::ofstream out(model, std::ios::binary | std::ios::trunc);
        out << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
        std::ofstream attribution(dir.path() / "ATTRIBUTION.txt", std::ios::binary | std::ios::trunc);
        attribution << "License:     CC BY 4.0\nAttribution: Somebody\n";
        ASSERT_TRUE(static_cast<bool>(out) && static_cast<bool>(attribution)) << "could not write " << dir.path();
    }
    const ScopedLibraryRow library_row(model.string());
    ASSERT_GE(library_row.row(), 0);
    EditorSession session;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";

    const ImGuiWindow *library = activeChildWindow("##studio_scene", "##model_library");
    ASSERT_NE(library, nullptr) << "the scene dock drew no model library";
    const ImGuiID row_id = ImGui::GetIDWithSeed("##row", nullptr, library_row_scope(*library, library_row.row()));
    const ImRect area = library->InnerClipRect;
    ASSERT_TRUE(input.pointAtOnVertical(row_id, area, area.Min.x + area.GetWidth() * 0.3F).has_value())
      << "no point of the library hovers the added row";

    // The tooltip waits for a stationary mouse, then sizes itself to its text a frame later.
    const auto tooltip = [] {
        for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (window->Active && std::string_view(window->Name).starts_with("##Tooltip_")) { return window; }
        }
        return static_cast<ImGuiWindow *>(nullptr);
    };
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (tooltip() == nullptr && std::chrono::steady_clock::now() < deadline) { input.frames(1); }
    input.frames(2);
    const ImGuiWindow *shown = tooltip();
    ASSERT_NE(shown, nullptr) << "hovering the row showed no tooltip";
    const std::string expected = model.string() + "\nSomebody, CC BY 4.0\nDouble-click to load";
    const ImVec2 text = ImGui::CalcTextSize(expected.c_str());
    EXPECT_NEAR(shown->ContentSize.x, text.x, 1.0F) << "the tooltip is not as wide as " << expected;
    EXPECT_NEAR(shown->ContentSize.y, text.y, 1.0F) << "the tooltip does not hold the path, the credit and the hint";
}

namespace {

// Replaces the rig through the library row `row` and checks the old scene lives until its frames in flight retire.
void expect_replace_outlives_frames_in_flight(int row, bool reallocates_cubes)
{
    EditorSession session(RIG_MODEL);
    auto &engine = session.engine;
    ASSERT_EQ(engine.scene->getLoadedModelPath(), RIG_MODEL) << "the rig did not load";
    ASSERT_EQ(engine.scene->getModelCount(), 1U);
    const std::weak_ptr<Kataglyphis::Model> rig = engine.scene->get_model_list().front();
    const auto rig_cubes = engine.renderer->punctualShadowCubes();
    // A device without cube arrays keeps none, and only the models' lifetimes are checked.
    const bool has_cubes = !rig_cubes.expired();

    engine.settings.scene.selected_model_index = row;
    engine.settings.scene.model_reload_requested = true;
    const std::uint64_t drains = engine.renderer->deviceIdleWaitCount();
    // renderEditorFrame split at the load: the replace lands in updateStateDueToUserInput, before its frame's fence wait.
    bool landed = false;
    constexpr int kMaxFrames = 600;
    for (int frame = 0; frame < kMaxFrames && !landed; ++frame) {
        glfwPollEvents();
        engine.gui->render();
        engine.renderer->updateStateDueToUserInput(engine.settings, engine.feedback);
        landed = engine.scene->getLoadedModelPath() != RIG_MODEL;
        if (landed) {
            const std::shared_ptr<Kataglyphis::Model> held = rig.lock();
            ASSERT_NE(held, nullptr) << "the replace freed the rig while frames in flight still drew it";
            EXPECT_GT(held->getMeshCount(), 0U) << "the replace released the rig's buffers before its frames retired";
            EXPECT_GE(engine.renderer->retiredSceneResourceCount(), 1U);
            EXPECT_EQ(engine.renderer->deviceIdleWaitCount(), drains) << "the replace drained the device";
            if (has_cubes) {
                EXPECT_FALSE(rig_cubes.expired()) << "the replace freed the cubes frames in flight still sampled";
                EXPECT_EQ(engine.renderer->punctualShadowCubes().lock() != rig_cubes.lock(), reallocates_cubes)
                  << "the replace did not take the punctual cube path this case is for";
            }
        }
        applyRendererFeedback(engine.settings, engine.feedback);
        engine.renderer->updateUniforms(engine.scene.get(), engine.camera.get(), engine.settings);
        engine.renderer->drawFrame(engine.settings, engine.feedback);
    }
    ASSERT_TRUE(landed) << "the pick never replaced the rig";
    ASSERT_FALSE(engine.renderer->hasDeviceLost());

    // Every frame waits for its slot's last fence before it records, so the frames before the replace end within these.
    for (int frame = 0; frame <= Kataglyphis::MAX_FRAME_DRAWS; ++frame) { engine.frame(); }
    EXPECT_TRUE(rig.expired()) << "the rig was never released";
    if (has_cubes && reallocates_cubes) {
        EXPECT_TRUE(rig_cubes.expired()) << "the replaced cubes were never released";
    }
    EXPECT_EQ(engine.renderer->retiredSceneResourceCount(), 0U)
      << "a retired resource outlived every frame that drew it";
    EXPECT_EQ(engine.renderer->deviceIdleWaitCount(), drains) << "the frames after the replace drained the device";
}

}// namespace

// A replace drained the device before it freed the old models, and again when the shadowed lights changed the cubes.
TEST(Integration, AReplacedModelOutlivesTheFramesInFlightThatDrewIt)
{
    SKIP_WITHOUT_GPU();

    const int card_row = sceneConfig::modelIndexOf(sceneConfig::getAvailableModelPaths(), CARD_MODEL);
    ASSERT_GE(card_row, 0) << CARD_MODEL << " is not in the model library";
    {
        SCOPED_TRACE("the card keeps the rig's placeholder cubes");
        expect_replace_outlives_frames_in_flight(card_row, false);
    }
    // Two shadowed lights over the rig's none: the 1x1 placeholder becomes two 512 cubes.
    const ScopedLibraryRow lit_row(Kataglyphis::TestSupport::oxidantGltfFixture("point_light.gltf"));
    ASSERT_GE(lit_row.row(), 0);
    {
        SCOPED_TRACE("the lit plane reallocates the cubes");
        expect_replace_outlives_frames_in_flight(lit_row.row(), true);
    }
}

// The Camera tab's Fly speed is how far W travels a second: a press on its fill sets it, the renderer the camera's.
TEST(Integration, TheFlySpeedSetsTheCamerasTravelPerSecond)
{
    SKIP_WITHOUT_GPU();

    EditorSession session;
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    const std::optional<ImVec2> camera_row = point_at_outliner_row(input, "Camera");
    ASSERT_TRUE(camera_row.has_value()) << "no point of the scene dock hovers the outliner's Camera row";
    input.click(*camera_row);
    input.frames(2);
    const ImGuiWindow *body = activeChildWindow("##studio_inspector", "##inspector_body");
    ASSERT_NE(body, nullptr) << "the inspector drew no tab body";
    // beginStudioProperties' table pushes its id; the slider fills the value column.
    const ImGuiID lens = ImGui::GetIDWithSeed("##lens", nullptr, body->ID);
    const ImGuiTable *table = ImGui::TableFindByID(lens);
    ASSERT_NE(table, nullptr) << "the Camera row did not open the Camera tab";
    const float left = table->Columns[1].WorkMinX;
    const float right = table->Columns[1].WorkMaxX;
    const std::optional<ImVec2> on_slider =
      input.pointAtOnVertical(ImGui::GetIDWithSeed("##fly_speed", nullptr, lens), body->InnerClipRect, right - 4.0F);
    ASSERT_TRUE(on_slider.has_value()) << "the Camera tab has no Fly speed slider";

    std::array<bool, GLFW_KEY_LAST + 1> keys{};
    keys[GLFW_KEY_W] = true;
    for (const float wanted : { 40.0F, 0.25F }) {
        const float fill = std::log(wanted / kMinCameraFlySpeed) / std::log(kMaxCameraFlySpeed / kMinCameraFlySpeed);
        input.click(ImVec2(left + fill * (right - left), on_slider->y));
        engine.frame();
        const float speed = engine.settings.scene.camera_fly_speed;
        EXPECT_NEAR(std::log(speed / wanted), 0.0F, std::log(1.25F))
          << "a press where the fill of " << wanted << " ends set " << speed;
        EXPECT_FLOAT_EQ(engine.camera->get_movement_speed(), speed);
        const glm::vec3 start = engine.camera->get_camera_position();
        engine.camera->key_control(keys, 0.5F);
        EXPECT_NEAR(glm::length(engine.camera->get_camera_position() - start), speed * 0.5F, speed * 1e-4F);
    }
    // A value no slider sets, as from a config, flies at the default.
    engine.settings.scene.camera_fly_speed = std::nanf("");
    engine.frame();
    EXPECT_FLOAT_EQ(engine.camera->get_movement_speed(), kDefaultCameraFlySpeed);
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// Rust's Frame the scene: the Camera tab's button restores the start view, its lens, fly speed and orbit too.
TEST(Integration, FrameTheSceneReturnsToTheStartViewAndRefitsTheFlySpeed)
{
    SKIP_WITHOUT_GPU();

    const ScopedTempDir dir("frame-the-scene");
    ASSERT_FALSE(dir.path().empty());
    // An 8 km ground, which the fixed pose would see only through a far plane past 50 000 near planes: bounds-framed.
    const std::filesystem::path ground = dir.path() / "ground.obj";
    {
        std::ofstream out(ground, std::ios::binary | std::ios::trunc);
        out << "v -4000 0 -4000\nv 4000 0 -4000\nv 4000 0 4000\nv -4000 0 4000\nvn 0 1 0\n"
               "f 1//1 3//1 2//1\nf 1//1 4//1 3//1\n";
        ASSERT_TRUE(static_cast<bool>(out)) << "could not write " << ground.string();
    }
    const std::string ground_path = ground.string();
    // The rig is one the fixed pose sees, so its start view is that pose, fly speed and all.
    for (const std::string &model : { ground_path, std::string(RIG_MODEL) }) {
        SCOPED_TRACE(model);
        EditorSession session(model.c_str());
        auto &engine = session.engine;
        auto &input = session.input;
        ASSERT_EQ(engine.scene->getModelCount(), 1U) << "the model did not load";
        const Kataglyphis::CameraPose &fixed = engine.camera->fixed_pose();
        const Kataglyphis::SceneFraming framing =
          Kataglyphis::frameScene(engine.scene->getLoadedModelMetadata(), fixed);
        ASSERT_EQ(framing.framed, model == ground_path);
        // Rust's bounds framing for the ground, the fixed pose for the rig.
        const Kataglyphis::CameraPose start = framing.framed ? framing.pose : fixed;
        Camera expected;
        expected.apply_pose(start);
        const Kataglyphis::OrbitReach reach =
          Kataglyphis::orbitReach(start, engine.scene->getLoadedModelMetadata().bounds);

        // Flown away, zoomed in, faster and wider than the start view.
        engine.settings.scene.camera_fly_speed = start.movementSpeed * 7.0F;
        engine.settings.scene.camera_fov = 70.0F;
        engine.camera->set_camera_position(start.eye + glm::vec3(5.0F, 7.0F, 9.0F));
        engine.camera->set_orientation(start.yaw + 40.0F, 20.0F);
        engine.camera->zoom_control(3.0F);
        ASSERT_LT(engine.camera->get_orbit().radius, reach.radius) << "the wheel did not zoom in";
        engine.frame();

        const std::optional<ImVec2> camera_row = point_at_outliner_row(input, "Camera");
        ASSERT_TRUE(camera_row.has_value()) << "no point of the scene dock hovers the outliner's Camera row";
        input.click(*camera_row);
        input.frames(2);
        const ImGuiWindow *body = activeChildWindow("##studio_inspector", "##inspector_body");
        ASSERT_NE(body, nullptr) << "the inspector drew no tab body";
        const ImRect &area = body->InnerClipRect;
        const std::optional<ImVec2> on_button =
          input.pointAtOnVertical(ImGui::GetIDWithSeed("Frame the scene", nullptr, body->ID), area, area.GetCenter().x);
        ASSERT_TRUE(on_button.has_value()) << "the Camera tab has no Frame the scene button";
        input.click(*on_button);
        input.frames(1);
        ASSERT_FALSE(engine.renderer->hasDeviceLost());

        const float tolerance = 1e-4F * std::max(1.0F, glm::length(start.eye));
        EXPECT_NEAR(glm::distance(engine.camera->get_camera_position(), start.eye), 0.0F, tolerance);
        EXPECT_NEAR(glm::dot(engine.camera->get_camera_direction(), expected.get_camera_direction()), 1.0F, 1e-5F);
        EXPECT_FLOAT_EQ(engine.camera->get_near_plane(), start.nearPlane);
        EXPECT_FLOAT_EQ(engine.camera->get_far_plane(), start.farPlane);
        EXPECT_FLOAT_EQ(engine.settings.scene.camera_fov, std::clamp(start.fov, kMinCameraFov, kMaxCameraFov));
        EXPECT_FLOAT_EQ(engine.camera->get_fov(), engine.settings.scene.camera_fov);
        EXPECT_FLOAT_EQ(engine.settings.scene.camera_fly_speed, Kataglyphis::cameraFlySpeed(start.movementSpeed))
          << "the Camera tab keeps the flown speed";
        EXPECT_FLOAT_EQ(engine.camera->get_movement_speed(), engine.settings.scene.camera_fly_speed);
        EXPECT_FLOAT_EQ(engine.camera->get_orbit().radius, reach.radius) << "the zoom outlived Frame the scene";
        EXPECT_FLOAT_EQ(engine.camera->get_orbit().radiusMin, reach.radiusMin);
        EXPECT_FLOAT_EQ(engine.camera->get_orbit().radiusMax, reach.radiusMax);
        EXPECT_FALSE(engine.settings.scene.frame_scene_requested) << "the press was not spent";
    }
}

namespace {

// The Camera tab's VIEWS section, whose rows and buttons are found where the last frame drew them.
struct ViewRows
{
    ImGuiInputDriver &input;

    bool open()
    {
        const std::optional<ImVec2> camera_row = point_at_outliner_row(input, "Camera");
        if (!camera_row.has_value()) { return false; }
        input.click(*camera_row);
        input.frames(2);
        return true;
    }

    // A point on the row's name or, with `action`, on its Remove.
    std::optional<ImVec2> row(int index, bool action)
    {
        const ImGuiWindow *body = activeChildWindow("##studio_inspector", "##inspector_body");
        if (body == nullptr) { return std::nullopt; }
        const ImGuiID scope = ImGui::GetIDWithSeed("view", nullptr, ImGui::GetIDWithSeed(index, body->ID));
        const ImRect &area = body->InnerClipRect;
        const float right = body->WorkRect.Max.x - ImGui::GetStyle().FramePadding.x * 2.0F;
        return input.pointAtOnVertical(ImGui::GetIDWithSeed(action ? "Remove" : "##row", nullptr, scope),
          area,
          action ? right : area.Min.x + area.GetWidth() * 0.3F);
    }

    bool press(const char *label, float across)
    {
        const ImGuiWindow *body = activeChildWindow("##studio_inspector", "##inspector_body");
        if (body == nullptr) { return false; }
        const ImRect &area = body->InnerClipRect;
        const std::optional<ImVec2> point = input.pointAtOnVertical(
          ImGui::GetIDWithSeed(label, nullptr, body->ID), area, area.Min.x + area.GetWidth() * across);
        if (!point.has_value()) { return false; }
        input.click(*point);
        input.frames(1);
        return true;
    }
    bool save() { return press("Save this view", 0.25F); }
    bool fly() { return press("Fly through", 0.75F); }
    bool stop() { return press("Stop", 0.75F); }
};

}// namespace

// Rust's VIEWS section, by the mouse: save two views, show the first, fly from it to the second, remove one.
TEST(Integration, TheCameraTabSavesShowsFliesThroughAndRemovesViews)
{
    SKIP_WITHOUT_GPU();

    const ScopedTempDir dir("camera-tab-views");
    ASSERT_FALSE(dir.path().empty());
    EditorSession session(RIG_MODEL);
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    ASSERT_EQ(engine.scene->getLoadedModelPath(), RIG_MODEL) << "the rig did not load";
    engine.renderer->keepViewsIn(dir.path() / "views");
    ViewRows views{ input };
    ASSERT_TRUE(views.open()) << "no point of the scene dock hovers the outliner's Camera row";
    auto &vars = engine.settings.scene;

    const glm::vec3 near_eye(3.0F, 4.0F, 12.0F);
    const glm::vec3 far_eye(-8.0F, 9.0F, 30.0F);
    engine.camera->set_camera_position(near_eye);
    engine.camera->set_orientation(-100.0F, -15.0F);
    // Under the slider's 20: a view takes the lens as it is.
    vars.camera_fov = 12.0F;
    vars.directional_light_direction[0] = 0.75F;
    const float flown_speed = 3.5F;
    vars.camera_fly_speed = flown_speed;
    ASSERT_TRUE(views.save()) << "the Camera tab has no Save this view button";
    ASSERT_EQ(engine.feedback.savedViews.size(), 1U);
    EXPECT_FALSE(engine.feedback.fliesThroughViews);

    engine.camera->set_camera_position(far_eye);
    engine.camera->set_orientation(-60.0F, 10.0F);
    vars.camera_fov = 71.0F;
    vars.directional_light_direction[0] = -0.75F;
    ASSERT_TRUE(views.save());
    ASSERT_EQ(engine.feedback.savedViews.size(), 2U) << "one press saved another number of views";
    // The name the editor shows for the rig, as Rust's library names it.
    const std::filesystem::path file = dir.path() / "views" / "shadowtest-shadow-rig.json";
    EXPECT_TRUE(std::filesystem::exists(file)) << "the views are not in " << file;

    std::optional<ImVec2> point = views.row(0, false);
    ASSERT_TRUE(point.has_value()) << "the first view has no row";
    engine.camera->set_auto_orbit(true);
    input.click(*point);
    input.frames(1);
    EXPECT_EQ(engine.camera->get_camera_position(), near_eye) << "a press on the row did not show its view";
    EXPECT_FLOAT_EQ(engine.camera->get_yaw(), -100.0F);
    EXPECT_FLOAT_EQ(engine.camera->get_pitch(), -15.0F);
    EXPECT_FLOAT_EQ(vars.camera_fov, 12.0F) << "the Field of view slider did not follow";
    EXPECT_FLOAT_EQ(engine.camera->get_fov(), 12.0F);
    EXPECT_FLOAT_EQ(vars.directional_light_direction[0], 0.75F) << "the sun did not follow";
    EXPECT_FALSE(engine.camera->auto_orbit()) << "a shown view spins away";
    EXPECT_FLOAT_EQ(vars.camera_fly_speed, flown_speed) << "the fly speed is no part of a view";
    EXPECT_FLOAT_EQ(engine.camera->get_movement_speed(), flown_speed);

    // The flight's clock starts at its first frame, however long the app ran before.
    engine.settings.time_seconds = 100.0;
    ASSERT_TRUE(views.fly()) << "the Camera tab has no Fly through button";
    EXPECT_TRUE(engine.feedback.fliesThroughViews);
    EXPECT_LT(glm::distance(engine.camera->get_camera_position(), near_eye), 1e-3F);
    engine.settings.time_seconds += 1.5;
    engine.frame();
    EXPECT_TRUE(engine.feedback.fliesThroughViews) << "the flight ended on its own numbers";
    const glm::vec3 middle = engine.camera->get_camera_position();
    EXPECT_GT(glm::distance(middle, near_eye), 1.0F);
    EXPECT_GT(glm::distance(middle, far_eye), 1.0F);
    EXPECT_GT(vars.camera_fov, 13.0F);
    EXPECT_LT(vars.camera_fov, 70.0F);
    // The docks may open and close meanwhile, and frames may share a moment.
    engine.frame();
    EXPECT_TRUE(engine.feedback.fliesThroughViews);
    engine.settings.time_seconds += 60.0;
    engine.frame();
    EXPECT_FALSE(engine.feedback.fliesThroughViews);
    EXPECT_LT(glm::distance(engine.camera->get_camera_position(), far_eye), 1e-3F);
    EXPECT_NEAR(vars.camera_fov, 71.0F, 1e-2F);
    EXPECT_FLOAT_EQ(vars.directional_light_direction[0], 0.75F) << "a flight steers the camera alone";

    ASSERT_TRUE(views.fly());
    ASSERT_TRUE(engine.feedback.fliesThroughViews);
    ASSERT_TRUE(views.stop()) << "no Stop button during a flight";
    EXPECT_FALSE(engine.feedback.fliesThroughViews) << "Stop did not end the flight";

    // The user wins over the flight: a moved camera stays where it was put.
    ASSERT_TRUE(views.fly());
    ASSERT_TRUE(engine.feedback.fliesThroughViews);
    const glm::vec3 dragged(1.0F, 2.0F, 25.0F);
    engine.camera->set_camera_position(dragged);
    engine.settings.time_seconds += 1.0;
    engine.frame();
    EXPECT_FALSE(engine.feedback.fliesThroughViews);
    EXPECT_EQ(engine.camera->get_camera_position(), dragged);

    // The look button ends it while the mouse still stands, before anything has moved.
    ASSERT_TRUE(views.fly());
    ASSERT_TRUE(engine.feedback.fliesThroughViews);
    const int look = Kataglyphis::Frontend::glfwButtonOf(Kataglyphis::Frontend::Control::Look);
    input.press(scene_view_centre(engine), look);
    EXPECT_FALSE(engine.feedback.fliesThroughViews) << "a held look did not end the flight";
    input.release(look);

    point = views.row(0, true);
    ASSERT_TRUE(point.has_value()) << "the first view's row has no Remove";
    input.click(*point);
    input.frames(1);
    ASSERT_EQ(engine.feedback.savedViews.size(), 1U) << "Remove did not take the view out";
    EXPECT_EQ(engine.feedback.savedViews[0].name, "View 2");
    const Kataglyphis::LoadedView kept = Kataglyphis::loadView(file);
    ASSERT_TRUE(kept.view.has_value()) << kept.problem;
    EXPECT_EQ(*kept.view, engine.feedback.savedViews[0]);
    EXPECT_FALSE(engine.renderer->hasDeviceLost());
}

// --view's: it waits for the scene it was saved in, is dropped with one that does not come, and shows once only.
TEST(Integration, AStartViewWaitsForItsSceneAndAnUnreadableFileIsReported)
{
    SKIP_WITHOUT_GPU();

    const ScopedTempDir dir("start-view");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path file = dir.path() / "shadowtest-shadow-rig.json";
    std::ofstream(file) << "{}";
    Kataglyphis::SavedView view;
    view.camera.eye = { 9.0F, 8.0F, 7.0F };
    view.camera.yaw = 20.0F;
    // Straight down, where a view matrix has no up axis: both renderers stop a degree before.
    view.camera.pitch = -90.0F;
    view.camera.fov = 5.0F;
    const glm::vec3 eye(9.0F, 8.0F, 7.0F);

    const ScopedEnvVar startup("KATAGLYPHIS_MODEL_OVERRIDE", RIG_MODEL);
    EditorEngine engine;
    engine.renderer->keepViewsIn(dir.path());
    EXPECT_TRUE(engine.feedback.savedViews.empty());
    engine.renderer->startAtView(view);
    // A scene that is in already would make the wait below prove nothing.
    ASSERT_TRUE(engine.renderer->isModelLoadPending());
    EXPECT_NE(engine.camera->get_camera_position(), eye);
    engine.waitForModel();
    ASSERT_EQ(engine.scene->getModelCount(), 1U) << "the rig did not load";
    EXPECT_EQ(engine.camera->get_camera_position(), eye) << "the load's start view went over the one asked for";
    EXPECT_FLOAT_EQ(engine.camera->get_pitch(), -89.0F);
    EXPECT_FLOAT_EQ(engine.camera->get_fov(), 5.0F) << "a slider's end moved the view's lens";

    // The rig's own file is no view file.
    EXPECT_EQ(engine.feedback.noticeKind, NoticeKind::Error);
    EXPECT_NE(engine.feedback.notice.find(file.filename().string()), std::string::npos) << engine.feedback.notice;

    // The next load starts at its own view again.
    engine.settings.scene.selected_model_index =
      sceneConfig::modelIndexOf(sceneConfig::getAvailableModelPaths(), CARD_MODEL);
    ASSERT_GE(engine.settings.scene.selected_model_index, 0) << CARD_MODEL << " is not in the model library";
    engine.settings.scene.model_reload_requested = true;
    engine.frame();
    engine.waitForModel();
    // A library row comes from a scan, with Windows' separators there.
    ASSERT_EQ(
      sceneConfig::modelIndexOf(std::array<std::string, 1>{ CARD_MODEL }, engine.scene->getLoadedModelPath()), 0)
      << "loaded " << engine.scene->getLoadedModelPath();
    EXPECT_NE(engine.camera->get_camera_position(), eye) << "the start view showed twice";
    EXPECT_TRUE(engine.feedback.savedViews.empty());

    // Its scene does not come.
    const ScopedLibraryRow missing_row((dir.path() / "missing.gltf").string());
    engine.settings.scene.selected_model_index = missing_row.row();
    engine.settings.scene.model_reload_requested = true;
    engine.frame();
    engine.renderer->startAtView(view);
    engine.waitForModel();
    engine.frame();
    EXPECT_NE(engine.camera->get_camera_position(), eye) << "a view of a scene that did not load";
    // Nothing to wait for.
    engine.renderer->startAtView(view);
    engine.frame();
    EXPECT_EQ(engine.camera->get_camera_position(), eye);
    EXPECT_FALSE(engine.renderer->hasDeviceLost());
}

// Rust's PARTICLES section: its buttons add an emitter where the camera looks, choose, step, restart and remove.
TEST(Integration, TheModelTabAddsStepsAndRemovesEmitters)
{
    SKIP_WITHOUT_GPU();

    EditorSession session(RIG_MODEL);
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    draw_as_the_app(session);
    input.frames(1);
    ImGuiWindow *body = activeChildWindow("##studio_inspector", "##inspector_body");
    ASSERT_NE(body, nullptr) << "the inspector drew no tab body";
    const auto press = [&](const char *button) { return press_button(input, body, button); };
    auto &particles = engine.settings.particles;
    ASSERT_EQ(particles.count, 0U);
    EXPECT_FALSE(press("Remove emitter")) << "a scene without an emitter shows one's rows";
    ASSERT_TRUE(press("Add sparks"));
    ASSERT_EQ(particles.count, 1U);
    const glm::vec3 target = engine.camera->get_orbit_target();
    for (int axis = 0; axis < 3; ++axis) {
        EXPECT_NEAR(particles.emitters[0].position[static_cast<std::size_t>(axis)], target[axis], 1e-3F);
    }
    EXPECT_TRUE(particles.emitters[0].additive);
    ASSERT_TRUE(press("Add smoke"));
    ASSERT_EQ(particles.count, 2U);
    EXPECT_FALSE(particles.emitters[1].additive);

    const double before = particles.seconds;
    EXPECT_FALSE(press("Step particles")) << "a running clock offers a step";
    EXPECT_EQ(particles.seconds, before) << "a running clock took a step";
    particles.playing = false;
    ASSERT_TRUE(press("Step particles"));
    EXPECT_DOUBLE_EQ(particles.seconds, before + 1.0 / 60.0);
    ASSERT_TRUE(press("Restart particles"));
    EXPECT_EQ(particles.restarts, 1U);
    // The one added last is the chosen one.
    ASSERT_TRUE(press("Remove emitter"));
    ASSERT_EQ(particles.count, 1U);
    EXPECT_TRUE(particles.emitters[0].additive) << "the wrong one went";
    EXPECT_FALSE(engine.renderer->hasDeviceLost());
}

// Rust's MATERIAL and LIGHTS sections: a click picks what they show, their rows edit it, and undo and reset take it back.
TEST(Integration, TheModelTabEditsThePickedMaterialAndTheScenesLights)
{
    SKIP_WITHOUT_GPU();

    const std::string model = Kataglyphis::TestSupport::oxidantGltfFixture("point_light.gltf");
    EditorSession session(model.c_str());
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    draw_as_the_app(session);
    // The plane lies in y = 0, so a look down at the origin meets it.
    engine.camera->set_camera_position(glm::vec3(0.0F, 4.0F, 4.0F));
    engine.camera->set_orientation(-90.0F, -45.0F);
    input.frames(2);
    ImGuiWindow *body = activeChildWindow("##studio_inspector", "##inspector_body");
    ASSERT_NE(body, nullptr) << "the inspector drew no tab body";
    const Kataglyphis::EditableScene *const scene = engine.feedback.editable.get();
    ASSERT_NE(scene, nullptr) << "the load published nothing to edit";
    ASSERT_EQ(scene->lightCount(), 2U);
    Kataglyphis::SceneEdits &edits = engine.settings.edits;
    EXPECT_FALSE(press_button(input, body, "Reset material")) << "nothing is picked, yet a material shows";

    const auto id_in = [](ImGuiID scope, std::initializer_list<const char *> names) {
        for (const char *name : names) { scope = ImGui::GetIDWithSeed(name, nullptr, scope); }
        return scope;
    };
    // Half way along a slider, which fills its column from end to end.
    const auto press_middle = [&](ImGuiID table_id, const char *row) {
        const ImGuiID slider = id_in(table_id, { row, "##value" });
        const auto found = scroll_to(input, body, slider, body->WorkRect.Max.x - 0.2F * body->WorkRect.GetWidth());
        const ImGuiTable *table = ImGui::TableFindByID(table_id);
        if (!found.has_value() || table == nullptr) { return false; }
        input.click(ImVec2((table->Columns[1].WorkMinX + table->Columns[1].WorkMaxX) * 0.5F, found->y));
        input.frames(2);
        return true;
    };

    input.click(scene_view_centre(engine));
    input.frames(2);
    ASSERT_TRUE(engine.scene->pickedPart().has_value()) << "the click met nothing";
    const ImGuiID material = id_in(ImGui::GetIDWithSeed(0, body->ID), { "##material" });
    ASSERT_TRUE(press_middle(material, "Metallic")) << "the picked part shows no material";
    const auto metallic = [&] {
        const std::vector<Kataglyphis::EditRow> rows = edits.materialRows(*scene, 0);
        const auto row = std::ranges::find(rows, "Metallic", &Kataglyphis::EditRow::label);
        return row != rows.end() ? row->value[0] : -1.0F;
    };
    EXPECT_NEAR(metallic(), 0.5F, 0.05F);
    press_chord(input, ImGuiMod_Ctrl, ImGuiKey_Z);
    EXPECT_FLOAT_EQ(metallic(), 0.0F) << "Ctrl+Z left the edit";
    press_chord(input, ImGuiMod_Ctrl, ImGuiKey_Y);
    EXPECT_NEAR(metallic(), 0.5F, 0.05F);
    ASSERT_TRUE(press_button(input, body, "Reset material"));
    EXPECT_FALSE(edits.isMaterialEdited(0));

    const ImGuiID second = id_in(ImGui::GetIDWithSeed(1, body->ID), { "light_row" });
    // listRow centres the eye's glyph a frame padding and half a glyph inside the row's right end.
    const float eye_x = body->WorkRect.Max.x - ImGui::GetStyle().FramePadding.x - ImGui::GetFontSize() * 0.5F;
    const auto eye = scroll_to(input, body, id_in(second, { "##visible" }), eye_x);
    ASSERT_TRUE(eye.has_value()) << "the second light has no eye";
    input.click(*eye);
    input.frames(1);
    EXPECT_TRUE(edits.isLightOn(0) && !edits.isLightOn(1)) << "the eye did not turn its light off";
    EXPECT_FALSE(press_button(input, body, "Reset light")) << "the first light is the chosen one, and it is unedited";
    const auto row = scroll_to(input, body, id_in(second, { "##row" }), body->WorkRect.GetCenter().x);
    ASSERT_TRUE(row.has_value()) << "the second light has no row";
    input.click(*row);
    input.frames(1);
    const ImGuiID light = id_in(ImGui::GetIDWithSeed(1, body->ID), { "##light" });
    ASSERT_TRUE(press_middle(light, "Range")) << "the chosen light shows no rows";
    EXPECT_NE(edits.lightNumbers(*scene, 1).range, 8.0F) << "the press left the file's range";
    ASSERT_TRUE(press_button(input, body, "Reset light"));
    EXPECT_TRUE(edits == Kataglyphis::SceneEdits()) << "a reset light is on and as its file has it";

    edits.switchLight(*scene, 0, false);
    engine.scene->beginModelReplaceAsync(RIG_MODEL);
    engine.waitForModel();
    input.frames(1);
    EXPECT_TRUE(edits == Kataglyphis::SceneEdits()) << "another scene kept the last one's edits";
    EXPECT_FALSE(press_button(input, body, "Reset light")) << "a scene without lights has a LIGHTS section";
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// Rust's Shines row: the Sun's light goes, and what the other rows hold stays.
TEST(Integration, TheSunTabsSwitchTurnsTheSunOffAndLeavesItsValues)
{
    SKIP_WITHOUT_GPU();

    EditorSession session;
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    const std::optional<ImVec2> sun_row = point_at_outliner_row(input, "Sun");
    ASSERT_TRUE(sun_row.has_value()) << "no point of the scene dock hovers the outliner's Sun row";
    input.click(*sun_row);
    input.frames(2);
    ImGuiWindow *body = activeChildWindow("##studio_inspector", "##inspector_body");
    ASSERT_NE(body, nullptr) << "the inspector drew no tab body";
    const ImGuiID table_id = ImGui::GetIDWithSeed("##sun", nullptr, body->ID);
    const ImGuiTable *table = ImGui::TableFindByID(table_id);
    ASSERT_NE(table, nullptr) << "the Sun tab has no rows";
    const float radiance = engine.settings.scene.directional_light_radiance;
    for (const bool shines : { false, true }) {
        const auto toggle = scroll_to(
          input, body, ImGui::GetIDWithSeed("##shines", nullptr, table_id), table->Columns[1].WorkMinX + 4.0F);
        ASSERT_TRUE(toggle.has_value()) << "the Sun tab has no Shines switch";
        input.click(*toggle);
        input.frames(1);
        EXPECT_EQ(engine.settings.edits.isSunOn(), shines);
        EXPECT_EQ(engine.settings.scene.directional_light_radiance, radiance);
    }
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// Rust's ANIMATION section: a press on a clip starts it anew, and the switch, Time and Speed steer the scene's clock.
TEST(Integration, TheModelTabListsTheClipsAndSteersTheirClock)
{
    SKIP_WITHOUT_GPU();

    const std::string model = Kataglyphis::TestSupport::oxidantGltfFixture("moving_parts.gltf");
    EditorSession session(model.c_str());
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    ASSERT_EQ(engine.feedback.animationClips.size(), 2U) << "the load published no clips";
    Kataglyphis::AnimationClock &clock = engine.settings.scene.animation;
    ASSERT_EQ(clock.clip, 0U);
    ASSERT_TRUE(clock.playing) << "a loaded scene must play";

    const ImGuiWindow *body = activeChildWindow("##studio_inspector", "##inspector_body");
    ASSERT_NE(body, nullptr) << "the inspector drew no tab body";
    const ImRect &area = body->InnerClipRect;
    // The clip's index scopes its row, which listRow then submits as "##row".
    const ImGuiID second_clip =
      ImGui::GetIDWithSeed("##row", nullptr, ImGui::GetIDWithSeed("clip", nullptr, ImGui::GetIDWithSeed(1, body->ID)));
    clock.timeS = 0.5F;
    const std::optional<ImVec2> row = input.pointAtOnVertical(second_clip, area, area.GetCenter().x);
    ASSERT_TRUE(row.has_value()) << "the Model tab lists no second clip";
    input.click(*row);
    input.frames(1);
    EXPECT_EQ(clock.clip, 1U) << "a press on the second clip did not pick it";
    EXPECT_FLOAT_EQ(clock.timeS, 0.0F) << "the picked clip does not start at its beginning";

    // captionLine right-aligns the switch, so it ends where the body's work rect does.
    const ImGuiID playing = ImGui::GetIDWithSeed("##animation_playing", nullptr, body->ID);
    const std::optional<ImVec2> toggle = input.pointAtOnVertical(playing, area, body->WorkRect.Max.x - 4.0F);
    ASSERT_TRUE(toggle.has_value()) << "the ANIMATION header has no switch";
    input.click(*toggle);
    input.frames(1);
    EXPECT_FALSE(clock.playing) << "the switch did not hold the pose";

    // The sliders fill their column from end to end, so its middle is half the clip and half the speed range.
    const ImGuiID properties = ImGui::GetIDWithSeed("##animation", nullptr, body->ID);
    const ImGuiTable *table = ImGui::TableFindByID(properties);
    ASSERT_NE(table, nullptr) << "the ANIMATION section has no Time and Speed rows";
    const float middle = (table->Columns[1].WorkMinX + table->Columns[1].WorkMaxX) * 0.5F;
    const auto press_middle_of = [&](const char *slider) {
        const std::optional<ImVec2> point =
          input.pointAtOnVertical(ImGui::GetIDWithSeed(slider, nullptr, properties), area, middle);
        if (!point.has_value()) { return false; }
        input.click(*point);
        input.frames(1);
        return true;
    };
    ASSERT_TRUE(press_middle_of("##animation_time")) << "no Time slider";
    EXPECT_NEAR(clock.timeS, 0.5F, 0.03F) << "half way along the Time slider of a 1 s clip";
    ASSERT_TRUE(press_middle_of("##animation_speed")) << "no Speed slider";
    EXPECT_NEAR(clock.speed, 2.0F, 0.1F) << "half way along the Speed slider's 0 to 4";
    ASSERT_FALSE(engine.renderer->hasDeviceLost());

    engine.scene->beginModelReplaceAsync(RIG_MODEL);
    engine.waitForModel();
    input.frames(1);
    EXPECT_TRUE(engine.feedback.animationClips.empty()) << "a still model kept the last one's clips";
    EXPECT_EQ(clock.clip, 0U) << "a load kept the last model's clock";
    EXPECT_FALSE(input.pointAtOnVertical(playing, area, body->WorkRect.Max.x - 4.0F).has_value())
      << "a still model has an ANIMATION section";
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// Rust's startup Notice::Hint: the status bar shows the start's notes until a load starts, and nothing without them.
TEST(Integration, TheStatusBarShowsTheStartupNoticeUntilTheNextLoad)
{
    SKIP_WITHOUT_GPU();

    EditorSession session(RIG_MODEL);
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_EQ(engine.scene->getModelCount(), 1U) << "the rig did not load";
    EXPECT_TRUE(engine.feedback.notice.empty());
    EXPECT_TRUE(engine.gui->drawnNotice().empty()) << "a start that had its model shows a notice";

    // A missing command-line model and no fetched scenes, as startupNotice words them.
    const Kataglyphis::StartupModelArgument missing{ .model = {}, .note = "gone.glb does not exist", .tooMany = false };
    const std::string notice =
      Kataglyphis::startupNotice(missing, std::nullopt, [](std::string_view /*model*/) { return false; });
    ASSERT_NE(notice.find("gone.glb does not exist"), std::string::npos) << notice;
    ASSERT_NE(notice.find(Kataglyphis::kFetchHint), std::string::npos) << notice;
    engine.renderer->setNotice(notice);
    input.frames(2);
    EXPECT_EQ(engine.feedback.notice, notice);
    EXPECT_EQ(engine.gui->drawnNotice(), notice) << "the status bar did not draw the notice";

    engine.gui->setOverlayVisible(false);
    input.frames(1);
    EXPECT_TRUE(engine.gui->drawnNotice().empty()) << "the hidden editor drew its status bar";
    engine.gui->setOverlayVisible(true);
    input.frames(1);
    EXPECT_EQ(engine.gui->drawnNotice(), notice);

    // A library pick starts a load, which ends the notice, as Rust's open_entry does.
    const int card_row = sceneConfig::modelIndexOf(sceneConfig::getAvailableModelPaths(), CARD_MODEL);
    ASSERT_GE(card_row, 0) << CARD_MODEL << " is not in the model library";
    engine.settings.scene.selected_model_index = card_row;
    engine.settings.scene.model_reload_requested = true;
    engine.frame();
    EXPECT_TRUE(engine.feedback.notice.empty()) << "the notice outlived the load that followed it";
    // Rust's notice_text: the load in flight takes the line, muted.
    const std::string card_progress = Kataglyphis::loadParsingText(CARD_MODEL);
    EXPECT_EQ(engine.feedback.loadProgress, card_progress);
    input.frames(1);
    EXPECT_EQ(engine.gui->drawnNotice(), card_progress) << "the status bar did not draw the load in flight";
    EXPECT_EQ(engine.gui->drawnNoticeTone(), NoticeTone::Muted);
    engine.waitForModel();
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    input.frames(1);
    EXPECT_TRUE(engine.feedback.loadProgress.empty()) << "the load's line outlived the load";
    EXPECT_TRUE(engine.gui->drawnNotice().empty());

    // The startup's own order: its notes arrive while its load runs, which keeps the line until it lands.
    engine.settings.scene.selected_model_index = rig_row();
    engine.settings.scene.model_reload_requested = true;
    engine.frame();
    engine.renderer->setNotice(notice);
    input.frames(1);
    EXPECT_EQ(engine.gui->drawnNotice(), Kataglyphis::loadParsingText(RIG_MODEL)) << "the notice hid the load";
    engine.waitForModel();
    input.frames(1);
    EXPECT_EQ(engine.gui->drawnNotice(), notice);
    EXPECT_EQ(engine.gui->drawnNoticeTone(), NoticeTone::Warning);
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// The chip named the render mode through a load, and the line never left "parsing" though the upload held a frame up.
TEST(Integration, ALoadInFlightNamesItsStagesOnTheStatusBarAndTheViewportChip)
{
    SKIP_WITHOUT_GPU();

    EditorSession session(RIG_MODEL);
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_EQ(engine.scene->getLoadedModelPath(), RIG_MODEL) << "the rig did not load";
    const std::string idle(engine.gui->drawnChip());
    ASSERT_FALSE(idle.empty()) << "the scene view shows no chip";
    EXPECT_FALSE(idle.starts_with("Loading")) << idle;
    const int card_row = sceneConfig::modelIndexOf(sceneConfig::getAvailableModelPaths(), CARD_MODEL);
    ASSERT_GE(card_row, 0) << CARD_MODEL << " is not in the model library";

    engine.settings.scene.selected_model_index = card_row;
    engine.settings.scene.model_reload_requested = true;
    engine.frame();
    std::vector<std::string> stages;
    bool shown_before_the_upload = false;
    constexpr int kMaxLoadFrames = 20000;
    for (int frame = 0; frame < kMaxLoadFrames && engine.renderer->isModelLoadPending(); ++frame) {
        input.frames(1);
        const std::string line(engine.gui->drawnNotice());
        EXPECT_EQ(engine.gui->drawnChip(), line) << "the chip and the status bar differ in frame " << frame;
        if (stages.empty() || stages.back() != line) { stages.push_back(line); }
        shown_before_the_upload |=
          line == Kataglyphis::loadUploadingText(CARD_MODEL) && engine.renderer->isModelLoadPending();
    }
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    EXPECT_EQ(stages,
      (std::vector<std::string>{
        Kataglyphis::loadParsingText(CARD_MODEL), Kataglyphis::loadUploadingText(CARD_MODEL) }));
    EXPECT_TRUE(shown_before_the_upload) << "the stage reached the screen only with the frame that had uploaded";
    input.frames(1);
    EXPECT_EQ(engine.gui->drawnChip(), idle) << "the chip outlived the load";

    engine.gui->setOverlayVisible(false);
    input.frames(1);
    EXPECT_TRUE(engine.gui->drawnChip().empty()) << "the hidden editor drew its chip";
}

// Rust's Notice::Error: a pick or a drop that does not load says why, in red, until the next load starts.
TEST(Integration, TheStatusBarShowsAFailedLoadUntilTheNextLoadStarts)
{
    SKIP_WITHOUT_GPU();

    const ScopedTempDir dir("failed-load-notice");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path broken = dir.path() / "broken.gltf";
    const std::filesystem::path notes = dir.path() / "notes.txt";
    {
        std::ofstream out(broken, std::ios::binary | std::ios::trunc);
        out << "{ \"asset\": not a glTF";
        std::ofstream text(notes, std::ios::binary | std::ios::trunc);
        text << "no model\n";
        ASSERT_TRUE(static_cast<bool>(out) && static_cast<bool>(text)) << "could not write " << dir.path();
    }
    EditorSession session(RIG_MODEL);
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_EQ(engine.scene->getLoadedModelPath(), RIG_MODEL) << "the rig did not load";
    ASSERT_TRUE(engine.feedback.notice.empty());
    const ScopedLibraryRow library_row(broken.string());
    ASSERT_GE(library_row.row(), 0);

    engine.settings.scene.selected_model_index = library_row.row();
    engine.settings.scene.model_reload_requested = true;
    engine.frame();
    EXPECT_EQ(engine.feedback.loadProgress, Kataglyphis::loadParsingText(broken.string()));
    input.frames(1);
    EXPECT_EQ(engine.gui->drawnNotice(), Kataglyphis::loadParsingText(broken.string()))
      << "the status bar did not draw the load in flight";
    EXPECT_EQ(engine.gui->drawnNoticeTone(), NoticeTone::Muted);
    engine.waitForModel();
    input.frames(2);
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    EXPECT_EQ(engine.scene->getLoadedModelPath(), RIG_MODEL) << "the failed pick dropped the rig";
    EXPECT_TRUE(engine.feedback.loadProgress.empty());
    EXPECT_EQ(engine.feedback.noticeKind, NoticeKind::Error);
    const std::string prefix = "Could not load broken: ";
    EXPECT_TRUE(engine.feedback.notice.starts_with(prefix) && engine.feedback.notice.size() > prefix.size())
      << "the error notice reads '" << engine.feedback.notice << "'";
    EXPECT_EQ(engine.gui->drawnNotice(), engine.feedback.notice) << "the status bar did not draw the failed load";
    EXPECT_EQ(engine.gui->drawnNoticeTone(), NoticeTone::Danger);

    // Rust opens every drop, so a file that is no model fails as a load does; nothing starts.
    const std::string notes_path = notes.string();
    const std::array<const char *, 1> dropped{ notes_path.c_str() };
    input.drop(dropped);
    EXPECT_FALSE(engine.renderer->isModelLoadPending());
    input.frames(1);
    const std::string refused = engine.feedback.notice;
    EXPECT_EQ(refused, "Could not load notes: not a .gltf, .glb or .obj file");
    EXPECT_EQ(engine.gui->drawnNotice(), refused);
    EXPECT_EQ(engine.gui->drawnNoticeTone(), NoticeTone::Danger);

    // The next load ends the error, and its own line takes the bar until it lands.
    const int card_row = sceneConfig::modelIndexOf(sceneConfig::getAvailableModelPaths(), CARD_MODEL);
    ASSERT_GE(card_row, 0) << CARD_MODEL << " is not in the model library";
    engine.settings.scene.selected_model_index = card_row;
    engine.settings.scene.model_reload_requested = true;
    engine.frame();
    EXPECT_TRUE(engine.feedback.notice.empty()) << "the error outlived the load that followed it";
    engine.waitForModel();
    input.frames(1);
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
    EXPECT_TRUE(engine.gui->drawnNotice().empty());
    EXPECT_FALSE(engine.gui->drawnNoticeTone().has_value()) << "the cleared line kept its red";
}

// Rust's left drag and wheel through the window's GLFW callbacks: they orbit and zoom over the scene, not a panel.
TEST(Integration, ALeftDragOrbitsTheTargetAndTheWheelZoomsTowardIt)
{
    SKIP_WITHOUT_GPU();

    EditorSession session(RIG_MODEL);
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    ASSERT_EQ(engine.scene->getModelCount(), 1U) << "the rig did not load";
    Camera &camera = *engine.camera;
    // The load took the rig's orbit, at its depth ahead of the view.
    const Kataglyphis::OrbitReach reach =
      Kataglyphis::orbitReach(camera.pose(0.0F), engine.scene->getLoadedModelMetadata().bounds);
    ASSERT_GT(reach.radius, 1.0F) << "the rig lies well ahead of the fixed pose";
    EXPECT_FLOAT_EQ(camera.get_orbit().radius, reach.radius);
    const auto consume = [&] { Kataglyphis::Frontend::process_camera_input(engine.window.get(), &camera, 0.0F); };
    consume();

    const ImVec2 scene = scene_view_centre(engine);
    float scale_x = 1.0F;
    float scale_y = 1.0F;
    glfwGetWindowContentScale(engine.window->get_window(), &scale_x, &scale_y);
    const float units = Kataglyphis::Frontend::cursor_units_per_point(glfwGetPlatform(), scale_x);
    const float degrees = Kataglyphis::orbitControls().degreesPerPoint;

    const glm::vec3 target = camera.get_orbit_target();
    const float yaw = camera.get_yaw();
    const float pitch = camera.get_pitch();
    input.moveTo(scene);
    ASSERT_FALSE(ImGui::GetIO().WantCaptureMouse)
      << "a panel covers the scene's centre at " << scene.x << ", " << scene.y;
    input.drag(scene, ImVec2(scene.x + 40.0F, scene.y + 20.0F), 4);
    consume();
    // As Rust's controller, the first move after the press only takes the cursor: three of the four steps turn.
    EXPECT_NEAR(camera.get_yaw() - yaw, 30.0F / units * degrees, 1e-3F);
    EXPECT_NEAR(camera.get_pitch() - pitch, -15.0F / units * degrees, 1e-3F) << "a drag down looks down at the target";
    EXPECT_LE(glm::distance(camera.get_orbit_target(), target), 1e-4F * reach.radius);

    input.wheel(scene, 1.0);
    consume();
    EXPECT_NEAR(camera.get_orbit().radius, reach.radius * 0.9F, 1e-4F * reach.radius);
    EXPECT_LE(glm::distance(camera.get_orbit_target(), target), 1e-4F * reach.radius);

    // Over the inspector the wheel scrolls the panel and a drag is ImGui's.
    const ImGuiWindow *inspector = ImGui::FindWindowByName("##studio_inspector");
    ASSERT_NE(inspector, nullptr) << "the editor drew no inspector";
    const ImVec2 panel = inspector->Rect().GetCenter();
    const glm::vec3 eye = camera.get_camera_position();
    input.wheel(panel, 3.0);
    input.drag(panel, ImVec2(panel.x + 40.0F, panel.y), 4);
    consume();
    EXPECT_TRUE(camera.get_camera_position() == eye) << "input over a panel moved the camera";
    EXPECT_FLOAT_EQ(camera.get_orbit().radius, reach.radius * 0.9F);
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// A click into the picture picks a part of the model; a drag on its handles moves the model and leaves the camera.
TEST(Integration, AClickPicksAPartAndItsHandlesMoveTheModel)
{
    SKIP_WITHOUT_GPU();

    EditorSession session(RIG_MODEL);
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    ASSERT_EQ(engine.scene->getModelCount(), 1U) << "the rig did not load";
    draw_as_the_app(session);
    ASSERT_FALSE(engine.scene->pickedPart().has_value());
    // A Release build starts level at Sponza's eye height, where the view's middle passes between ground and slab.
    engine.camera->set_camera_position(glm::vec3(0.0F, 6.0F, 26.0F));
    engine.camera->set_orientation(-90.0F, -10.0F);

    const ImVec2 centre = scene_view_centre(engine);
    input.click(centre);
    input.frames(1);
    const std::optional<Kataglyphis::PickedPart> picked = engine.scene->pickedPart();
    ASSERT_TRUE(picked.has_value()) << "the camera looks at the rig, yet the click met nothing";
    EXPECT_LT(picked->part, engine.scene->getMeshCount(0));

    // The handles sit on the picked box's middle; its y arrow runs up the screen from there.
    glm::vec3 middle(0.0F);
    for (std::size_t corner = 0; corner < 8; ++corner) {
        middle +=
          glm::vec3(
            picked->corners.at(3 * corner), picked->corners.at(3 * corner + 1), picked->corners.at(3 * corner + 2))
          / 8.0F;
    }
    const auto &viewport = engine.settings.renderer.scene_viewport;
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float height = (viewport.y1 - viewport.y0) * display.y;
    const float focal = 0.5F * height / std::tan(glm::radians(0.5F * engine.settings.scene.camera_fov));
    const glm::vec3 forward = engine.camera->get_camera_direction();
    const glm::vec3 right = glm::normalize(glm::cross(forward, glm::vec3(0.0F, 1.0F, 0.0F)));
    const glm::vec3 up = glm::cross(right, forward);
    const auto on_screen = [&](const glm::vec3 &place) {
        const glm::vec3 way = place - engine.camera->get_camera_position();
        const float depth = glm::dot(way, forward);
        return ImVec2(centre.x + focal * glm::dot(way, right) / depth, centre.y - focal * glm::dot(way, up) / depth);
    };
    // Half the arrow's 90 points along it, at the UI's scale.
    float scale_x = 1.0F;
    float scale_y = 1.0F;
    glfwGetWindowContentScale(engine.window->get_window(), &scale_x, &scale_y);
    const float depth = glm::dot(middle - engine.camera->get_camera_position(), forward);
    const ImVec2 grip = on_screen(middle + glm::vec3(0.0F, 45.0F * scale_x * depth / focal, 0.0F));
    const glm::vec3 eye = engine.camera->get_camera_position();
    input.drag(grip, ImVec2(grip.x, grip.y - 40.0F), 4);
    input.frames(1);
    const float *position = engine.settings.scene.model_position;
    EXPECT_GT(position[1], 0.05F) << "the y arrow did not lift the model";
    EXPECT_NEAR(position[0], 0.0F, 1e-4F);
    EXPECT_NEAR(position[2], 0.0F, 1e-4F);
    EXPECT_TRUE(engine.camera->get_camera_position() == eye) << "the drag turned the camera as well";
    EXPECT_NEAR(engine.scene->getModelMatrix(0)[3].y, position[1], 1e-5F) << "the renderer did not follow";

    // The sky holds nothing to pick, so the handles go; straight ahead the lifted slab fills the view up to its top.
    engine.camera->set_orientation(-90.0F, 60.0F);
    input.frames(1);
    input.click(centre);
    input.frames(1);
    EXPECT_FALSE(engine.scene->pickedPart().has_value());
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// View > Save as my defaults is the next start's, layout and all, until View > Forget my defaults.
TEST(Integration, TheViewMenuKeepsTheSettingsForTheNextStart)
{
    SKIP_WITHOUT_GPU();

    using Kataglyphis::VulkanRendererInternals::FrontendShared::Tonemapper;
    const ScopedTempDir dir("kept-defaults");
    ASSERT_FALSE(dir.path().empty());
    // Never the user's own folder; the first save makes it.
    const std::filesystem::path folder = dir.path() / "kataglyphis";
    const std::filesystem::path file = folder / "preferences.json";
    const auto start = [](EditorSession &session, Kataglyphis::UserPreferences &preferences) {
        EditorEngine &engine = session.engine;
        Kataglyphis::startWithPreferences(preferences, true, engine.settings, *engine.gui, *engine.renderer);
        session.input.drawWith(
          [&engine, &preferences] {
              engine.frame();
              Kataglyphis::keepPreferences(preferences, engine.settings, *engine.gui, *engine.renderer);
          },
          [&engine] { engine.layOut(); });
        session.input.frames(2);
    };
    {
        Kataglyphis::UserPreferences preferences(folder);
        EditorSession session;
        ASSERT_TRUE(session.input.wired()) << "the window installed no GLFW input callbacks";
        start(session, preferences);
        EditorEngine &engine = session.engine;
        ASSERT_EQ(engine.settings.renderer.tonemapper, Tonemapper::Aces);
        ASSERT_TRUE(engine.gui->layout().showProfiler);
        engine.settings.renderer.tonemapper = Tonemapper::Agx;
        engine.settings.scene.directional_light_radiance = 9.0F;
        ASSERT_TRUE(click_menu_item(session.input, "View", "Profiler")) << "the View menu shows no Profiler item";
        session.input.frames(2);
        EXPECT_FALSE(std::filesystem::exists(folder)) << "saved before the user asked";

        ASSERT_TRUE(click_menu_item(session.input, "View", "Save as my defaults")) << "the View menu cannot save";
        session.input.frames(2);
        EXPECT_NE(engine.gui->drawnNotice().find("preferences.json"), std::string_view::npos)
          << "the status bar says '" << engine.gui->drawnNotice() << "'";
        EXPECT_EQ(engine.gui->drawnNoticeTone(), NoticeTone::Warning) << "saving failed";
        ASSERT_TRUE(std::filesystem::exists(file));
        ASSERT_FALSE(engine.renderer->hasDeviceLost());
    }
    Kataglyphis::UserPreferences preferences(folder);
    EditorSession session;
    start(session, preferences);
    EditorEngine &engine = session.engine;
    EXPECT_EQ(engine.settings.renderer.tonemapper, Tonemapper::Agx);
    EXPECT_FLOAT_EQ(engine.settings.scene.directional_light_radiance, 9.0F);
    EXPECT_FALSE(engine.gui->layout().showProfiler);

    ASSERT_TRUE(click_menu_item(session.input, "View", "Forget my defaults")) << "the View menu cannot forget";
    session.input.frames(2);
    EXPECT_FALSE(std::filesystem::exists(file));
    EXPECT_EQ(engine.settings.renderer.tonemapper, Tonemapper::Agx) << "forgetting changed the picture";

    // A file that holds something else is not replaced at the first request, and the status bar says so in red.
    std::ofstream(file) << "my notes";
    Kataglyphis::startWithPreferences(preferences, true, engine.settings, *engine.gui, *engine.renderer);
    session.input.frames(2);
    EXPECT_NE(engine.gui->drawnNotice().find("preferences.json"), std::string_view::npos)
      << "the status bar says '" << engine.gui->drawnNotice() << "'";
    EXPECT_EQ(engine.gui->drawnNoticeTone(), NoticeTone::Danger);
    ASSERT_TRUE(click_menu_item(session.input, "View", "Save as my defaults"));
    session.input.frames(2);
    EXPECT_EQ(engine.gui->drawnNoticeTone(), NoticeTone::Danger) << engine.gui->drawnNotice();
    EXPECT_EQ(Kataglyphis::TestSupport::readFileText(file).value_or(""), "my notes");
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// The Edit menu and its keys take the settings a step back and forth; a drag is one step, a new scene starts them over.
TEST(Integration, CtrlZTakesTheLastChangeBackAndCtrlYMakesItAgain)
{
    SKIP_WITHOUT_GPU();

    EditorSession session;
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    float &bloom = engine.settings.renderer.bloom_strength;
    const float *position = engine.settings.scene.model_position;
    const float shipped = bloom;
    input.frames(2);
    press_chord(input, ImGuiMod_Ctrl, ImGuiKey_Z);
    EXPECT_FLOAT_EQ(bloom, shipped) << "there was nothing to take back";

    // Held over the scene, as during a drag on a control or a handle.
    input.press(scene_view_centre(engine), GLFW_MOUSE_BUTTON_LEFT);
    for (const float step : { 0.25F, 0.5F, 0.75F }) {
        bloom = shipped + step;
        engine.settings.scene.model_position[0] = step;
        input.frames(1);
    }
    input.release(GLFW_MOUSE_BUTTON_LEFT);
    input.frames(2);
    press_chord(input, ImGuiMod_Ctrl, ImGuiKey_Z);
    EXPECT_FLOAT_EQ(bloom, shipped) << "one press takes the whole drag back";
    EXPECT_FLOAT_EQ(position[0], 0.0F);
    press_chord(input, ImGuiMod_Ctrl, ImGuiKey_Y);
    EXPECT_FLOAT_EQ(bloom, shipped + 0.75F);
    EXPECT_FLOAT_EQ(position[0], 0.75F);
    ASSERT_TRUE(click_menu_item(input, "Edit", "Undo")) << "the Edit menu shows no Undo";
    input.frames(1);
    EXPECT_FLOAT_EQ(bloom, shipped);
    press_chord(input, ImGuiMod_Ctrl | ImGuiMod_Shift, ImGuiKey_Z);
    EXPECT_FLOAT_EQ(bloom, shipped + 0.75F) << "Ctrl+Shift+Z is the redo of other programs";

    engine.settings.scene.selected_model_index = rig_row();
    engine.settings.scene.model_reload_requested = true;
    input.frames(1);
    engine.waitForModel();
    ASSERT_EQ(engine.scene->getModelCount(), 1U) << "the rig did not load";
    input.frames(2);
    press_chord(input, ImGuiMod_Ctrl, ImGuiKey_Z);
    EXPECT_FLOAT_EQ(bloom, shipped + 0.75F) << "a step went back into the last scene's settings";
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// ImGui leaves a focused panel only on a left click into the scene; the look's press over the scene leaves it too.
TEST(Integration, TheLooksPressOverTheSceneLeavesTheFocusedPanel)
{
    SKIP_WITHOUT_GPU();

    EditorSession session;
    auto &engine = session.engine;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    const std::optional<ImVec2> camera_row = point_at_outliner_row(input, "Camera");
    ASSERT_TRUE(camera_row.has_value()) << "no point of the scene dock hovers the outliner's Camera row";
    input.click(*camera_row);
    // What the window's key callback asks before ESC quits: a focused panel takes ESC's first press.
    ASSERT_TRUE(Kataglyphis::Frontend::imgui_holds_escape()) << "the clicked panel took no focus";

    const ImVec2 scene = scene_view_centre(engine);
    input.moveTo(scene);
    ASSERT_FALSE(ImGui::GetIO().WantCaptureMouse)
      << "a panel covers the scene's centre at " << scene.x << ", " << scene.y;
    // The table's button, so a look bound elsewhere is held to the same drop.
    const int look = Kataglyphis::Frontend::glfwButtonOf(Kataglyphis::Frontend::Control::Look);
    input.press(scene, look);
    EXPECT_FALSE(Kataglyphis::Frontend::imgui_holds_escape()) << "the panel kept its focus through the look";
    input.release(look);
    ASSERT_FALSE(engine.renderer->hasDeviceLost());
}

// The GPU tests share one display: a window that another one opens lies over this one and takes the pointer from it.
TEST(Integration, AWindowOpenedOverTheEditorLeavesTheDriversPointerAlone)
{
    SKIP_WITHOUT_GPU();

    EditorSession session;
    auto &input = session.input;
    ASSERT_TRUE(input.wired()) << "the window installed no GLFW input callbacks";
    // Raised, or a window of a test running beside this one holds the pointer, and it cannot leave.
    glfwFocusWindow(session.engine.window->get_window());
    const ImVec2 point(40.0F, 40.0F);
    input.moveTo(point);
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    GLFWwindow *over = glfwCreateWindow(1200, 768, "over", nullptr, nullptr);
    ASSERT_NE(over, nullptr);
    input.frames(3);
    const ImVec2 pointer = ImGui::GetIO().MousePos;
    glfwDestroyWindow(over);
    EXPECT_EQ(pointer.x, point.x) << "the display's own event reached the editor";
    EXPECT_EQ(pointer.y, point.y) << "the display's own event reached the editor";
    ASSERT_FALSE(session.engine.renderer->hasDeviceLost());
}
