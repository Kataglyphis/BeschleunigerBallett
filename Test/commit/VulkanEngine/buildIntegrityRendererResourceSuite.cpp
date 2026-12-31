// Build integrity: resources release before they recreate; descriptors, features and AS rebuilds use helpers.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <regex>
#include <string>
#include <utility>
#include <vector>

#include "BuildIntegrityScan.hpp"

using namespace Kataglyphis::TestSupport::BuildIntegrity;

namespace {

// First non-comment statement in the body of `qualified_name`; assumes its parameter list holds no parentheses.
std::optional<std::string> first_statement_of_function(const std::string &text, const std::string &qualified_name)
{
    const std::string signature = qualified_name + "(";
    const std::size_t sig_pos = text.find(signature);
    if (sig_pos == std::string::npos) { return std::nullopt; }

    std::size_t pos = sig_pos + signature.size();
    int depth = 1;
    while (pos < text.size() && depth > 0) {
        if (text[pos] == '(') {
            ++depth;
        } else if (text[pos] == ')') {
            --depth;
        }
        ++pos;
    }
    if (depth != 0) { return std::nullopt; }

    const std::size_t brace_pos = text.find('{', pos);
    if (brace_pos == std::string::npos) { return std::nullopt; }

    std::size_t body_pos = brace_pos + 1;
    while (body_pos < text.size()) {
        while (body_pos < text.size() && std::isspace(static_cast<unsigned char>(text[body_pos])) != 0) { ++body_pos; }
        if (body_pos + 1 < text.size() && text[body_pos] == '/' && text[body_pos + 1] == '/') {
            const std::size_t newline = text.find('\n', body_pos);
            body_pos = newline == std::string::npos ? text.size() : newline + 1;
            continue;
        }
        break;
    }

    const std::size_t stmt_end = text.find(';', body_pos);
    if (stmt_end == std::string::npos) { return std::nullopt; }
    return text.substr(body_pos, stmt_end - body_pos + 1);
}

}// namespace

// create() must release first, or a second call leaks the old allocation; a text check, as behaviour needs a device.
TEST(BuildIntegrity, ResourceCreateReleasesThePreviousAllocation)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const fs::path vulkan_base_dir = repo_root / "Src" / "GraphicsEngineVulkan" / "vulkan_base";
    const fs::path scene_dir = repo_root / "Src" / "GraphicsEngineVulkan" / "scene";

    struct Target
    {
        fs::path source;
        std::string qualified_name;
        std::string expected_first_statement;
    };
    const std::array<Target, 4> targets = {
        Target{ vulkan_base_dir / "VulkanBuffer.cpp", "Kataglyphis::VulkanBuffer::allocate", "cleanUp();" },
        Target{ vulkan_base_dir / "VulkanImage.cpp", "Kataglyphis::VulkanImage::create", "cleanUp();" },
        Target{ vulkan_base_dir / "VulkanImageView.cpp", "Kataglyphis::VulkanImageView::create", "cleanUp();" },
        Target{ scene_dir / "Texture.cpp", "Kataglyphis::Texture::createTextureSampler", "releaseSampler();" },
    };

    for (const auto &target : targets) {
        const auto text = readFileText(target.source);
        ASSERT_TRUE(text.has_value()) << "could not read " << target.source.string();

        const auto first_statement = first_statement_of_function(*text, target.qualified_name);
        ASSERT_TRUE(first_statement.has_value())
          << target.qualified_name << "(...) definition not found in " << target.source.string();

        EXPECT_EQ(*first_statement, target.expected_first_statement)
          << target.qualified_name << "'s first statement must be " << target.expected_first_statement
          << ", so calling create() on an already-created instance "
             "releases the previous allocation instead of leaking it. Found: \""
          << *first_statement << "\" in " << target.source.string();
    }
}

// Likewise create() must open with releaseGpuResources(), or a second call leaks the layout and pool.
TEST(BuildIntegrity, DescriptorSetGroupCreateReleasesThePreviousAllocation)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const fs::path source = repo_root / "Src" / "GraphicsEngineVulkan" / "vulkan_base" / "DescriptorSetGroup.cpp";
    const auto text = readFileText(source);
    ASSERT_TRUE(text.has_value()) << "could not read " << source.string();

    const auto first_statement = first_statement_of_function(*text, "Kataglyphis::DescriptorSetGroup::create");
    ASSERT_TRUE(first_statement.has_value())
      << "Kataglyphis::DescriptorSetGroup::create(...) definition not found in " << source.string();

    EXPECT_EQ(*first_statement, "releaseGpuResources();")
      << "DescriptorSetGroup::create's first statement must be releaseGpuResources(), so calling create() on an "
         "already-created instance releases the previous layout/pool instead of leaking them. Found: \""
      << *first_statement << "\" in " << source.string();
}

