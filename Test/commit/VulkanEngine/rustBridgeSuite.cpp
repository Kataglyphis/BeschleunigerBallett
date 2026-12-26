// OxidANT's kataglyphis_cxx_bridge, which every build links: calls that cross into Rust and come back as values.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <spdlog/spdlog.h>

#include "RepoFiles.hpp"
#include "ScopedLogCapture.hpp"
#include "oxidant_bridge/diagnostics.h"
#include "renderer/DebugLines.hpp"
#include "renderer/DebugView.hpp"
#include "renderer/LevelOfDetail.hpp"
#include "temp_files.hpp"

import kataglyphis.vulkan.gltf_loader;
import kataglyphis.vulkan.oxidant_diagnostics;

namespace {

using antfrastructure::temp_files::TempFile;
using Kataglyphis::TestSupport::CapturedRecord;
using Kataglyphis::TestSupport::ScopedLogCapture;

// Three vertices and two triangles, the second naming vertex 7: OxidANT drops it with a warning.
constexpr const char *kOutOfRangeIndexGltf = R"GLTF({
  "asset": { "version": "2.0" },
  "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0 }, "indices": 1 } ] } ],
  "nodes": [ { "mesh": 0 } ],
  "scenes": [ { "nodes": [ 0 ] } ],
  "accessors": [
    { "componentType": 5126, "count": 3, "type": "VEC3", "min": [0,0,0], "max": [1,1,0], "bufferView": 0 },
    { "componentType": 5123, "count": 6, "type": "SCALAR", "bufferView": 1 }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 36, "target": 34962 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 12, "target": 34963 }
  ],
  "buffers": [ { "byteLength": 48,
    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIABwABAAIA" } ]
})GLTF";

