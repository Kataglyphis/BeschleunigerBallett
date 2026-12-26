// The Rust editor's command-line model, screenshot size and files, capture fences, drops and fly speed, without a device.

#include <gtest/gtest.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <glm/glm.hpp>
#include <limits>
#include <optional>
#include <regex>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "RepoFiles.hpp"
#include "ScopedEnvVar.hpp"
#include "ScopedLogCapture.hpp"
#include "ScopedTempDir.hpp"
#include "common/SceneUboMarshal.hpp"
#include <stb_image.h>
#include <vulkan/vulkan.hpp>

import kataglyphis.shared.util.utf8_path;
import kataglyphis.vulkan.camera;
import kataglyphis.vulkan.command_line;
import kataglyphis.vulkan.frame_capture;
import kataglyphis.vulkan.gltf_loader;
import kataglyphis.vulkan.gui_renderer_shared_vars;
import kataglyphis.vulkan.gui_scene_shared_vars;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.scene_config;
import kataglyphis.vulkan.screenshot_writer;

namespace {

using Kataglyphis::TestSupport::ScopedTempDir;

vk::Fence fakeFence(std::uint64_t id) { return vk::Fence(std::bit_cast<VkFence>(id)); }

bool writeFile(const std::filesystem::path &path, std::string_view text)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
    return static_cast<bool>(out);
}

Kataglyphis::StartupModelArgument parse(std::vector<std::string> arguments)
{
    std::vector<char *> positional;
    positional.reserve(arguments.size());
    for (std::string &argument : arguments) { positional.push_back(argument.data()); }
    return Kataglyphis::startupModelArgument(std::span<char *const>(positional));
}

struct DecodedPng
{
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
};

std::optional<DecodedPng> readPng(const std::filesystem::path &path)
{
    DecodedPng png;
    int channels = 0;
    stbi_uc *pixels = stbi_load(path.string().c_str(), &png.width, &png.height, &channels, STBI_rgb_alpha);
    if (pixels == nullptr) { return std::nullopt; }
    png.rgba.assign(pixels, pixels + static_cast<std::size_t>(png.width) * static_cast<std::size_t>(png.height) * 4U);
    stbi_image_free(pixels);
    return png;
}

// A name an argument or a variable can hold in the ANSI code page, whose bytes differ from its UTF-8; none in some.
std::optional<std::string> narrowUmlautName()
{ return Kataglyphis::Shared::narrowPath(std::filesystem::path(u8"\u00fcber.glb")); }

constexpr std::string_view kUmlautNameUtf8 =
  "\xC3\xBC"
  "ber.glb";

}// namespace

// Rust's viewer takes the model as its first argument; no argument leaves the startup chain to the environment.
TEST(CommandLineUnit, AnExistingModelIsTheStartupModel)
{
    const ScopedTempDir dir("command-line-model");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path model = dir.path() / "card.gltf";
    ASSERT_TRUE(writeFile(model, "{}"));

    const Kataglyphis::StartupModelArgument none = parse({});
    EXPECT_TRUE(none.model.empty());
    EXPECT_TRUE(none.note.empty());
    EXPECT_FALSE(none.tooMany);

    const Kataglyphis::StartupModelArgument given = parse({ model.string() });
    EXPECT_FALSE(given.tooMany);
    EXPECT_TRUE(given.note.empty()) << given.note;
    std::error_code error;
    EXPECT_TRUE(std::filesystem::equivalent(given.model, model, error)) << given.model;
    EXPECT_TRUE(std::filesystem::path(given.model).is_absolute()) << "outside Resources/ the model stays absolute";
}

// Rust's viewer spells its flags with dashes, abseil's names cannot: both spellings reach the same flag.
TEST(CommandLineUnit, AFlagMayBeSpeltWithDashes)
{
    std::vector<std::string> arguments = { "my-program",
        "--no-preferences",
        "--check_resources",
        "--view=my-views/the-scene.json#a-b",
        "my-scene.glb",
        "-v",
        "--",
        "--no-flag" };
    std::vector<char *> given;
    given.reserve(arguments.size());
    for (std::string &argument : arguments) { given.push_back(argument.data()); }
    Kataglyphis::takeDashedFlags(given);
    EXPECT_EQ(arguments,
      (std::vector<std::string>{ "my-program",
        "--no_preferences",
        "--check_resources",
        "--view=my-views/the-scene.json#a-b",
        "my-scene.glb",
        "-v",
        "--",
        "--no-flag" }));
}

