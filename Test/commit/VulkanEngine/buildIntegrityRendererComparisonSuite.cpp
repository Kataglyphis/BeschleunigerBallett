// Build integrity: both renderer-comparison scripts draw the Rust frame from the golden's view: its sky, sun and post.

#include <gtest/gtest.h>

#include <filesystem>
#include <format>
#include <optional>
#include <regex>
#include <string>
#include <vector>

#include "BuildIntegrityScan.hpp"

using namespace Kataglyphis::TestSupport::BuildIntegrity;

namespace {

// A float literal as the scripts spell it: 6.0F is 6, 0.1F is 0.1.
std::string script_number(std::string literal)
{
    if (!literal.empty() && (literal.back() == 'F' || literal.back() == 'f')) { literal.pop_back(); }
    return std::format("{}", std::stof(literal));
}

// frame_golden_view's numbers in headless_render's option order: eye x, y, z, yaw, pitch, fov, near, far.
std::optional<std::vector<std::string>> golden_view_numbers(const std::string &body)
{
    static const std::regex eye(
      R"(set_camera_position\(glm::vec3\(\s*([-0-9.Ff]+),\s*([-0-9.Ff]+),\s*([-0-9.Ff]+)\s*\)\))");
    static const std::regex look(R"(set_orientation\(\s*([-0-9.Ff]+),\s*([-0-9.Ff]+)\s*\))");
    static const std::regex fov(R"(set_fov\(\s*([-0-9.Ff]+)\s*\))");
    static const std::regex near_plane(R"(set_near_plane\(\s*([-0-9.Ff]+)\s*\))");
    static const std::regex far_plane(R"(set_far_plane\(\s*([-0-9.Ff]+)\s*\))");
    std::smatch m_eye;
    std::smatch m_look;
    std::smatch m_fov;
    std::smatch m_near;
    std::smatch m_far;
    if (!std::regex_search(body, m_eye, eye) || !std::regex_search(body, m_look, look)
        || !std::regex_search(body, m_fov, fov) || !std::regex_search(body, m_near, near_plane)
        || !std::regex_search(body, m_far, far_plane)) {
        return std::nullopt;
    }
    std::vector<std::string> numbers;
    for (const std::smatch *match : { &m_eye, &m_look, &m_fov, &m_near, &m_far }) {
        for (std::size_t group = 1; group < match->size(); ++group) {
            numbers.push_back(script_number((*match)[group].str()));
        }
    }
    return numbers;
}

}// namespace

// The comparison once framed Dinosaurs twice (the golden's view against an orbit among the skeletons) and read 1.87.
TEST(BuildIntegrity, RendererComparisonDrawsTheRustFrameFromTheGoldensView)
{
    const fs::path harness_path = repoRoot() / "Test" / "commit" / "VulkanEngine" / "GoldenRenderHarness.hpp";
    const auto harness = readFileText(harness_path);
    ASSERT_TRUE(harness.has_value()) << "could not open " << harness_path.string();
    const std::string body = extract_function_body(*harness, "inline void frame_golden_view(");
    ASSERT_FALSE(body.empty()) << harness_path.string() << " has no frame_golden_view";
    const auto numbers = golden_view_numbers(body);
    ASSERT_TRUE(numbers.has_value()) << "frame_golden_view sets no eye, orientation, fov, near or far plane";
    const auto &n = *numbers;
    std::smatch pinned;
    ASSERT_TRUE(std::regex_search(*harness, pinned, std::regex(R"(directional_light_angular_size = ([0-9.]+F);)")))
      << harness_path.string() << " no longer pins the sun's size";
    const std::string sun_size = script_number(pinned[1].str());

    const std::string shell_view =
      std::format("--eye \"{},{},{}\" --yaw {} --pitch {} --fov {} --near {} --far {} --plain-post --sun-size {}",
        n[0],
        n[1],
        n[2],
        n[3],
        n[4],
        n[5],
        n[6],
        n[7],
        sun_size);
    const std::string pwsh_view = std::format(
      "'--eye', '{},{},{}', '--yaw', '{}', '--pitch', '{}', '--fov', '{}', '--near', '{}', '--far', '{}', "
      "'--plain-post', '--sun-size', '{}'",
      n[0],
      n[1],
      n[2],
      n[3],
      n[4],
      n[5],
      n[6],
      n[7],
      sun_size);

    struct Script
    {
        fs::path path;
        std::string view;
        std::string passes_view;
    };
    const fs::path scripts = repoRoot() / "scripts";
    for (const Script &script :
      { Script{ scripts / "linux" / "compare-renderer-pixels.sh", shell_view, R"("${golden_view[@]}")" },
        Script{ scripts / "windows" / "Compare-RendererPixels.ps1", pwsh_view, "@goldenView" } }) {
        const auto text = readFileText(script.path);
        ASSERT_TRUE(text.has_value()) << "could not open " << script.path.string();
        EXPECT_NE(text->find(script.view), std::string::npos)
          << script.path.string()
          << " must hand headless_render frame_golden_view's camera and the harness's post and sun: " << script.view;
        EXPECT_NE(text->find(script.passes_view), std::string::npos)
          << script.path.string() << " never passes that view to headless_render";
        for (const char *sky : { "KATAGLYPHIS_SKYBOX_DIR", "kloofendal_43d_clear_puresky", "--skybox" }) {
            EXPECT_NE(text->find(sky), std::string::npos)
              << script.path.string() << " must draw the golden's sky, as SkyBox.cpp resolves it: no " << sky;
        }
    }
}

// A saved view reaches both renderers alike, and the script's mode comes after it: headless_render's last option wins.
TEST(BuildIntegrity, RendererComparisonHandsBothRenderersOneSavedView)
{
    const auto golden = readFileText(repoRoot() / "Test/commit/VulkanEngine/goldenRenderFrameSuite.cpp");
    ASSERT_TRUE(golden.has_value());
    EXPECT_NE(golden->find(R"(variable("KATAGLYPHIS_FRAME_VIEW"))"), std::string::npos) << "no golden reads the view";

    const auto shell = readFileText(repoRoot() / "scripts/linux/compare-renderer-pixels.sh");
    ASSERT_TRUE(shell.has_value());
    EXPECT_NE(shell->find(R"(KATAGLYPHIS_FRAME_VIEW="${VIEW}")"), std::string::npos);
    const std::size_t view = shell->find(R"(golden_view+=(--view "${VIEW}"))");
    ASSERT_NE(view, std::string::npos);
    EXPECT_NE(shell->find(R"(golden_view+=(--mode "${MODE}"))", view), std::string::npos);

    const auto pwsh = readFileText(repoRoot() / "scripts/windows/Compare-RendererPixels.ps1");
    ASSERT_TRUE(pwsh.has_value());
    EXPECT_NE(pwsh->find("$env:KATAGLYPHIS_FRAME_VIEW = $View"), std::string::npos);
    EXPECT_NE(pwsh->find("$goldenView += @('--view', $View, '--mode', 'forward')"), std::string::npos);
}