// [workspace.package]'s version in OxidANT's Cargo.toml, empty when the checkout is not beside the suite.
std::string workspaceVersion()
{
    const auto text = Kataglyphis::TestSupport::readFileText(
      Kataglyphis::TestSupport::repoRoot() / "third_party" / "OxidANT" / "Cargo.toml");
    if (!text) { return {}; }
    static const std::regex kVersion(R"(\[workspace\.package\][^\[]*?\nversion\s*=\s*"([^"]+)\")");
    std::smatch match;
    return std::regex_search(*text, match, kVersion) ? match[1].str() : std::string{};
}

bool loggedTheDroppedTriangle(const std::vector<CapturedRecord> &records)
{
    return std::any_of(records.begin(), records.end(), [](const CapturedRecord &record) {
        return record.level == spdlog::level::warn
               && record.text.find("kataglyphis_assets::gltf_loader") != std::string::npos
               && record.text.find("dropped 1 triangle") != std::string::npos;
    });
}

}// namespace

TEST(RustBridgeUnit, ReportsTheOxidantVersionItWasBuiltFrom)
{
    const std::string version = Kataglyphis::oxidantVersion();
    EXPECT_TRUE(std::regex_match(version, std::regex(R"(\d+\.\d+\.\d+([-+].*)?)")))
      << "OxidANT reported '" << version << "'";
    const std::string expected = workspaceVersion();
    if (!expected.empty()) { EXPECT_EQ(version, expected) << "not the version of the pinned OxidANT's Cargo.toml"; }
}

// The editor lists them in this order, and the shaders read the values: Off first, every row with its own text.
TEST(RustBridgeUnit, TheDebugViewsComeWithTheirLabelsAndHints)
{
    using Kataglyphis::VulkanRendererInternals::DebugView;
    using Kataglyphis::VulkanRendererInternals::debugViewRow;
    const auto &rows = Kataglyphis::VulkanRendererInternals::debugViewRows();
    ASSERT_EQ(rows.size(), static_cast<std::size_t>(DebugView::Wireframe) + 1U);
    for (std::size_t index = 0; index < rows.size(); ++index) {
        EXPECT_EQ(static_cast<std::size_t>(rows[index].view), index);
        EXPECT_FALSE(rows[index].label.empty()) << "row " << index;
        EXPECT_FALSE(rows[index].hint.empty()) << rows[index].label;
    }
    EXPECT_EQ(debugViewRow(DebugView::Off).label, "Off");
    EXPECT_EQ(debugViewRow(DebugView::Roughness).label, "Roughness");
    EXPECT_EQ(debugViewRow(static_cast<DebugView>(200)).view, DebugView::Off) << "a value that names no view";
}

// The Renderer tab's four switches, whose bits the settings keep.
TEST(RustBridgeUnit, TheDebugLinesComeWithTheirBitsLabelsAndHints)
{
    using namespace Kataglyphis::VulkanRendererInternals;
    const auto &rows = debugLineRows();
    const std::array expected = { std::pair{ DebugLineSet::Boxes, "Boxes" },
        std::pair{ DebugLineSet::LightRanges, "Light ranges" },
        std::pair{ DebugLineSet::ShadowCascades, "Cascade boxes" },
        std::pair{ DebugLineSet::CullingFrustum, "Culling frustum" } };
    ASSERT_EQ(rows.size(), expected.size());
    std::uint8_t sets = 0;
    for (std::size_t index = 0; index < rows.size(); ++index) {
        EXPECT_EQ(rows[index].set, expected[index].first) << "row " << index;
        EXPECT_EQ(rows[index].label, expected[index].second);
        EXPECT_FALSE(rows[index].hint.empty()) << rows[index].label;
        EXPECT_FALSE(hasLines(sets, rows[index].set)) << rows[index].label << " shares its bit";
        sets = withLines(sets, rows[index].set, true);
        EXPECT_TRUE(hasLines(sets, rows[index].set));
    }
    EXPECT_EQ(withLines(sets, DebugLineSet::Boxes, false), 14U) << "one switch leaves the others alone";
}

TEST(RustBridgeUnit, TheLevelsOfDetailHaveATitleAndSayThatASceneNeedsALoad)
{
    const auto &row = Kataglyphis::VulkanRendererInternals::lodRow();
    EXPECT_EQ(row.label, "LEVELS OF DETAIL");
    EXPECT_NE(row.hint.find("load it again"), std::string::npos) << row.hint;
}

// OxidANT's rule with the renderer's own matrices: Vulkan's y points down, and a place may enlarge its mesh.
TEST(RustBridgeUnit, ALevelOfDetailIsPickedByThePixelsItsErrorCovers)
{
    using namespace Kataglyphis::VulkanRendererInternals;
    glm::mat4 projection = glm::perspective(glm::radians(90.0F), 1.5F, 0.1F, 100.0F);
    projection[1][1] *= -1.0F;
    const LodView view = lodView(glm::vec3(1.0F, 2.0F, 3.0F), projection, 1000U);
    EXPECT_EQ(view.eye, glm::vec3(1.0F, 2.0F, 3.0F));
    EXPECT_NEAR(view.focalPx, 500.0F, 1e-3F) << "half the height, at 90 degrees";

    const std::array errors = { 0.01F, 0.02F, 0.04F };
    const auto at = [&](float distance, const glm::mat4 &placed) {
        const glm::vec3 nearest = view.eye - glm::vec3(0.0F, 0.0F, distance);
        return pickLevel(
          view, nearest - glm::vec3(1.0F, 1.0F, 2.0F), nearest + glm::vec3(1.0F, 1.0F, 0.0F), placed, errors);
    };
    const glm::mat4 as_it_is(1.0F);
    EXPECT_EQ(at(4.9F, as_it_is), 0U);
    EXPECT_EQ(at(5.1F, as_it_is), 1U);
    EXPECT_EQ(at(10.1F, as_it_is), 2U);
    EXPECT_EQ(at(20.1F, as_it_is), 3U);
    // The columns cross as columns: a move is no scale.
    EXPECT_EQ(at(10.1F, glm::translate(as_it_is, glm::vec3(50.0F, 0.0F, 0.0F))), 2U);
    EXPECT_EQ(at(10.1F, glm::scale(as_it_is, glm::vec3(1.0F, 2.0F, 1.0F))), 1U);
    EXPECT_EQ(pickLevel(view, glm::vec3(200.0F), glm::vec3(201.0F), as_it_is, {}), 0U) << "a mesh without levels";
}

// What each kind takes from its frame, and that a matrix crosses column by column.
TEST(RustBridgeUnit, ADebugLinesEndsArriveInClipSpaceWithTheirLight)
{
    using namespace Kataglyphis::VulkanRendererInternals;
    const std::array<DebugBox, 1> boxes = { DebugBox{ glm::vec3(1.0F), glm::vec3(2.0F, 3.0F, 4.0F) } };
    // A point light of range 2, as the light buffer packs it.
    const std::array lights = {
        glm::vec4(0.0F, 0.0F, 0.0F, 1.0F), glm::vec4(1.0F, 1.0F, 1.0F, 2.0F), glm::vec4(0.0F), glm::vec4(0.0F)
    };
    const std::array cascades = { glm::mat4(1.0F), glm::mat4(2.0F) };
    DebugLineFrame frame{ .viewProjection = glm::translate(glm::mat4(1.0F), glm::vec3(10.0F, 20.0F, 0.0F)),
        .exposureEv = 2.0F,
        .sceneBox = { glm::vec3(0.0F), glm::vec3(5.0F) },
        .meshBoxes = boxes,
        .lightRows = lights,
        .cascades = cascades };
    EXPECT_TRUE(debugLineEnds(frame).empty()) << "no switch is on";

    const auto only = [&](DebugLineSet set) {
        frame.sets = withLines(0, set, true);
        return debugLineEnds(frame);
    };
    const std::vector<DebugLineEnd> box_ends = only(DebugLineSet::Boxes);
    ASSERT_EQ(box_ends.size(), 2U * 2U * 12U) << "twelve edges each, the mesh's box and the scene's";
    EXPECT_EQ(glm::vec2(box_ends[0].clip), glm::vec2(11.0F, 21.0F)) << "the lower corner, moved by the camera";
    EXPECT_EQ(box_ends[0].clip.w, 1.0F);
    EXPECT_EQ(box_ends[24].light, glm::vec4(0.25F, 0.25F, 0.25F, 1.0F)) << "white under two stops";
    EXPECT_EQ(only(DebugLineSet::ShadowCascades).size(), 2U * 24U);
    EXPECT_EQ(only(DebugLineSet::CullingFrustum).size(), 24U);
    const std::vector<DebugLineEnd> ball = only(DebugLineSet::LightRanges);
    ASSERT_FALSE(ball.empty());
    for (const DebugLineEnd &end : ball) {
        // The depth is a 256th nearer than the scene's.
        const glm::vec3 place(end.clip.x - 10.0F, end.clip.y - 20.0F, end.clip.z * 256.0F / 257.0F);
        EXPECT_NEAR(glm::length(place), 2.0F, 1e-4F) << "a point of the ball";
    }
    frame.sceneBox = DebugLineFrame{}.sceneBox;
    EXPECT_EQ(only(DebugLineSet::Boxes).size(), 24U) << "a scene without a box shows none";
}

TEST(RustBridgeUnit, TheCullingViewIsHeldUntilItsSwitchOrTheSceneGoes)
{
    using namespace Kataglyphis::VulkanRendererInternals;
    const std::uint8_t held = withLines(0, DebugLineSet::CullingFrustum, true);
    const glm::mat4 here = glm::translate(glm::mat4(1.0F), glm::vec3(1.0F, 2.0F, 3.0F));
    const glm::mat4 there(3.0F);
    HeldCullingView view;
    EXPECT_EQ(view.ofFrame(0, there), there);
    EXPECT_EQ(view.ofFrame(held, here), here);
    EXPECT_EQ(view.ofFrame(held, there), here);
    view.forgetScene();
    EXPECT_EQ(view.ofFrame(held, there), there);
    EXPECT_EQ(view.ofFrame(0, here), here);
}

TEST(RustBridgeUnit, TheDepthViewReachesTheFarCornerOfTheScenesBox)
{
    using Kataglyphis::VulkanRendererInternals::debugDepthReach;
    const glm::vec3 eye(0.0F, 0.0F, 4.0F);
    const glm::vec3 forward(0.0F, 0.0F, -1.0F);
    EXPECT_FLOAT_EQ(debugDepthReach(eye, forward, glm::vec3(-1.0F, -1.0F, -4.0F), glm::vec3(1.0F)), 8.0F);
    EXPECT_FLOAT_EQ(debugDepthReach(eye, -forward, glm::vec3(-1.0F, -1.0F, -4.0F), glm::vec3(1.0F)), 1.0F)
      << "nothing lies ahead";
}

TEST(RustBridgeUnit, AWireframeHasEachEdgeOnce)
{
    using Kataglyphis::VulkanRendererInternals::wireframeEdges;
    const std::array<std::uint32_t, 6> quad = { 0, 1, 2, 0, 2, 3 };
    EXPECT_EQ(wireframeEdges(quad).size(), 10U) << "four rims and the diagonal, two indices each";
    EXPECT_TRUE(wireframeEdges({}).empty());
}

TEST(RustBridgeUnit, ALoaderWarningReachesSpdlogAndLeavesNothingBehind)
{
    const TempFile file("bridge-log", ".gltf", kOutOfRangeIndexGltf);
    ScopedLogCapture capture;
    Kataglyphis::GltfLoader loader;
    ASSERT_TRUE(loader.parseCpu(file.path().string()));

    EXPECT_TRUE(loggedTheDroppedTriangle(capture.records()))
      << "the loader's dropped-triangle warning did not reach spdlog as a warning naming its module";
    EXPECT_TRUE(kataglyphis::oxidant::diagnostics::take_log_records().empty())
      << "parseCpu left this thread's records for the next call to log";
}

// The records wait on the thread that logged them, so a parse worker logs its own and drains no other's.
TEST(RustBridgeUnit, AWorkerThreadLogsItsOwnLoaderWarnings)
{
    const TempFile file("bridge-log-worker", ".gltf", kOutOfRangeIndexGltf);
    ScopedLogCapture capture;
    bool parsed = false;
    std::thread worker([&] {
        Kataglyphis::GltfLoader loader;
        parsed = loader.parseCpu(file.path().string());
    });
    worker.join();

    ASSERT_TRUE(parsed);
    EXPECT_TRUE(loggedTheDroppedTriangle(capture.records())) << "the worker's warning never reached spdlog";
    EXPECT_TRUE(kataglyphis::oxidant::diagnostics::take_log_records().empty())
      << "this thread holds records another thread's call logged";
}