// A file that is not there, or not a model, is reported and the start goes on without it, as Rust's chain does.
TEST(CommandLineUnit, AMissingOrUnusableFileIsReportedAndNotLoaded)
{
    const ScopedTempDir dir("command-line-missing");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path text = dir.path() / "notes.txt";
    ASSERT_TRUE(writeFile(text, "not a model"));

    const Kataglyphis::StartupModelArgument missing = parse({ (dir.path() / "gone.glb").string() });
    EXPECT_TRUE(missing.model.empty());
    EXPECT_FALSE(missing.tooMany);
    EXPECT_NE(missing.note.find("gone.glb does not exist"), std::string::npos) << missing.note;
    if (const auto umlaut = narrowUmlautName(); umlaut.has_value()) {
        EXPECT_EQ(parse({ *umlaut }).note, std::string(kUmlautNameUtf8) + " does not exist")
          << "the log and Dear ImGui read UTF-8";
    }

    const Kataglyphis::StartupModelArgument folder = parse({ dir.path().string() });
    EXPECT_TRUE(folder.model.empty());
    EXPECT_NE(folder.note.find("is not a file"), std::string::npos) << folder.note;

    const Kataglyphis::StartupModelArgument not_a_model = parse({ text.string() });
    EXPECT_TRUE(not_a_model.model.empty());
    EXPECT_NE(not_a_model.note.find("is not a .gltf, .glb or .obj file"), std::string::npos) << not_a_model.note;

    const Kataglyphis::StartupModelArgument two = parse({ text.string(), text.string() });
    EXPECT_TRUE(two.tooMany);
    EXPECT_TRUE(two.model.empty());
}