// VUID-vkDestroyImage-image-01000: the view release must precede the createImage() that frees the old image.
TEST(BuildIntegrity, ViewIsReleasedBeforeItsImageOnRecreate)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const fs::path scene_dir = repo_root / "Src" / "GraphicsEngineVulkan" / "scene";

    struct Target
    {
        fs::path source;
        std::string release_needle;
        std::string create_needle;
    };
    const std::array<Target, 2> targets = {
        Target{ scene_dir / "Texture.cpp", "vulkanImageView.cleanUp();", "createImage(in_device," },
        Target{ scene_dir / "sky_box" / "SkyBox.cpp",
          "cubeMapTexture->releaseImageView();",
          "cubeMapTexture->createImage(device," },
    };

    for (const auto &target : targets) {
        const auto text = readFileText(target.source);
        ASSERT_TRUE(text.has_value()) << "could not read " << target.source.string();

        const std::size_t release_pos = text->find(target.release_needle);
        const std::size_t create_pos = text->find(target.create_needle);
        ASSERT_NE(release_pos, std::string::npos)
          << "could not find \"" << target.release_needle << "\" in " << target.source.string();
        ASSERT_NE(create_pos, std::string::npos)
          << "could not find \"" << target.create_needle << "\" in " << target.source.string();

        EXPECT_LT(release_pos, create_pos)
          << target.source.string() << " must release the previous view (\"" << target.release_needle
          << "\") before it recreates the image (\"" << target.create_needle
          << "\"), or the view outlives the image it was created from.";
    }
}

TEST(BuildIntegrity, EngineSourcesDoNotLogRawVulkanHandles)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const fs::path src_root = repo_root / "Src";
    ASSERT_TRUE(sourceExists(src_root)) << "missing " << src_root.string();

    std::vector<std::string> violations;
    std::error_code error;
    for (fs::recursive_directory_iterator it(src_root, error), end; it != end; it.increment(error)) {
        if (error) { break; }
        const fs::path &path = it->path();
        if (!it->is_regular_file(error)) { continue; }
        const auto extension = path.extension();
        if (extension != ".cpp" && extension != ".ixx") { continue; }

        const auto lines = readFileLines(path);
        if (!lines) { continue; }
        std::size_t line_number = 0;
        for (const auto &line : *lines) {
            ++line_number;
            if (line.find("spdlog::") == std::string::npos) { continue; }
            const bool has_vk_cast_to_uint64 = line.find("(uint64_t)(Vk") != std::string::npos;
            const bool has_hex_format_with_vk_cast =
              line.find("0x{:x}") != std::string::npos && line.find("Vk") != std::string::npos;
            if (has_vk_cast_to_uint64 || has_hex_format_with_vk_cast) {
                violations.push_back(
                  fs::relative(path, repo_root).generic_string() + ":" + std::to_string(line_number) + ": " + line);
            }
        }
    }

    EXPECT_TRUE(violations.empty())
      << violations.size()
      << " spdlog call(s) under Src/ log a raw Vulkan handle - these are noise (the validation layers and Vulkan "
         "debug labels already give a better diagnostic) and read as intentional instrumentation; delete them "
         "instead of demoting to spdlog::debug:"
      << joinViolations(violations);
}

