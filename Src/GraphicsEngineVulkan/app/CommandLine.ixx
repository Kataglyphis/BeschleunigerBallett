module;

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "environment.hpp"

export module kataglyphis.vulkan.command_line;

import kataglyphis.shared.util.utf8_path;
import kataglyphis.vulkan.model_file_kind;
import kataglyphis.vulkan.scene_config;

export namespace Kataglyphis {

/// What the command line's positional arguments, after the program name, ask the start to load.
struct StartupModelArgument
{
    /// The model to start with, as the scene loads it; empty for KATAGLYPHIS_MODEL_OVERRIDE or the build's default.
    std::string model;
    /// Why the given path is not loaded, for the log; the start then falls back as without one.
    std::string note;
    /// More than one positional argument: a usage error, as an unknown flag is.
    bool tooMany = false;
};

/// The usage line --help and a usage error print.
inline constexpr std::string_view kUsage = "Usage: BeschleunigerBallett [model] [flags]";

/// Whether --help lists the flags `file` defines: abseil's default looks for a file named after the program, and
/// main's flags live in Main.cpp.
inline bool helpListsFlagsOf(std::string_view file)
{
    const std::size_t separator = file.find_last_of("/\\");
    return file.substr(separator == std::string_view::npos ? 0U : separator + 1U) == "Main.cpp";
}

/// Lets a flag be spelt with dashes, as Rust's viewer has them: abseil's names are identifiers. A `--` ends the flags.
inline void takeDashedFlags(std::span<char *const> arguments)
{
    for (char *const argument : arguments) {
        const std::string_view given(argument);
        if (given == "--") { return; }
        if (!given.starts_with("--")) { continue; }
        const std::size_t name_end = std::min(given.find('='), given.size());
        std::ranges::replace(std::span(argument, name_end).subspan(2), '-', '_');
    }
}

/// Rust's viewer takes `[model]` the same way: a file that is not there is reported and the startup chain goes on.
inline StartupModelArgument startupModelArgument(std::span<char *const> positional)
{
    StartupModelArgument argument;
    if (positional.empty()) { return argument; }
    if (positional.size() > 1U) {
        argument.tooMany = true;
        argument.note = "expected at most one model path, got " + std::to_string(positional.size());
        return argument;
    }

    // The argument as given, already in the code page a narrow path takes; the note is UTF-8, as the log and ImGui are.
    const std::filesystem::path path(positional.front());
    const std::string given = Shared::utf8PathText(path);
    std::error_code error;
    if (!std::filesystem::exists(path, error) || error) {
        argument.note = given + " does not exist";
    } else if (!std::filesystem::is_regular_file(path, error) || error) {
        argument.note = given + " is not a file";
    } else if (!isSupportedModelPath(path)) {
        argument.note = given + " is not a .gltf, .glb or .obj file";
    } else if (std::optional<std::string> model = sceneConfig::libraryPathFor(path); model.has_value()) {
        argument.model = std::move(*model);
    } else {
        argument.note = given + " has a full path the system code page cannot name";
    }
    return argument;
}

/// Rust's FETCH_HINT, with this repository's fetch.
inline constexpr std::string_view kFetchHint = "No scene fetched: run cmake -P cmake/FetchAssets.cmake";
inline constexpr std::string_view kModelOverrideEnv = "KATAGLYPHIS_MODEL_OVERRIDE";

/// Rust's startup notes as its one Notice::Hint line: the command line's, then an override that names no file, else
/// the fetch hint for a missing default scene; empty when the model the chain starts with is there.
template<typename ModelExists>
std::string startupNotice(const StartupModelArgument &cli,
  const std::optional<std::string> &modelOverride,
  const ModelExists &modelExists)
{
    if (!cli.model.empty()) { return {}; }
    std::vector<std::string> notes;
    if (!cli.note.empty()) { notes.push_back(cli.note); }
    if (modelOverride.has_value() && !modelOverride->empty()) {
        // The scene loads the override as given, with no fallback, so the default scene is not the start's.
        if (!modelExists(*modelOverride)) {
            notes.push_back(
              std::string(kModelOverrideEnv) + "=" + Shared::utf8PathText(*modelOverride) + " names no file");
        }
    } else if (!modelExists(sceneConfig::defaultModelRelativePath())) {
        notes.emplace_back(kFetchHint);
    }
    std::string notice;
    for (const std::string &note : notes) {
        // Rust joins its notes so.
        if (!notice.empty()) { notice += "  \xC2\xB7  "; }
        notice += note;
    }
    return notice;
}

/// startupNotice over the environment's override and the files below Resources/ the scene would load.
inline std::string startupNotice(const StartupModelArgument &cli)
{
    const auto exists = [](std::string_view model) {
        std::error_code error;
        return std::filesystem::is_regular_file(sceneConfig::resolveModelPath(std::string(model)), error) && !error;
    };
    return startupNotice(cli, antfrastructure::environment::variable(std::string(kModelOverrideEnv)), exists);
}

}// namespace Kataglyphis