// A file below Resources/Models loads by the path the library lists, so the library marks its row.
TEST(CommandLineUnit, AModelBelowResourcesModelsGoesByItsLibraryPath)
{
    const ScopedTempDir dir("library-path");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path models = dir.path() / "Resources" / "Models" / "Cards";
    std::error_code error;
    std::filesystem::create_directories(models, error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_TRUE(writeFile(models / "card.glb", ""));
    ASSERT_TRUE(writeFile(dir.path() / "Resources" / "loose.obj", ""));

    const std::filesystem::path root = dir.path() / "Resources";
    const auto library = [](const std::filesystem::path &file, const std::filesystem::path &resources) {
        return sceneConfig::libraryPathFor(file, resources).value_or("");
    };
    EXPECT_EQ(std::filesystem::path(library(models / "card.glb", root)).generic_string(), "Models/Cards/card.glb");
    EXPECT_EQ(sceneConfig::modelIndexOf(
                std::array<std::string, 1>{ "Models/Cards/card.glb" }, library(models / "card.glb", root)),
      0);
    // The scan lists Models/ alone, and a file outside the root stays absolute.
    EXPECT_TRUE(std::filesystem::path(library(root / "loose.obj", root)).is_absolute());
    EXPECT_TRUE(std::filesystem::path(library(models / "card.glb", dir.path() / "Other")).is_absolute());
}

// Rust's startup Notice::Hint: one line for each link of the chain it could not use, none when the start has its model.
TEST(CommandLineUnit, TheStartupNoticeNamesWhatTheChainCouldNotUse)
{
    std::vector<std::string> present{ std::string(sceneConfig::defaultModelRelativePath()), "Models/Cards/card.glb" };
    const auto exists = [&present](std::string_view model) {
        return std::find(present.begin(), present.end(), model) != present.end();
    };
    const Kataglyphis::StartupModelArgument none;
    const Kataglyphis::StartupModelArgument missing{ .model = {}, .note = "gone.glb does not exist", .tooMany = false };
    const Kataglyphis::StartupModelArgument given{ .model = "/abs/card.glb", .note = {}, .tooMany = false };

    EXPECT_EQ(Kataglyphis::startupNotice(none, std::nullopt, exists), "");
    EXPECT_EQ(Kataglyphis::startupNotice(none, std::string(), exists), "") << "an empty override counts as unset";
    EXPECT_EQ(Kataglyphis::startupNotice(missing, std::nullopt, exists), "gone.glb does not exist");
    EXPECT_EQ(Kataglyphis::startupNotice(none, std::string("Models/Cards/card.glb"), exists), "");
    EXPECT_EQ(Kataglyphis::startupNotice(missing, std::string("Models/gone.obj"), exists),
      "gone.glb does not exist  \xC2\xB7  KATAGLYPHIS_MODEL_OVERRIDE=Models/gone.obj names no file");
    if (const auto umlaut = narrowUmlautName(); umlaut.has_value()) {
        EXPECT_EQ(Kataglyphis::startupNotice(none, umlaut, exists),
          "KATAGLYPHIS_MODEL_OVERRIDE=" + std::string(kUmlautNameUtf8) + " names no file");
    }

    // The scenes are not fetched: Rust's FETCH_HINT, behind the command line's note, and none for a model given.
    present = { "Models/Cards/card.glb" };
    EXPECT_EQ(Kataglyphis::startupNotice(none, std::nullopt, exists), Kataglyphis::kFetchHint);
    EXPECT_EQ(Kataglyphis::startupNotice(missing, std::nullopt, exists),
      "gone.glb does not exist  \xC2\xB7  " + std::string(Kataglyphis::kFetchHint));
    EXPECT_EQ(Kataglyphis::startupNotice(given, std::nullopt, exists), "");
    EXPECT_EQ(Kataglyphis::startupNotice(none, std::string("Models/Cards/card.glb"), exists), "")
      << "the override is what loads, so the default scene's absence is no note";
}

// The environment's override and the files below Resources/ are what the start notice reads.
TEST(CommandLineUnit, TheStartupNoticeReadsTheOverrideAndTheResources)
{
    const ScopedTempDir dir("startup-notice");
    ASSERT_FALSE(dir.path().empty());
    const Kataglyphis::StartupModelArgument missing = parse({ (dir.path() / "gone.glb").string() });
    {
        const Kataglyphis::TestSupport::ScopedEnvVar rig(
          "KATAGLYPHIS_MODEL_OVERRIDE", "Models/ShadowTest/shadow_rig.obj");
        EXPECT_EQ(Kataglyphis::startupNotice(missing), missing.note);
    }
    const std::string gone = (dir.path() / "gone.obj").string();
    const Kataglyphis::TestSupport::ScopedEnvVar override_gone("KATAGLYPHIS_MODEL_OVERRIDE", gone.c_str());
    EXPECT_EQ(Kataglyphis::startupNotice(Kataglyphis::StartupModelArgument{}),
      "KATAGLYPHIS_MODEL_OVERRIDE=" + gone + " names no file");
}

// OxidANT's load lines through the bridge: the file's stem, as Rust's library leaf names a file, and its wording.
TEST(LoadNoticeUnit, TheLoadLinesAreOxidantsForTheFilesStem)
{
    EXPECT_EQ(
      Kataglyphis::loadParsingText("Models/GltfTest/two_primitives.gltf"), "Loading two_primitives  \xC2\xB7  parsing");
    EXPECT_EQ(Kataglyphis::loadParsingText("/abs/Dinosaurs/dinosaurs.obj"), "Loading dinosaurs  \xC2\xB7  parsing");
    EXPECT_EQ(Kataglyphis::loadUploadingText("Models/GltfTest/two_primitives.gltf"),
      "Loading two_primitives  \xC2\xB7  uploading");
    EXPECT_EQ(Kataglyphis::loadFailedText("Models/broken.gltf", "EOF while parsing a value at line 1 column 12"),
      "Could not load broken: EOF while parsing a value at line 1 column 12");
    // A dropped name no code page holds arrives as a path, whose stem the bridge reads as UTF-8.
    EXPECT_EQ(Kataglyphis::loadFailedText(std::filesystem::path(u8"card-\U0001F600.glb"), "x"),
      "Could not load card-\xF0\x9F\x98\x80: x");
}

// Rust's notice_text: the load in flight first and muted, else the notice, amber for a hint and red for an error.
TEST(LoadNoticeUnit, TheLoadInFlightComesBeforeTheNoticeInItsTone)
{
    using Kataglyphis::VulkanRendererInternals::FrontendShared::NoticeKind;
    using Kataglyphis::VulkanRendererInternals::FrontendShared::NoticeTone;
    using Kataglyphis::VulkanRendererInternals::FrontendShared::noticeLine;
    Kataglyphis::VulkanRendererInternals::FrontendShared::RendererFeedback feedback;
    EXPECT_FALSE(noticeLine(feedback).has_value());

    feedback.notice = "No scene fetched";
    ASSERT_TRUE(noticeLine(feedback).has_value());
    EXPECT_EQ(noticeLine(feedback)->text, "No scene fetched");
    EXPECT_EQ(noticeLine(feedback)->tone, NoticeTone::Warning);
    feedback.noticeKind = NoticeKind::Error;
    EXPECT_EQ(noticeLine(feedback)->tone, NoticeTone::Danger);

    feedback.loadProgress = "Loading card  \xC2\xB7  parsing";
    EXPECT_EQ(noticeLine(feedback)->text, feedback.loadProgress) << "the notice came before the load in flight";
    EXPECT_EQ(noticeLine(feedback)->tone, NoticeTone::Muted);
    feedback.notice.clear();
    EXPECT_EQ(noticeLine(feedback)->text, feedback.loadProgress);
}

// A failed load names its model and OxidANT's reason once, and says whether it would have replaced the scene.
TEST(LoadNoticeUnit, AFailedLoadNamesItsModelAndItsReasonOnce)
{
    const ScopedTempDir dir("load-failure");
    ASSERT_FALSE(dir.path().empty());
    const std::string broken = (dir.path() / "broken.gltf").string();
    {
        std::ofstream out(broken, std::ios::binary | std::ios::trunc);
        out << "{ \"asset\": not a glTF";
        ASSERT_TRUE(static_cast<bool>(out));
    }
    const std::string empty = (dir.path() / "empty.gltf").string();
    {
        std::ofstream out(empty, std::ios::binary | std::ios::trunc);
        out << R"({ "asset": { "version": "2.0" }, "scene": 0, "scenes": [ { "nodes": [] } ] })";
        ASSERT_TRUE(static_cast<bool>(out));
    }
    const auto settle = [](Kataglyphis::Scene &scene) {
        for (int poll = 0; poll < 2000 && scene.isModelLoadPending(); ++poll) {
            EXPECT_FALSE(scene.pollModelLoad({}, {}));
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return !scene.isModelLoadPending();
    };

    Kataglyphis::Scene scene(Kataglyphis::GltfLoadOptions{}, broken);
    EXPECT_TRUE(scene.pendingModelLoadPath().empty());
    EXPECT_FALSE(scene.takeModelLoadFailure().has_value());
    scene.beginModelLoadAsync();
    EXPECT_EQ(scene.pendingModelLoadPath(), broken);
    ASSERT_TRUE(settle(scene)) << "the parse of a broken file never ended";
    EXPECT_TRUE(scene.pendingModelLoadPath().empty());
    std::optional<Kataglyphis::ModelLoadFailure> failure = scene.takeModelLoadFailure();
    ASSERT_TRUE(failure.has_value()) << "the startup load failed without a word";
    EXPECT_EQ(failure->modelPath, broken);
    EXPECT_FALSE(failure->error.empty()) << "OxidANT's reason did not reach the scene";
    EXPECT_FALSE(failure->replacesScene);
    EXPECT_FALSE(scene.takeModelLoadFailure().has_value()) << "one failure was reported twice";

    scene.beginModelReplaceAsync(empty);
    EXPECT_EQ(scene.pendingModelLoadPath(), empty);
    ASSERT_TRUE(settle(scene));
    failure = scene.takeModelLoadFailure();
    ASSERT_TRUE(failure.has_value()) << "a model with no triangles failed without a word";
    EXPECT_EQ(failure->modelPath, empty);
    EXPECT_NE(failure->error.find("triangle"), std::string::npos) << failure->error;
    EXPECT_TRUE(failure->replacesScene);
}

// A dropped name the Windows code page cannot hold is refused; path::string() threw there, ending the engine.
TEST(CommandLineUnit, ANameTheCodePageCannotHoldIsRefusedOrNamedExactly)
{
    const ScopedTempDir dir("narrow-path");
    ASSERT_FALSE(dir.path().empty());
    // No ANSI code page holds the emoji; Linux and a UTF-8 Windows name it.
    const std::filesystem::path model = dir.path() / std::filesystem::path(u8"card-\U0001F600.glb");
    ASSERT_TRUE(writeFile(model, ""));
    const std::optional<std::string> named = sceneConfig::libraryPathFor(model, dir.path() / "Resources");
    if (named.has_value()) {
        std::error_code error;
        EXPECT_TRUE(std::filesystem::equivalent(std::filesystem::path(*named), model, error))
          << *named << " names another file";
    }
#if !defined(_WIN32)
    EXPECT_TRUE(named.has_value()) << "a UTF-8 file system names every path";
#endif
    EXPECT_EQ(
      Kataglyphis::Shared::narrowPath(std::filesystem::path("Models/card.glb")).value_or(""), "Models/card.glb");
    EXPECT_EQ(Kataglyphis::Shared::utf8PathText(std::filesystem::path(u8"\u00fcber.glb")), kUmlautNameUtf8);
}

// --help lists main's flags: abseil's default filter looked for a file named after the program and printed none.
TEST(CommandLineUnit, HelpListsTheFlagsOfMainCpp)
{
    EXPECT_TRUE(Kataglyphis::helpListsFlagsOf("/src/BeschleunigerBallett/Src/GraphicsEngineVulkan/Main.cpp"));
    EXPECT_TRUE(Kataglyphis::helpListsFlagsOf("C:\\src\\Src\\GraphicsEngineVulkan\\Main.cpp"));
    EXPECT_TRUE(Kataglyphis::helpListsFlagsOf("Main.cpp"));
    EXPECT_FALSE(Kataglyphis::helpListsFlagsOf("absl/flags/internal/usage.cc")) << "abseil's own flags stay out";
    EXPECT_FALSE(Kataglyphis::helpListsFlagsOf("Src/GraphicsEngineVulkan/NotMain.cpp"));
    EXPECT_NE(Kataglyphis::kUsage.find("BeschleunigerBallett [model]"), std::string_view::npos) << "the program's name";
}

// The Rust viewer's names: screenshot-000.png first, then the first number not taken.
TEST(ScreenshotWriterUnit, ShotsAreOpaquePngsNumberedFromZero)
{
    const ScopedTempDir dir("screenshot-names");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path shots = dir.path() / "screenshots";
    EXPECT_EQ(Kataglyphis::nextScreenshotPath(shots), shots / "screenshot-000.png");

    // Three by two, see-through: a swapchain's alpha must not reach the file.
    std::vector<std::uint8_t> rgba(3U * 2U * 4U);
    for (std::size_t i = 0; i < rgba.size(); ++i) { rgba[i] = static_cast<std::uint8_t>(i % 4U == 3U ? 0U : i * 9U); }

    const std::optional<std::filesystem::path> first = Kataglyphis::saveScreenshotPng(shots, rgba, 3, 2);
    ASSERT_TRUE(first.has_value()) << "the folder is made and the first shot written";
    EXPECT_EQ(*first, shots / "screenshot-000.png");
    const std::optional<std::filesystem::path> second = Kataglyphis::saveScreenshotPng(shots, rgba, 3, 2);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(*second, shots / "screenshot-001.png");

    const std::optional<DecodedPng> png = readPng(*first);
    ASSERT_TRUE(png.has_value()) << "the shot is no PNG stb can read";
    EXPECT_EQ(png->width, 3);
    EXPECT_EQ(png->height, 2);
    ASSERT_EQ(png->rgba.size(), rgba.size());
    for (std::size_t i = 0; i < rgba.size(); ++i) {
        const int expected = (i % 4U == 3U) ? 255 : static_cast<int>(rgba[i]);
        EXPECT_EQ(static_cast<int>(png->rgba[i]), expected) << "byte " << i;
    }
}

// The .hdr twin: radiance past 1 stays, and the numbers are the .hdr files' own.
TEST(ScreenshotWriterUnit, TheScenesLightIsSavedAsARadianceFile)
{
    const ScopedTempDir dir("screenshot-hdr");
    ASSERT_FALSE(dir.path().empty());
    // One texel as half floats, low byte first: red 4, green 1, blue 0.5, alpha 1.
    const std::vector<std::uint8_t> texel{ 0x00, 0x44, 0x00, 0x3C, 0x00, 0x38, 0x00, 0x3C };
    Kataglyphis::ScreenshotWriter writer;
    writer.writeHdr(dir.path() / "shots", texel, 1, 1);
    writer.wait();
    const std::string bytes =
      Kataglyphis::TestSupport::readFileText(dir.path() / "shots" / "screenshot-000.hdr").value_or("");
    EXPECT_TRUE(bytes.starts_with("#?RADIANCE")) << "no Radiance header";
    // RGBE: a shared exponent of 128 + 3 scales the bytes by 1/32.
    ASSERT_GE(bytes.size(), 4U);
    EXPECT_EQ(bytes.substr(bytes.size() - 4U), std::string("\x80\x20\x10\x83", 4));
    EXPECT_FALSE(Kataglyphis::saveScreenshotHdr(dir.path(), texel, 2, 1).has_value()) << "one texel is no 2x1 image";
}

// A failed step leaves no file behind and says so; the writer thread finishes before wait() returns.
TEST(ScreenshotWriterUnit, AFailedSaveWritesNothingAndTheWorkerJoins)
{
    const ScopedTempDir dir("screenshot-failures");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path blocker = dir.path() / "blocked";
    ASSERT_TRUE(writeFile(blocker, "a file where the folder should go"));
    const std::vector<std::uint8_t> pixel{ 1, 2, 3, 4 };
    EXPECT_FALSE(Kataglyphis::saveScreenshotPng(blocker, pixel, 1, 1).has_value());
    EXPECT_FALSE(Kataglyphis::saveScreenshotPng(dir.path(), pixel, 2, 1).has_value()) << "4 bytes are no 2x1 image";
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "screenshot-000.png"));

    Kataglyphis::ScreenshotWriter writer;
    writer.write(dir.path() / "async", pixel, 1, 1);
    writer.wait();
    EXPECT_TRUE(std::filesystem::exists(dir.path() / "async" / "screenshot-000.png"));
}