// Descriptor triads go through DescriptorSetGroup; the allowlist is anchored on file paths, not line numbers.
TEST(BuildIntegrity, DescriptorSetsAreCreatedThroughDescriptorSetGroup)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const fs::path src_root = repo_root / "Src";
    ASSERT_TRUE(sourceExists(src_root)) << "missing " << src_root.string();

    static const std::array<const char *, 3> kRawDescriptorTypeNames = {
        "vk::DescriptorSetLayoutCreateInfo", "vk::DescriptorPoolCreateInfo", "vk::DescriptorSetAllocateInfo"
    };

    // The class's own file is exempt outright; GUI.cpp's one ImGui pool gets a budget, so a second triad still fails.
    static const std::array<const char *, 1> kExemptFiles = {
        "Src/GraphicsEngineVulkan/vulkan_base/DescriptorSetGroup.cpp"
    };
    static const std::map<std::string, std::size_t> kDescriptorBudgets = {
        { "Src/GraphicsEngineVulkan/gui/GUI.cpp", 1 },
    };

    std::map<std::string, std::size_t> counts;
    std::error_code error;
    for (fs::recursive_directory_iterator it(src_root, error), end; it != end; it.increment(error)) {
        if (error) { break; }
        const fs::path &path = it->path();
        if (!it->is_regular_file(error)) { continue; }
        if (path.extension() != ".cpp") { continue; }

        const std::string relative_file = fs::relative(path, repo_root).generic_string();
        if (std::find(kExemptFiles.begin(), kExemptFiles.end(), relative_file) != kExemptFiles.end()) { continue; }

        const auto lines = readFileLines(path);
        if (!lines) { continue; }
        for (const auto &line : *lines) {
            for (const char *type_name : kRawDescriptorTypeNames) {
                if (line.find(type_name) == std::string::npos) { continue; }
                ++counts[relative_file];
            }
        }
    }

    std::vector<std::string> violations;
    for (const auto &[file, count] : counts) {
        const auto budget_it = kDescriptorBudgets.find(file);
        const std::size_t budget = budget_it == kDescriptorBudgets.end() ? 0 : budget_it->second;
        if (count == budget) { continue; }
        if (count > budget) {
            violations.push_back(file + ": found " + std::to_string(count)
                                  + " hand-rolled descriptor set layout/pool/set triad(s), budget is "
                                  + std::to_string(budget)
                                  + " - declare bindings through DescriptorSetGroup "
                                    "(vulkan_base/DescriptorSetGroup.ixx) via addBinding()/create() instead");
        } else {
            violations.push_back(file + ": found " + std::to_string(count)
                                 + " hand-rolled descriptor set layout/pool/set triad(s), budget is "
                                 + std::to_string(budget) + " - lower the budget in this test");
        }
    }

    EXPECT_TRUE(violations.empty())
      << violations.size()
      << " budget mismatch(es) for hand-rolled descriptor set layout/pool/set triad(s) found under Src/:"
      << joinViolations(violations);
}

TEST(BuildIntegrity, DescriptorBudgetsNameOnlyFilesThatStillHaveTriads)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    static const std::array<const char *, 3> kRawDescriptorTypeNames = {
        "vk::DescriptorSetLayoutCreateInfo", "vk::DescriptorPoolCreateInfo", "vk::DescriptorSetAllocateInfo"
    };
    static const std::map<std::string, std::size_t> kDescriptorBudgets = {
        { "Src/GraphicsEngineVulkan/gui/GUI.cpp", 1 },
    };

    for (const auto &[file, budget] : kDescriptorBudgets) {
        EXPECT_GT(budget, 0u) << file << ": a budgeted file must have a non-zero budget, or it is a dead entry";

        const fs::path path = repo_root / file;
        ASSERT_TRUE(sourceExists(path)) << "budgeted file no longer exists: " << file;

        const auto lines = readFileLines(path);
        ASSERT_TRUE(lines.has_value()) << "could not read " << file;
        std::size_t count = 0;
        for (const auto &line : *lines) {
            for (const char *type_name : kRawDescriptorTypeNames) {
                if (line.find(type_name) != std::string::npos) { ++count; }
            }
        }
        EXPECT_EQ(count, budget) << file << ": budget says " << budget << " but the file currently has " << count;
    }
}

