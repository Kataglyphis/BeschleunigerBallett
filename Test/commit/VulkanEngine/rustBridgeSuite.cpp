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
#include <vector>

#include <spdlog/spdlog.h>

#include "RepoFiles.hpp"
#include "ScopedLogCapture.hpp"
#include "oxidant_bridge/diagnostics.h"
#include "renderer/DebugView.hpp"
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