TEST(ScreenshotWriterUnit, AShotInAFolderTheCodePageCannotHoldIsSavedAndNamedInUtf8)
{
    const ScopedTempDir dir("screenshot-odd-folder");
    ASSERT_FALSE(dir.path().empty());
    const Kataglyphis::TestSupport::ScopedLogCapture log;
    const std::optional<std::filesystem::path> saved = Kataglyphis::saveScreenshotPng(
      dir.path() / std::filesystem::path(u8"shots-\U0001F600"), std::vector<std::uint8_t>{ 1, 2, 3, 4 }, 1, 1);
    ASSERT_TRUE(saved.has_value());
    EXPECT_TRUE(std::filesystem::exists(*saved));
    const bool named = std::ranges::any_of(log.records(), [](const auto &record) {
        return record.text.starts_with("Saved ") && record.text.find("shots-\xF0\x9F\x98\x80") != std::string::npos;
    });
    EXPECT_TRUE(named) << "the log does not name the shot";
}

// A second shot queues behind the first's encode instead of joining it on the frame thread; both land in order.
TEST(ScreenshotWriterUnit, AWriteNeverWaitsForTheShotBeforeIt)
{
    const ScopedTempDir dir("screenshot-queue");
    ASSERT_FALSE(dir.path().empty());
    // Noise, so the encode cannot shortcut: about a megabyte of RGBA8.
    constexpr std::uint32_t kSide = 512U;
    std::vector<std::uint8_t> noise(static_cast<std::size_t>(kSide) * kSide * 4U);
    std::uint32_t state = 0x9E3779B9U;
    for (std::uint8_t &byte : noise) {
        state ^= state << 13U;
        state ^= state >> 17U;
        state ^= state << 5U;
        byte = static_cast<std::uint8_t>(state);
    }
    const std::vector<std::uint8_t> pixel{ 9, 8, 7, 255 };

    Kataglyphis::ScreenshotWriter writer;
    const auto start = std::chrono::steady_clock::now();
    writer.write(dir.path(), noise, kSide, kSide);
    const auto first_queued = std::chrono::steady_clock::now();
    writer.write(dir.path(), pixel, 1, 1);
    const auto second_queued = std::chrono::steady_clock::now();
    writer.wait();
    const auto written = std::chrono::steady_clock::now();

    // Joining the first encode would hold the second write for most of the whole run.
    EXPECT_LT((second_queued - first_queued) * 4, written - start)
      << "the second write waited for the first shot's encode";
    const std::optional<DecodedPng> first = readPng(dir.path() / "screenshot-000.png");
    const std::optional<DecodedPng> second = readPng(dir.path() / "screenshot-001.png");
    ASSERT_TRUE(first.has_value() && second.has_value()) << "wait() returned before both shots were on disk";
    EXPECT_EQ(first->width, static_cast<int>(kSide)) << "the shots were written out of order";
    EXPECT_EQ(second->width, 1);
}

