module;
#include <algorithm>
#include <cstdlib>

#include <filesystem>
#include <glm/ext/matrix_float4x4.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/trigonometric.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "environment.hpp"
#include "spdlog/spdlog.h"

module kataglyphis.vulkan.scene_config;

import kataglyphis.vulkan.model_file_kind;
import kataglyphis.shared.util.resource_paths;
import kataglyphis.shared.util.utf8_path;

namespace sceneConfig {

auto resolveModelPath(const std::string &relativeModelPath) -> std::string
{
    // The loaders take the narrow name: a path the ANSI code page cannot hold is skipped with a warning.
    if (const auto resolved = Kataglyphis::Shared::resolveResourceRelativePath(relativeModelPath);
      resolved.has_value()) {
        if (const auto narrow = Kataglyphis::Shared::narrowPath(*resolved); narrow.has_value()) { return *narrow; }
        spdlog::warn("Skipping the model '{}': its path is not representable in the ANSI code page.",
          Kataglyphis::Shared::utf8PathText(*resolved));
    }

    // Nothing matched: return the build-relative candidate so the loaders log a full path.
    std::error_code filesystem_error;
    const std::filesystem::path current_path = std::filesystem::current_path(filesystem_error);
    if (filesystem_error) { return relativeModelPath; }

    std::filesystem::path candidate = current_path;
    candidate += RELATIVE_RESOURCE_PATH;
    candidate /= relativeModelPath;
    if (const auto narrow = Kataglyphis::Shared::narrowPath(candidate); narrow.has_value()) { return *narrow; }
    spdlog::warn("The working directory '{}' is not representable in the ANSI code page; the model stays relative.",
      Kataglyphis::Shared::utf8PathText(current_path));
    return relativeModelPath;
}

namespace {
    auto findResourcesBasePath() -> std::filesystem::path { return Kataglyphis::Shared::resourcesRootOrEmpty(); }

    // Forward slashes on every system, as the default model and the override are written, so one file has one name.
    auto libraryName(const std::filesystem::path &path) -> std::optional<std::string>
    {
        // Rewritten before the code page: a backslash byte there may be half of a character.
        using Char = std::filesystem::path::value_type;
        return Kataglyphis::Shared::narrowPath(std::filesystem::path(path.generic_string<Char>()));
    }

    // UTF-8, as Dear ImGui reads text; the path itself keeps the narrow name the loaders take.
    auto computeModelDisplayName(const std::string &relativePath) -> std::string
    {
        const std::filesystem::path path(relativePath);
        std::string display = Kataglyphis::Shared::utf8PathText(path.stem());
        const std::filesystem::path parent = path.parent_path();
        if (parent.has_relative_path() && parent != "." && !parent.empty()) {
            display = Kataglyphis::Shared::utf8PathText(parent) + "/" + display;
        }
        return display;
    }

    std::vector<std::string> s_cached_model_paths;
    std::vector<std::string> s_cached_model_display_names;
    bool s_models_scanned = false;

    void scanAvailableModels()
    {
        if (s_models_scanned) return;

        sceneConfig::ModelScanResult result = sceneConfig::scanModelsUnder(findResourcesBasePath());
        if (!result.complete) return;

        // Latch only after a completed walk, so an early or failed scan retries instead of reporting no models forever.
        s_models_scanned = true;
        s_cached_model_paths = std::move(result.paths);
        s_cached_model_display_names = std::move(result.displayNames);
    }
}// namespace

auto scanModelsUnder(const std::filesystem::path &resourcesRoot) -> ModelScanResult
{
    ModelScanResult result{ .paths = {}, .displayNames = {}, .complete = false };

    std::error_code ec;
    const std::filesystem::path models_dir = resourcesRoot / "Models";
    if (!std::filesystem::exists(models_dir, ec) || ec) { return result; }

    std::filesystem::recursive_directory_iterator it(
      models_dir, std::filesystem::directory_options::skip_permission_denied, ec);
    if (ec) { return result; }

    const std::filesystem::recursive_directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code entry_ec;
        if (!it->is_regular_file(entry_ec) || entry_ec) { continue; }
        if (!Kataglyphis::isSupportedModelPath(it->path())) { continue; }

        std::error_code rel_ec;
        const std::filesystem::path rel = std::filesystem::relative(it->path(), resourcesRoot, rel_ec);
        if (rel_ec) { continue; }
        // The loaders take the narrow name: a model the ANSI code page cannot hold is skipped, with a warning.
        const std::optional<std::string> narrow = libraryName(rel);
        if (!narrow.has_value()) {
            spdlog::warn("Skipping the model '{}': its name is not representable in the ANSI code page.",
              Kataglyphis::Shared::utf8PathText(rel));
            continue;
        }
        result.paths.push_back(*narrow);
        result.displayNames.push_back(computeModelDisplayName(*narrow));
    }