// A fence-waited build made a ray-tracing device's landing frame wait out the frames in flight and the build itself.
TEST(BuildIntegrity, AccelerationStructureBuildsNeverWaitOnTheCpu)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const auto as_manager =
      readFileText(repo_root / "Src/GraphicsEngineVulkan/renderer/accelerationStructures/ASManager.cpp");
    ASSERT_TRUE(as_manager.has_value()) << "could not open ASManager.cpp";
    ASSERT_NE(as_manager->find("submit2("), std::string::npos) << "ASManager no longer submits its builds; update this";
    static const std::array<const char *, 5> kWaits = { "endAndSubmitCommandBuffer(",
        "QueryResultFlagBits::eWait",
        "waitForFences(",
        "waitIdle(",
        "createBufferAndUpload" };
    for (const char *wait : kWaits) {
        EXPECT_EQ(as_manager->find(wait), std::string::npos)
          << "ASManager.cpp calls " << wait << ", which waits for the GPU; submit on the build timeline instead";
    }
    // Every timeline wait goes through waitForBuild, which counts it, so hostWaitCount sees each one.
    const std::size_t helper = as_manager->find("ASManager::waitForBuild(std::uint64_t value)");
    ASSERT_NE(helper, std::string::npos) << "waitForBuild is gone; update this";
    const std::size_t helper_end = as_manager->find("\n}", helper);
    const std::size_t timeline_wait = as_manager->find("waitSemaphores(");
    ASSERT_NE(timeline_wait, std::string::npos) << "the teardown no longer waits for an unfinished build";
    EXPECT_EQ(as_manager->find("waitSemaphores(", timeline_wait + 1), std::string::npos)
      << "a second timeline wait in ASManager.cpp";
    EXPECT_TRUE(helper < timeline_wait && timeline_wait < helper_end) << "a timeline wait outside waitForBuild";
    const std::size_t counted = as_manager->find("++hostWaits;", helper);
    EXPECT_TRUE(counted < timeline_wait) << "waitForBuild does not count its wait";
    // Only cleanUp calls it: a call anywhere else is a wait in a build.
    std::size_t calls = 0;
    for (std::size_t at = as_manager->find("waitForBuild("); at != std::string::npos;
      at = as_manager->find("waitForBuild(", at + 1)) {
        ++calls;
    }
    EXPECT_EQ(calls, 2U) << "waitForBuild is called outside cleanUp";
    EXPECT_LT(as_manager->find("ASManager::cleanUp()"), as_manager->rfind("waitForBuild(lastBuildValue)"))
      << "cleanUp no longer waits through waitForBuild";
}

// AS rebuilds must use refreshAfterSceneChange, or descriptors keep a destroyed TLAS (VUID-vkCmdDispatch-None-08114).
TEST(BuildIntegrity, AccelerationStructureRebuildsGoThroughTheSceneChangeHelper)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const fs::path src_root = repo_root / "Src";
    ASSERT_TRUE(sourceExists(src_root)) << "missing " << src_root.string();

    static const std::array<const char *, 2> kGuardedCalls = { "asManager.createASForScene(", "asManager.createTLAS(" };
    static const char *const kAllowedFile = "Src/GraphicsEngineVulkan/renderer/VulkanRenderer.cpp";
    static const char *const kAllowedFunction = "VulkanRenderer::refreshAfterSceneChange";
    static const std::regex kFunctionSignature(R"(([A-Za-z_][A-Za-z0-9_:]*::[A-Za-z_][A-Za-z0-9_]*)\s*\()");

    std::vector<std::string> violations;
    std::size_t matches_found = 0;
    std::error_code error;
    for (fs::recursive_directory_iterator it(src_root, error), end; it != end; it.increment(error)) {
        if (error) { break; }
        const fs::path &path = it->path();
        if (!it->is_regular_file(error)) { continue; }
        const auto extension = path.extension();
        if (extension != ".cpp" && extension != ".ixx") { continue; }

        const auto lines = readFileLines(path);
        if (!lines) { continue; }
        const std::string relative_file = fs::relative(path, repo_root).generic_string();

        std::size_t line_number = 0;
        int brace_depth = 0;
        std::string current_function;
        bool awaiting_open_brace = false;
        std::string pending_function_name;

        for (const auto &line : *lines) {
            ++line_number;

            if (awaiting_open_brace) {
                if (line.find('{') != std::string::npos) {
                    current_function = pending_function_name;
                    awaiting_open_brace = false;
                } else if (line.find(';') != std::string::npos) {
                    // A declaration/prototype after all, not a definition.
                    awaiting_open_brace = false;
                    pending_function_name.clear();
                }
            } else if (brace_depth == 0 && line.find("::") != std::string::npos) {
                std::smatch match;
                if (std::regex_search(line, match, kFunctionSignature)) {
                    if (line.find('{') != std::string::npos) {
                        // Signature and brace share this line; the brace counting below clears it when the body closes.
                        current_function = match[1].str();
                    } else {
                        pending_function_name = match[1].str();
                        awaiting_open_brace = true;
                    }
                }
            }

            for (const char letter : line) {
                if (letter == '{') {
                    ++brace_depth;
                } else if (letter == '}') {
                    if (brace_depth > 0) { --brace_depth; }
                    if (brace_depth == 0) { current_function.clear(); }
                }
            }

            for (const char *guarded_call : kGuardedCalls) {
                if (line.find(guarded_call) == std::string::npos) { continue; }
                ++matches_found;
                const bool is_allowed =
                  relative_file == kAllowedFile && current_function.find(kAllowedFunction) != std::string::npos;
                if (!is_allowed) {
                    violations.push_back(relative_file + ":" + std::to_string(line_number) + ": " + line);
                }
            }
        }
    }

    ASSERT_GT(matches_found, 0u) << "found zero asManager.createASForScene(...)/asManager.createTLAS(...) call "
                                    "sites under Src/ - the scan itself is broken, or every call site was removed "
                                    "and this gate is now vacuous";

    EXPECT_TRUE(violations.empty())
      << violations.size()
      << " acceleration-structure rebuild(s) bypass VulkanRenderer::refreshAfterSceneChange(), the only place "
         "that retires the replaced structures and marks every image's descriptors stale - route through it "
         "instead of calling "
         "asManager.createASForScene()/createTLAS() directly:"
      << joinViolations(violations);

    const auto header_contents_opt =
      readFileText(repo_root / "Src" / "GraphicsEngineVulkan" / "renderer" / "VulkanRenderer.ixx");
    ASSERT_TRUE(header_contents_opt.has_value()) << "missing VulkanRenderer.ixx";
    const std::string &header_contents = *header_contents_opt;
    ASSERT_NE(header_contents.find("void refreshAfterSceneChange(bool rebuildBottomLevel);"), std::string::npos)
      << "VulkanRenderer::refreshAfterSceneChange is no longer declared in VulkanRenderer.ixx - this gate's "
         "allow-list needs updating if it was renamed or its signature changed";
}

