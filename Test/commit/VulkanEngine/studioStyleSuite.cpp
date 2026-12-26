// The editor's look: the Kataglyphis brand's dark colours and square corners.

#include <gtest/gtest.h>
#include <imgui.h>

#include <array>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "RepoFiles.hpp"
#include "ScopedTempDir.hpp"

import kataglyphis.shared.imgui.fonts;
import kataglyphis.shared.imgui.style;
import kataglyphis.shared.imgui.widgets;

namespace {

namespace pal = Kataglyphis::Frontend::studio_palette;

std::string hexOf(const ImVec4 &color)
{
    constexpr std::string_view digits = "0123456789abcdef";
    std::string hex = "#";
    for (const float channel : { color.x, color.y, color.z }) {
        const auto byte = static_cast<std::size_t>(channel * 255.0F + 0.5F);
        hex += digits[byte / 16U];
        hex += digits[byte % 16U];
    }
    return hex;
}

// The dark half of `--<token>: light-dark(light, dark);`, or a plain token's value; empty without the token.
std::string darkValueOf(std::string_view sheet, const std::string &token)
{
    const std::size_t start = sheet.find("--" + token + ": ");
    if (start == std::string_view::npos) { return {}; }
    const std::string_view value = sheet.substr(start, sheet.find(';', start) - start);
    return std::string(value.substr(value.rfind('#'), 7));
}

// The vertices `draw` adds to a window under the studio style.
int verticesOf(const std::function<void()> &draw)
{
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(640.0F, 480.0F);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    Kataglyphis::Frontend::applyKataglyphisImGuiDarkTheme();
    int added = 0;
    // The first frame of a window hides its contents.
    for (int frame = 0; frame < 2; ++frame) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize(ImVec2(400.0F, 300.0F));
        ImGui::Begin("panel");
        const int before = ImGui::GetWindowDrawList()->VtxBuffer.Size;
        draw();
        added = ImGui::GetWindowDrawList()->VtxBuffer.Size - before;
        ImGui::End();
        ImGui::Render();
    }
    ImGui::DestroyContext(ctx);
    ImGui::SetCurrentContext(previous);
    return added;
}

// A plain rectangle has four corners, doubled by the soft edge it gets off the pixel grid; a rounded one has more.
void expectPlainRectangles(int count, const std::function<void()> &draw)
{
    const int vertices = verticesOf(draw);
    EXPECT_GE(vertices, 4 * count);
    EXPECT_LE(vertices, 8 * count);
}

}// namespace

// The web page, the slides and OxidANT's editor take the same roles from the same file.
TEST(BuildIntegrity, TheEditorWearsTheBrandsDarkColours)
{
    const std::filesystem::path path = Kataglyphis::TestSupport::repoRoot() / "third_party" / "OxidANT" / "crates"
                                       / "webgpu_renderer" / "web" / "brand.css";
    const auto sheet = Kataglyphis::TestSupport::readFileText(path);
    ASSERT_TRUE(sheet.has_value()) << "could not open " << path.string();
    const std::array<std::pair<const char *, ImVec4>, 12> roles = { {
      { "kg-page", pal::kBase },
      { "kg-panel", pal::kPanel },
      { "kg-tint", pal::kFrame },
      { "kg-line", pal::kBorder },
      { "kg-text", pal::kText },
      { "kg-text-muted", pal::kTextMuted },
      { "kg-accent", pal::kAccent },
      { "kg-accent-hover", pal::kAccentHover },
      { "brand-accent-strong", pal::kAccentActive },
      { "kg-warning", pal::kWarning },
      { "kg-danger", pal::kDanger },
      { "kg-link", pal::kLink },
    } };
    for (const auto &[token, color] : roles) { EXPECT_EQ(hexOf(color), darkValueOf(*sheet, token)) << "--" << token; }
}

