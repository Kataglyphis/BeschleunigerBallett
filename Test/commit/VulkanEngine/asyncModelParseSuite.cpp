// The engine's only threaded class, on the one platform without ThreadSanitizer; device-free like the parse suites.

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

#include "RepoFiles.hpp"
#include "ScopedTempDir.hpp"

import kataglyphis.vulkan.async_model_parse;
import kataglyphis.vulkan.gltf_loader;
import kataglyphis.vulkan.scene_config;

namespace {

std::string test_model()
{
    // The purpose-built shadow rig: small, committed, and known-good.
    return sceneConfig::resolveModelPath("Models/ShadowTest/shadow_rig.obj");
}

std::string test_gltf() { return Kataglyphis::TestSupport::oxidantGltfFixture("cube.glb"); }

// Polls like a frame loop instead of joining: callers drive this by polling, not blocking.
void spinUntilFinished(Kataglyphis::AsyncModelParse &parse)
{
    for (int spin = 0; spin < 10000 && !parse.isFinished(); ++spin) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

}// namespace

TEST(AsyncModelParseUnit, IdleInstancesAreSafeToQueryAndTake)
{
    Kataglyphis::AsyncModelParse parse;
    EXPECT_FALSE(parse.isRunning());
    EXPECT_FALSE(parse.isFinished());
    EXPECT_EQ(parse.takeResult(), nullptr);
    parse.waitForCompletion();// must not deadlock on a never-started parse
}

TEST(AsyncModelParseUnit, ParsesOffThreadAndHandsBackTheResult)
{
    if (!std::filesystem::exists(test_model())) { GTEST_SKIP() << "test model not present"; }

    Kataglyphis::GltfLoader reference;
    ASSERT_TRUE(reference.parseCpu(test_model()));

    Kataglyphis::AsyncModelParse parse;
    parse.start(test_model());
    spinUntilFinished(parse);
    ASSERT_TRUE(parse.isFinished()) << "the parse never completed";
    ASSERT_TRUE(parse.wasSuccessful());

    const std::unique_ptr<Kataglyphis::GltfLoader> result = parse.takeResult();
    ASSERT_NE(result, nullptr);
    EXPECT_EQ(result->getVertices().size(), reference.getVertices().size());
    EXPECT_EQ(result->getIndices().size(), reference.getIndices().size());
}

TEST(AsyncModelParseUnit, ParsesAGlbOffThreadThroughTheSameLoader)
{
    if (!std::filesystem::exists(test_gltf())) { GTEST_SKIP() << "test glb not present"; }

    Kataglyphis::GltfLoader reference;
    ASSERT_TRUE(reference.parseCpu(test_gltf()));

    Kataglyphis::AsyncModelParse parse;
    parse.start(test_gltf());
    spinUntilFinished(parse);
    ASSERT_TRUE(parse.isFinished()) << "the parse never completed";
    ASSERT_TRUE(parse.wasSuccessful());

    const std::unique_ptr<Kataglyphis::GltfLoader> result = parse.takeResult();
    ASSERT_NE(result, nullptr);
    EXPECT_EQ(result->getVertices().size(), reference.getVertices().size());
    EXPECT_EQ(result->getIndices().size(), reference.getIndices().size());
}

// The worker parses with the options it started with: MikkTSpace splits the quad's two mirrored corners.
TEST(AsyncModelParseUnit, TheWorkerParsesWithTheLoadOptionsItStartedWith)
{
    const std::string quad = Kataglyphis::TestSupport::oxidantGltfFixture("mirrored_uv_quad.gltf");
    ASSERT_TRUE(std::filesystem::exists(quad)) << quad;

    Kataglyphis::AsyncModelParse parse;
    parse.start(quad, Kataglyphis::GltfLoadOptions{ .mikktspaceTangents = true });
    spinUntilFinished(parse);
    ASSERT_TRUE(parse.wasSuccessful());
    const std::unique_ptr<Kataglyphis::GltfLoader> result = parse.takeResult();
    ASSERT_NE(result, nullptr);
    EXPECT_EQ(result->getVertices().size(), 6U) << "the worker dropped the MikkTSpace option";
}

namespace {

// A 2x2 RGB PSD, raw planes: a format OxidANT hands over as the file's bytes for stb.
std::string twoByTwoPsd()
{
    std::string psd("8BPS\0\x01\0\0\0\0\0\0\0\x03\0\0\0\x02\0\0\0\x02\0\x08\0\x03", 26);
    psd.append(12, '\0');// colour mode data, image resources, layer and mask info: all empty
    psd.append(2, '\0');// raw planes
    const std::array<unsigned char, 12> planes = { 255, 255, 0, 0, 0, 0, 255, 255, 0, 0, 0, 0 };
    psd.append(planes.begin(), planes.end());
    return psd;
}

}// namespace

// The device thread decoded a PSD's or PIC's bytes in uploadParsed; every slot must arrive as a chain to copy.
TEST(AsyncModelParseUnit, TheWorkerDecodesEveryTextureSoTheUploadDecodesNone)
{
    const Kataglyphis::TestSupport::ScopedTempDir dir("worker-decode");
    ASSERT_FALSE(dir.path().empty());
    {
        std::ofstream(dir.path() / "card.mtl", std::ios::binary) << "newmtl card\nmap_Kd card.psd\n";
        std::ofstream(dir.path() / "card.obj", std::ios::binary)
          << "mtllib card.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 0 1\nusemtl card\nf 1/1 2/2 3/3\n";
        std::ofstream(dir.path() / "card.psd", std::ios::binary) << twoByTwoPsd();
    }

    Kataglyphis::AsyncModelParse parse;
    parse.start((dir.path() / "card.obj").string());
    spinUntilFinished(parse);
    ASSERT_TRUE(parse.wasSuccessful());
    const std::unique_ptr<Kataglyphis::GltfLoader> result = parse.takeResult();
    ASSERT_NE(result, nullptr);

    EXPECT_NE(result->getTextureDecodeThread(), std::thread::id{}) << "no thread decoded the textures";
    EXPECT_NE(result->getTextureDecodeThread(), std::this_thread::get_id())
      << "the thread that takes the result for the upload decoded the textures";
    ASSERT_EQ(result->getTextures().size(), 1U);
    const Kataglyphis::ParsedTexture &texture = result->getTextures().front();
    ASSERT_EQ(texture.levelCount, 2U) << "the PSD reached the upload undecoded, for the device thread to decode";
    EXPECT_EQ(texture.width, 2U);
    EXPECT_EQ(texture.height, 2U);
    ASSERT_EQ(texture.data.size(), 2U * 2U * 4U + 4U) << "a 2x2 level and its 1x1 halving";
    // Red on the top row, green below: the planes stb read, at full alpha.
    EXPECT_EQ(texture.data[0], 255U);
    EXPECT_EQ(texture.data[1], 0U);
    EXPECT_EQ(texture.data[3], 255U);
    EXPECT_EQ(texture.data[8], 0U);
    EXPECT_EQ(texture.data[9], 255U);
}

TEST(AsyncModelParseUnit, AFailedParseReportsFailureRatherThanEmptyGeometry)
{
    Kataglyphis::AsyncModelParse parse;
    parse.start("no/such/model.obj");
    parse.waitForCompletion();

    EXPECT_TRUE(parse.isFinished()) << "the worker must always publish, even on failure";
    EXPECT_FALSE(parse.wasSuccessful());
    // Failed must differ from "loaded nothing", or a bad path silently empties the scene.
    EXPECT_EQ(parse.takeResult(), nullptr);
}

TEST(AsyncModelParseUnit, StartingASecondParseSupersedesTheFirst)
{
    if (!std::filesystem::exists(test_model())) { GTEST_SKIP() << "test model not present"; }

    // Newest wins when the GUI picks again mid-load; two workers must never write into one loader.
    Kataglyphis::AsyncModelParse parse;
    parse.start(test_model());
    parse.start(test_model());
    parse.waitForCompletion();

    ASSERT_TRUE(parse.wasSuccessful());
    EXPECT_FALSE(parse.isRunning()) << "no worker should be left joinable after the second start";
    const auto result = parse.takeResult();
    ASSERT_NE(result, nullptr);
    EXPECT_GT(result->getVertices().size(), 0U);
}

TEST(AsyncModelParseUnit, TakingAResultLeavesIsFinishedTrue)
{
    // Pinned: taking a result leaves isFinished() true, which Scene::pollModelLoad survives only via its own flag.
    if (!std::filesystem::exists(test_model())) { GTEST_SKIP() << "test model not present"; }

    Kataglyphis::AsyncModelParse parse;
    parse.start(test_model());
    parse.waitForCompletion();
    ASSERT_TRUE(parse.isFinished());

    const auto result = parse.takeResult();
    ASSERT_NE(result, nullptr);
    EXPECT_TRUE(parse.isFinished()) << "takeResult must not reset finished - see Scene::pollModelLoad's own gate";
    EXPECT_TRUE(parse.wasSuccessful());
}

TEST(AsyncModelParseUnit, DestructionJoinsRatherThanDetaches)
{
    if (!std::filesystem::exists(test_model())) { GTEST_SKIP() << "test model not present"; }

    // A detached worker writing into a destroyed loader is a silent use-after-free; ASan catches it here.
    {
        Kataglyphis::AsyncModelParse parse;
        parse.start(test_model());
        // Deliberately no wait: the destructor must handle it.
    }
    SUCCEED() << "destructor returned without a dangling worker";
}