// Feature bits come from availability queries; only the proven hardware-RT block may hardcode true, or startup fails.
TEST(BuildIntegrity, EveryEnabledDeviceFeatureIsCopiedFromAnAvailabilityQuery)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const fs::path vulkan_device_cpp = repo_root / "Src" / "GraphicsEngineVulkan" / "vulkan_base" / "VulkanDevice.cpp";
    const auto lines_opt = readFileLines(vulkan_device_cpp);
    ASSERT_TRUE(lines_opt.has_value()) << "could not open " << vulkan_device_cpp.string();
    const auto &lines = *lines_opt;

    static const std::string kGuard = "if (deviceSupportsHardwareAcceleratedRRT)";
    std::size_t guard_start = lines.size();
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (lines[index].find(kGuard) != std::string::npos) {
            guard_start = index;
            break;
        }
    }
    ASSERT_LT(guard_start, lines.size()) << vulkan_device_cpp.string() << " has no " << kGuard
                                         << " block to check - did the guard get renamed?";

    std::size_t guard_end = lines.size();
    int brace_depth = 0;
    bool guard_body_started = false;
    for (std::size_t index = guard_start; index < lines.size(); ++index) {
        brace_depth += static_cast<int>(std::count(lines[index].begin(), lines[index].end(), '{'));
        brace_depth -= static_cast<int>(std::count(lines[index].begin(), lines[index].end(), '}'));
        if (brace_depth > 0) { guard_body_started = true; }
        if (guard_body_started && brace_depth <= 0) {
            guard_end = index;
            break;
        }
    }
    ASSERT_LT(guard_end, lines.size()) << "could not find the closing '}' of the " << kGuard << " block";

    static const std::regex kHardcodedFeatureBit(
      R"((features1[123]\.\w+|features2\.features\.\w+)\s*=\s*(VK_TRUE|true)\b)");

    std::vector<std::string> violations;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (index >= guard_start && index <= guard_end) { continue; }
        if (std::regex_search(lines[index], kHardcodedFeatureBit)) {
            violations.push_back("VulkanDevice.cpp:" + std::to_string(index + 1) + ": " + lines[index]);
        }
    }

    EXPECT_TRUE(violations.empty())
      << violations.size() << " device feature bit(s) are hardcoded to true outside the " << kGuard
      << " block - every enabled feature must be copied from an availability query so a device that does not "
         "support it degrades instead of failing vkCreateDevice:"
      << joinViolations(violations);
}