// The frame loop polls the copy's own frame, bound once; a later frame still running is no reason to keep waiting.
TEST(CaptureFenceUnit, TheCopysOwnFrameSaysItFinishedNotTheNewestOne)
{
    const vk::Fence copy_frame = fakeFence(1U);
    const vk::Fence next_frame = fakeFence(2U);
    const vk::Fence newest_frame = fakeFence(3U);
    std::vector<vk::Fence> signalled;
    const auto status = [&signalled](vk::Fence fence) {
        return std::find(signalled.begin(), signalled.end(), fence) != signalled.end() ? vk::Result::eSuccess
                                                                                       : vk::Result::eNotReady;
    };

    Kataglyphis::CaptureFence copy;
    EXPECT_FALSE(copy.finished(status)) << "nothing recorded, nothing finished";
    copy.recorded();
    copy.submitted(copy_frame);
    // A GPU-bound loop has submitted the frames after it, which have not finished when the next frame polls.
    copy.submitted(next_frame);
    copy.submitted(newest_frame);
    EXPECT_EQ(copy.waitFence(), copy_frame) << "a later submit rebound the copy to its own frame";
    EXPECT_FALSE(copy.finished(status));
    signalled = { copy_frame };
    EXPECT_TRUE(copy.finished(status)) << "the copy's frame finished, so a poll must collect it without a wait";
}