// OxidANT's palette.rs pins the same bytes, so the two editors stay one look.
TEST(StudioStyleUnit, TheStepsBetweenTheRolesKeepRustsBytes)
{
    EXPECT_EQ(hexOf(pal::kPopup), "#19251f");
    EXPECT_EQ(hexOf(pal::kBorderLight), "#23332b");
    EXPECT_EQ(hexOf(pal::kFrameHover), "#24342c");
    EXPECT_EQ(hexOf(pal::kRaised), "#26362e");
    EXPECT_EQ(hexOf(pal::kRaisedHover), "#33443b");
    EXPECT_EQ(hexOf(pal::kRaisedActive), "#3c4c44");
    EXPECT_EQ(hexOf(pal::kSwitchHover), "#47584f");
    EXPECT_EQ(hexOf(pal::kGrab), "#5c6d64");
    EXPECT_EQ(hexOf(pal::kTextDisabled), "#87998f");
    EXPECT_EQ(hexOf(pal::kScrollbar), "#32423a");
    EXPECT_EQ(hexOf(pal::kScrollbarHover), "#405148");
    EXPECT_EQ(hexOf(pal::kScrollbarActive), "#4e5f56");
}

// Dear ImGui reads the font's name as UTF-8, so an umlaut in the ANSI code page's name hid the fonts of an install.
TEST(StudioStyleUnit, AFontInAFolderTheCodePageCannotHoldLoads)
{
    const Kataglyphis::TestSupport::ScopedTempDir dir(std::filesystem::path(u8"fonts-\U0001F600"));
    ASSERT_FALSE(dir.path().empty()) << "could not create a temp folder";
    const std::filesystem::path font = dir.path() / "Cousine-Regular.ttf";
    std::error_code error;
    std::filesystem::copy_file(Kataglyphis::Frontend::kataglyphisImGuiFontDirectory() / font.filename(), font, error);
    ASSERT_FALSE(error) << error.message();
    ImFontAtlas atlas;
    EXPECT_NE(Kataglyphis::Frontend::addKataglyphisFontIfAvailable(&atlas, font, 15.0F), nullptr);
}

TEST(StudioStyleUnit, EveryCornerIsSquareAtEveryScale)
{
    ImGuiContext *previous = ImGui::GetCurrentContext();
    ImGuiContext *ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(ctx);
    for (const float scale : { 0.75F, 1.0F, 1.5F, 3.0F }) {
        Kataglyphis::Frontend::applyKataglyphisImGuiDarkTheme(scale);
        const ImGuiStyle &style = ImGui::GetStyle();
        for (const float rounding : { style.WindowRounding,
               style.ChildRounding,
               style.FrameRounding,
               style.PopupRounding,
               style.ScrollbarRounding,
               style.GrabRounding,
               style.TabRounding,
               style.MenuItemRounding,
               style.SelectableRounding,
               style.DragDropTargetRounding }) {
            EXPECT_EQ(rounding, 0.0F) << "at scale " << scale;
        }
    }
    ImGui::DestroyContext(ctx);
    ImGui::SetCurrentContext(previous);
}

TEST(StudioStyleUnit, TheDrawnWidgetsArePlainRectangles)
{
    using namespace Kataglyphis::Frontend;
    bool on = true;
    {
        SCOPED_TRACE("the switch's track and knob");
        expectPlainRectangles(2, [&on] { studioToggle("##switch", &on); });
    }
    {
        SCOPED_TRACE("the keycap's lip and face");
        expectPlainRectangles(2, [] { studioKeycap(""); });
    }
    {
        SCOPED_TRACE("the segments' frame, the selected one and its underline");
        int current = 0;
        const std::array<const char *, 2> labels = { "##a", "##b" };
        expectPlainRectangles(3, [&] { studioSegmented("##segments", &current, labels, {}, 200.0F); });
    }
    {
        SCOPED_TRACE("the metric bar's track and fill");
        expectPlainRectangles(2, [] {
            if (!ImGui::BeginTable("metrics", 3)) { return; }
            studioMetricRow("", 0.5F, "", true);
            ImGui::EndTable();
        });
    }
}