// An image-count change must reinit the shadow map too, after initDescriptorResources() recreates the layout it caches.
TEST(BuildIntegrity, EveryPerSwapchainImageSubsystemIsReprovisionedOnImageCountChange)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const fs::path renderer_path = repo_root / "Src" / "GraphicsEngineVulkan" / "renderer" / "VulkanRenderer.cpp";
    const auto renderer_contents_opt = readFileText(renderer_path);
    ASSERT_TRUE(renderer_contents_opt.has_value()) << "could not open " << renderer_path.string();
    const std::string &renderer_contents = *renderer_contents_opt;

    const std::size_t reinit_occurrences = [&renderer_contents] {
        std::size_t count = 0;
        std::size_t pos = 0;
        while ((pos = renderer_contents.find("reinitShadowMapForCurrentSettings", pos)) != std::string::npos) {
            ++count;
            pos += std::string("reinitShadowMapForCurrentSettings").size();
        }
        return count;
    }();

    EXPECT_GE(reinit_occurrences, 3u)
      << "found only " << reinit_occurrences << " occurrence(s) of reinitShadowMapForCurrentSettings in "
      << renderer_path.string()
      << " - expected at least 3 (the definition plus a call from handleShadowResolutionChange and a call from "
         "reprovisionPerImageResources); deleting either call site regresses the swapchain-image-count-change bug "
         "this test guards against.";

    const std::size_t signature_pos = renderer_contents.find("VulkanRenderer::reprovisionPerImageResources(");
    ASSERT_NE(signature_pos, std::string::npos)
      << "VulkanRenderer::reprovisionPerImageResources is no longer defined in " << renderer_path.string();

    const std::size_t body_open = renderer_contents.find('{', signature_pos);
    ASSERT_NE(body_open, std::string::npos)
      << "could not locate the opening brace of VulkanRenderer::reprovisionPerImageResources";

    int brace_depth = 0;
    std::size_t body_close = std::string::npos;
    for (std::size_t i = body_open; i < renderer_contents.size(); ++i) {
        if (renderer_contents[i] == '{') {
            ++brace_depth;
        } else if (renderer_contents[i] == '}') {
            --brace_depth;
            if (brace_depth == 0) {
                body_close = i;
                break;
            }
        }
    }
    ASSERT_NE(body_close, std::string::npos)
      << "could not brace-match the closing '}' of VulkanRenderer::reprovisionPerImageResources";

    const std::string body = renderer_contents.substr(body_open, body_close - body_open + 1);

    const std::size_t init_descriptor_pos = body.find("initDescriptorResources();");
    ASSERT_NE(init_descriptor_pos, std::string::npos)
      << "VulkanRenderer::reprovisionPerImageResources no longer calls initDescriptorResources() - "
         "reinitShadowMapForCurrentSettings must run after it, since CascadedShadowMap::init caches the "
         "sharedRenderDescriptors layout that call (re)creates.";

    const std::size_t reinit_call_pos = body.find("reinitShadowMapForCurrentSettings();");
    ASSERT_NE(reinit_call_pos, std::string::npos)
      << "VulkanRenderer::reprovisionPerImageResources no longer calls reinitShadowMapForCurrentSettings() - "
         "without it, dirShadowMap is never re-provisioned when the swapchain image count changes, so the shadow "
         "pass silently stops rendering for the added images.";

    EXPECT_GT(reinit_call_pos, init_descriptor_pos)
      << "reinitShadowMapForCurrentSettings() is called before initDescriptorResources() inside "
         "reprovisionPerImageResources - CascadedShadowMap::init caches the sharedRenderDescriptors layout handed "
         "to it, so re-initing before initDescriptorResources() replaces that layout would leave it caching the "
         "layout that is about to be destroyed.";
}

// Only the renderer owns a command pool, and the shadow map seeds its host-visible buffers without staging.
TEST(BuildIntegrity, OnlyTheRendererCreatesACommandPool)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    const fs::path engine_root = repo_root / "Src" / "GraphicsEngineVulkan";
    ASSERT_TRUE(sourceExists(engine_root)) << "missing " << engine_root.string();

    std::vector<std::string> files_with_pool_creation;
    std::error_code error;
    for (fs::recursive_directory_iterator it(engine_root, error), end; it != end; it.increment(error)) {
        if (error) { break; }
        const fs::path &path = it->path();
        if (!it->is_regular_file(error)) { continue; }
        if (path.extension() != ".cpp" && path.extension() != ".ixx") { continue; }

        const auto contents = readFileText(path);
        if (!contents) { continue; }
        if (contents->find("createCommandPool(") == std::string::npos) { continue; }

        files_with_pool_creation.push_back(fs::relative(path, repo_root).generic_string());
    }

    static const std::array<const char *, 1> kExpected = { "Src/GraphicsEngineVulkan/renderer/VulkanRenderer.cpp" };
    std::sort(files_with_pool_creation.begin(), files_with_pool_creation.end());

    EXPECT_TRUE(
      std::equal(files_with_pool_creation.begin(), files_with_pool_creation.end(), kExpected.begin(), kExpected.end()))
      << "expected only VulkanRenderer.cpp to create a vk::CommandPool, found:"
      << joinViolations(files_with_pool_creation);
}