// Each frame waits on its slot's fence and resets it for its own submit; a copy that fence guarded has finished.
TEST(CaptureFenceUnit, TheSlotsWaitBeforeItsResetFinishesTheCopy)
{
    const vk::Fence slot_a = fakeFence(1U);
    const vk::Fence slot_b = fakeFence(2U);
    const auto never = [](vk::Fence) { return vk::Result::eNotReady; };

    Kataglyphis::CaptureFence copy;
    copy.recorded();
    copy.submitted(slot_a);
    copy.submitted(slot_b);
    copy.waited(slot_b);
    EXPECT_FALSE(copy.finished(never)) << "another slot's wait says nothing of the copy";
    copy.waited(slot_a);
    // Reset and submitted again, slot A's fence now answers for a newer frame.
    EXPECT_TRUE(copy.finished(never));
    EXPECT_FALSE(copy.waitFence()) << "take() must not wait on a fence a newer frame reuses";
    EXPECT_TRUE(copy.pending());
    EXPECT_TRUE(copy.wasSubmitted());
}

// A frame dropped before its submit leaves the staging buffer unwritten, so nothing may be saved from it.
TEST(CaptureFenceUnit, ACopyWhoseFrameNeverReachedTheQueueIsDropped)
{
    const vk::Fence slot = fakeFence(1U);
    const auto never = [](vk::Fence) { return vk::Result::eNotReady; };

    Kataglyphis::CaptureFence copy;
    copy.recorded();
    EXPECT_TRUE(copy.abandon());
    EXPECT_FALSE(copy.pending());
    EXPECT_FALSE(copy.abandon()) << "nothing was left to drop";
    copy.submitted(slot);
    EXPECT_FALSE(copy.pending()) << "a submit with nothing recorded bound a copy";

    copy.recorded();
    copy.drained();
    EXPECT_FALSE(copy.pending()) << "a drain kept a copy that never reached the queue";
    copy.recorded();
    copy.submitted(slot);
    EXPECT_FALSE(copy.abandon()) << "a submitted copy is no frame's to drop";
    copy.drained();
    EXPECT_TRUE(copy.finished(never)) << "a drain finished the submitted copy";
}