    result.complete = !ec;
    return result;
}

auto defaultModelRelativePath() -> std::string_view
{
#if NDEBUG
    return "Models/crytek-sponza/sponza_triag.obj";
#else
    // Dinosaurs shows the cascaded shadows: it carries its own ground plane for them to land on.
    return "Models/Dinosaurs/dinosaurs.obj";
#endif
}

auto startupModelRelativePath() -> std::string
{
    // Tests pick a scene for what it measures: the default skeleton's thin bones cast too little shadow to gate on.
    if (auto override_path = antfrastructure::environment::variable("KATAGLYPHIS_MODEL_OVERRIDE");
      override_path.has_value() && !override_path->empty()) {
        return std::move(*override_path);
    }

    return std::string(defaultModelRelativePath());
}

auto getModelFile() -> std::string { return resolveModelPath(startupModelRelativePath()); }

// Identity: a big model scale puts the camera inside the geometry and outgrows a cascade's resolution.
auto getModelMatrix() -> glm::mat4 { return glm::mat4(1.0F); }

auto getAvailableModelPaths() -> std::span<const std::string>
{
    scanAvailableModels();
    return s_cached_model_paths;
}

auto getAvailableModelDisplayNames() -> std::span<const std::string>
{
    scanAvailableModels();
    return s_cached_model_display_names;
}

auto addModelRowForTesting(const std::string &path) -> int
{
    scanAvailableModels();
    if (const int existing = modelIndexOf(s_cached_model_paths, path); existing >= 0) { return existing; }
    s_cached_model_paths.push_back(path);
    s_cached_model_display_names.push_back(computeModelDisplayName(path));
    return static_cast<int>(s_cached_model_paths.size()) - 1;
}

void removeModelRowForTesting(std::string_view path)
{
    const int row = modelIndexOf(s_cached_model_paths, path);
    if (row < 0) { return; }
    s_cached_model_paths.erase(s_cached_model_paths.begin() + row);
    s_cached_model_display_names.erase(s_cached_model_display_names.begin() + row);
}

auto libraryRowTooltip(std::string_view path, std::string_view credit, bool loaded) -> std::string
{
    std::string text = Kataglyphis::Shared::utf8PathText(path);
    if (!credit.empty()) {
        text += '\n';
        text += credit;
    }
    if (!loaded) { text += "\nDouble-click to load"; }
    return text;
}

auto belowModelsFolder(std::string_view displayName) -> std::string_view
{
    for (const std::string_view prefix : { std::string_view("Models/"), std::string_view("Models\\") }) {
        if (displayName.starts_with(prefix)) { return displayName.substr(prefix.size()); }
    }
    return displayName;
}

auto modelIndexOf(std::span<const std::string> availablePaths, std::string_view relativePath) -> int
{
    if (relativePath.empty()) { return -1; }

    // An override may be backslashed, which POSIX paths do not split on, or say "./".
    const auto normalised = [](std::string_view path) {
        std::string slashed(path);
        std::replace(slashed.begin(), slashed.end(), '\\', '/');
        return std::filesystem::path(slashed).lexically_normal();
    };
    const std::filesystem::path wanted = normalised(relativePath);
    for (size_t i = 0; i < availablePaths.size(); ++i) {
        if (normalised(availablePaths[i]) == wanted) { return static_cast<int>(i); }
    }

    // No fallback row: marking a model the scene does not hold is the bug this replaced.
    return -1;
}

auto libraryPathFor(const std::filesystem::path &file, const std::filesystem::path &resourcesRoot)
  -> std::optional<std::string>
{
    std::error_code error;
    const std::filesystem::path absolute =
      std::filesystem::weakly_canonical(std::filesystem::absolute(file, error), error);
    if (error) { return libraryName(file); }
    if (!resourcesRoot.empty()) {
        const std::filesystem::path root = std::filesystem::weakly_canonical(resourcesRoot, error);
        const std::filesystem::path relative = absolute.lexically_relative(root);
        // The scan lists only Models/, and a ".." would leave the root.
        if (!error && !relative.empty() && *relative.begin() == "Models"
            && std::none_of(
              relative.begin(), relative.end(), [](const std::filesystem::path &part) { return part == ".."; })) {
            return libraryName(relative);
        }
    }
    return libraryName(absolute);
}

auto libraryPathFor(const std::filesystem::path &file) -> std::optional<std::string>
{ return libraryPathFor(file, findResourcesBasePath()); }

}// namespace sceneConfig