// One set of scene targets serves every frame in flight, so none of them is counted out per swapchain image.
TEST(BuildIntegrity, SceneTargetsAreNotMadePerSwapchainImage)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    // The raster paths' targets, the temporal mean's two, FXAA's intermediate and set; per-image sets live elsewhere.
    static const std::array<std::pair<const char *, const char *>, 5> kTargetFiles = { {
      { "Src/GraphicsEngineVulkan/renderer/Rasterizer.cpp", "createDepthAttachment(" },
      { "Src/GraphicsEngineVulkan/renderer/DeferredRasterizer.cpp", "createColorAttachment(" },
      { "Src/GraphicsEngineVulkan/renderer/MotionPass.cpp", "createColorAttachment(" },
      { "Src/GraphicsEngineVulkan/renderer/TemporalStage.cpp", "createColorAttachment(" },
      { "Src/GraphicsEngineVulkan/renderer/FxaaStage.cpp", "createColorAttachment(" },
    } };
    for (const auto &[relative_path, creation] : kTargetFiles) {
        const auto contents = readFileText(repo_root / relative_path);
        ASSERT_TRUE(contents.has_value()) << "missing " << relative_path;
        EXPECT_EQ(contents->find("getNumberSwapChainImages"), std::string::npos)
          << relative_path << " sizes something by the swapchain's image count; its targets are one set";
        EXPECT_NE(contents->find(creation), std::string::npos)
          << relative_path << " no longer calls " << creation << " - the scan no longer sees what it guards";
    }

    const fs::path renderer_path = repo_root / "Src/GraphicsEngineVulkan/renderer/VulkanRenderer.cpp";
    const auto renderer = readFileText(renderer_path);
    ASSERT_TRUE(renderer.has_value()) << "could not open " << renderer_path.string();
    const auto scene_color = function_body_span(*renderer, "Kataglyphis::VulkanRenderer::createSceneColor");
    ASSERT_TRUE(scene_color.has_value()) << "VulkanRenderer::createSceneColor was not found";
    const std::string body = renderer->substr(scene_color->first, scene_color->second - scene_color->first);
    EXPECT_NE(body.find("createColorAttachment(sceneColor"), std::string::npos)
      << "createSceneColor no longer makes the one HDR target";
    EXPECT_NE(body.find("sceneExtent()"), std::string::npos)
      << "the HDR target must be sized by the scene extent, the one place a render scale will change";
    EXPECT_EQ(body.find("getNumberSwapChainImages"), std::string::npos)
      << "createSceneColor counts the HDR target out per swapchain image";
}

// A render scale sizes the scene passes apart from the swapchain, so none of them may read its extent.
TEST(BuildIntegrity, ScenePassesTakeTheSceneExtentNeverTheSwapchains)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    static const std::array<const char *, 13> kScenePasses = {
        "Src/GraphicsEngineVulkan/renderer/Rasterizer.cpp",
        "Src/GraphicsEngineVulkan/renderer/DepthResolvePass.cpp",
        "Src/GraphicsEngineVulkan/renderer/DeferredRasterizer.cpp",
        "Src/GraphicsEngineVulkan/renderer/Raytracing.cpp",
        "Src/GraphicsEngineVulkan/renderer/PathTracing.cpp",
        "Src/GraphicsEngineVulkan/renderer/BloomStage.cpp",
        "Src/GraphicsEngineVulkan/renderer/SsaoStage.cpp",
        "Src/GraphicsEngineVulkan/renderer/SceneBehindStage.cpp",
        "Src/GraphicsEngineVulkan/renderer/MotionPass.cpp",
        "Src/GraphicsEngineVulkan/renderer/TemporalStage.cpp",
        "Src/GraphicsEngineVulkan/renderer/ExposureStage.cpp",
        "Src/GraphicsEngineVulkan/scene/sky_box/SkyBox.cpp",
        "Src/GraphicsEngineVulkan/scene/atmospheric_effects/clouds/Clouds.cpp",
    };
    for (const char *relative_path : kScenePasses) {
        const auto contents = readFileText(repo_root / relative_path);
        ASSERT_TRUE(contents.has_value()) << "missing " << relative_path;
        EXPECT_EQ(contents->find("getSwapChainExtent"), std::string::npos)
          << relative_path << " reads the swapchain's extent; a scene pass draws at VulkanRenderer::sceneExtent()";
    }

    const fs::path renderer_path = repo_root / "Src/GraphicsEngineVulkan/renderer/VulkanRenderer.cpp";
    const auto renderer = readFileText(renderer_path);
    ASSERT_TRUE(renderer.has_value()) << "could not open " << renderer_path.string();
    const auto update = function_body_span(*renderer, "Kataglyphis::VulkanRenderer::updateSceneExtent");
    ASSERT_TRUE(update.has_value()) << "VulkanRenderer::updateSceneExtent was not found";
    EXPECT_NE(
      renderer->substr(update->first, update->second - update->first).find("renderScaleExtent("), std::string::npos)
      << "the scene extent must come from the swapchain's through OxidANT's render scale";
}