// A drop while a parse runs waits for it instead of joining it on the frame thread; the newest one wins.
TEST(ModelReplaceUnit, AReplaceDuringARunningParseWaitsWithoutJoiningIt)
{
    const ScopedTempDir dir("replace-queue");
    ASSERT_FALSE(dir.path().empty());
    // Many megabytes of triangles, so the parse outlasts the two calls below by far.
    const std::filesystem::path big = dir.path() / "big.obj";
    {
        std::ofstream out(big, std::ios::binary | std::ios::trunc);
        constexpr int kSide = 360;
        for (int y = 0; y < kSide; ++y) {
            for (int x = 0; x < kSide; ++x) { out << "v " << x << ' ' << y << " 0\n"; }
        }
        for (int y = 0; y + 1 < kSide; ++y) {
            for (int x = 0; x + 1 < kSide; ++x) {
                const int corner = y * kSide + x + 1;
                out << "f " << corner << ' ' << corner + 1 << ' ' << corner + kSide << '\n';
            }
        }
        ASSERT_TRUE(static_cast<bool>(out));
    }

    Kataglyphis::Scene scene;
    scene.beginModelReplaceAsync(big.string());
    ASSERT_TRUE(scene.isModelLoadPending());
    EXPECT_FALSE(scene.queuedModelReplace().has_value());
    scene.beginModelReplaceAsync("first-drop.glb");
    scene.beginModelReplaceAsync("second-drop.glb");
    ASSERT_TRUE(scene.queuedModelReplace().has_value()) << "the replace started at once, joining the running parse";
    EXPECT_EQ(*scene.queuedModelReplace(), "second-drop.glb") << "the newest drop must win";
    EXPECT_TRUE(scene.isModelLoadPending());
}

// The Camera tab's Fly speed is OxidANT's: 10 by default, 0.001 to 1e6, and the camera travels that far a second.
TEST(FlySpeedUnit, TheSpeedSetsTheCamerasTravelPerSecond)
{
    const GUISceneSharedVars defaults;
    const Camera untouched;
    EXPECT_FLOAT_EQ(defaults.camera_fly_speed, kDefaultCameraFlySpeed);
    EXPECT_FLOAT_EQ(untouched.get_movement_speed(), defaults.camera_fly_speed) << "the tab and the camera disagree";

    EXPECT_FLOAT_EQ(Kataglyphis::cameraFlySpeed(42.0F), 42.0F);
    EXPECT_FLOAT_EQ(Kataglyphis::cameraFlySpeed(-3.0F), kMinCameraFlySpeed);
    EXPECT_FLOAT_EQ(Kataglyphis::cameraFlySpeed(5.0e6F), kMaxCameraFlySpeed);
    EXPECT_FLOAT_EQ(Kataglyphis::cameraFlySpeed(std::numeric_limits<float>::quiet_NaN()), kDefaultCameraFlySpeed);

    for (const float speed : { 0.5F, 40.0F }) {
        Camera camera;
        camera.set_movement_speed(Kataglyphis::cameraFlySpeed(speed));
        const glm::vec3 start = camera.get_camera_position();
        std::array<bool, GLFW_KEY_LAST + 1> keys{};
        keys[GLFW_KEY_W] = true;
        for (int step = 0; step < 4; ++step) { camera.key_control(keys, 0.25F); }
        EXPECT_NEAR(glm::length(camera.get_camera_position() - start), speed, speed * 1e-4F)
          << "a second of W at " << speed << " units per second";
    }
}

// A row of the library leaves out the folder that all of them share.
TEST(ModelNameUnit, ALibraryRowLeavesOutTheModelsFolder)
{
    EXPECT_EQ(sceneConfig::belowModelsFolder("Models/Dinosaurs/dinosaurs"), "Dinosaurs/dinosaurs");
    EXPECT_EQ(sceneConfig::belowModelsFolder("Models\\Dinosaurs/dinosaurs"), "Dinosaurs/dinosaurs");
    EXPECT_EQ(sceneConfig::belowModelsFolder("Scenes/Models/a"), "Scenes/Models/a");
}

// OxidANT's library tooltip, a_tooltip_names_the_path_the_credit_and_the_double_click, word for word.
TEST(LibraryTooltipUnit, ARowNamesThePathTheCreditAndTheDoubleClickAsRustsDoes)
{
    constexpr std::string_view path = "resources/scenes/Colosseum-gltf/Colosseum-gltf.gltf";
    constexpr std::string_view credit = "Colosseum by Sulo456, CC BY 4.0";
    EXPECT_EQ(sceneConfig::libraryRowTooltip(path, credit, false),
      "resources/scenes/Colosseum-gltf/Colosseum-gltf.gltf\nColosseum by Sulo456, CC BY 4.0\nDouble-click to load");
    EXPECT_EQ(sceneConfig::libraryRowTooltip(path, credit, true),
      "resources/scenes/Colosseum-gltf/Colosseum-gltf.gltf\nColosseum by Sulo456, CC BY 4.0");
    EXPECT_EQ(sceneConfig::libraryRowTooltip(path, {}, false),
      "resources/scenes/Colosseum-gltf/Colosseum-gltf.gltf\nDouble-click to load");
}

// An OBJ has no copyright field, so only the ATTRIBUTION.txt AssetANT packs beside it credits it before a load.
TEST(LibraryTooltipUnit, AModelIsCreditedBeforeItLoadsByItsCopyrightElseTheAttributionBesideIt)
{
    const ScopedTempDir dir("library-credit");
    ASSERT_FALSE(dir.path().empty());
    const std::filesystem::path obj = dir.path() / "triangle.obj";
    const std::filesystem::path gltf = dir.path() / "credited.gltf";
    ASSERT_TRUE(writeFile(obj, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"));
    ASSERT_TRUE(writeFile(gltf, R"({"asset": {"version": "2.0", "copyright": "Colosseum by Sulo456, CC BY 4.0"}})"));
    EXPECT_EQ(Kataglyphis::modelCredit(obj), "");
    ASSERT_TRUE(writeFile(dir.path() / "ATTRIBUTION.txt", "License:     CC BY 4.0\r\nAttribution: Somebody\r\n"));
    EXPECT_EQ(Kataglyphis::modelCredit(obj), "Somebody, CC BY 4.0");
    EXPECT_EQ(Kataglyphis::modelCredit(gltf), "Colosseum by Sulo456, CC BY 4.0") << "the copyright wins";
    EXPECT_EQ(Kataglyphis::modelCredit(dir.path() / "missing.glb"), "Somebody, CC BY 4.0") << "read from the folder";
}