// Scene-change uploads go through the upload queue; a fence wait on the graphics queue stalls the landing frame.
TEST(BuildIntegrity, SceneChangeObjectUploadsNeverWaitOnTheCpu)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";
    const fs::path renderer_path = repo_root / "Src/GraphicsEngineVulkan/renderer/VulkanRenderer.cpp";
    const auto renderer = readFileText(renderer_path);
    ASSERT_TRUE(renderer.has_value()) << "could not open " << renderer_path.string();

    const auto build = function_body_span(*renderer, "Kataglyphis::VulkanRenderer::create_object_description_buffer");
    ASSERT_TRUE(build.has_value()) << "create_object_description_buffer was not found";
    const std::string build_body = renderer->substr(build->first, build->second - build->first);
    EXPECT_NE(build_body.find("UploadBatch batch("), std::string::npos)
      << "the object descriptions and lights no longer upload through a batch";
    EXPECT_NE(build_body.find("uploadQueue.get()"), std::string::npos) << "the batch is not on the upload queue";
    static const std::array<const char *, 4> kWaits = {
        "createBufferAndUpload", "endAndSubmitCommandBuffer(", "waitForFences(", "waitIdle("
    };
    for (const char *wait : kWaits) {
        EXPECT_EQ(build_body.find(wait), std::string::npos)
          << "create_object_description_buffer calls " << wait << ", which waits for the GPU";
    }
    EXPECT_NE(build_body.find("objectDescriptionTicket = batch.ticket();"), std::string::npos)
      << "the last fill is not kept for the release to wait for";

    // The old pair is freed only after its last fill, so a fill that has not run yet never writes freed memory.
    const auto rebuild = function_body_span(*renderer, "Kataglyphis::VulkanRenderer::rebuildObjectDescriptions");
    ASSERT_TRUE(rebuild.has_value()) << "rebuildObjectDescriptions was not found";
    EXPECT_NE(
      renderer->substr(rebuild->first, rebuild->second - rebuild->first).find("fill.wait();"), std::string::npos)
      << "the release of the old buffers does not wait for their last fill";
}

// The forward pass's colour samples end with it: stored or sampled, they could not live in a tile's memory alone.
TEST(BuildIntegrity, TheForwardColourSamplesAreTransientInAPassOfOneScope)
{
    const auto rasterizer = readFileText(repoRoot() / "Src" / "GraphicsEngineVulkan" / "renderer" / "Rasterizer.cpp");
    ASSERT_TRUE(rasterizer.has_value()) << "could not open Rasterizer.cpp";
    const std::size_t name = rasterizer->find("\"forward colour samples\"");
    ASSERT_NE(name, std::string::npos) << "Rasterizer.cpp makes no colour samples - the scan broke";
    const std::size_t made = rasterizer->rfind("createSampleTextures()", name);
    ASSERT_NE(made, std::string::npos);
    const std::string making = rasterizer->substr(made, name - made);
    EXPECT_NE(making.find("if (targetSampleUses == ColorSampleUses{}) { color_usage |= "
                          "vk::ImageUsageFlagBits::eTransientAttachment; }"),
      std::string::npos)
      << "a tile-based GPU backs the four samples a pixel with memory that nothing reads, or loses those between a "
         "culled pass's two halves";
}
