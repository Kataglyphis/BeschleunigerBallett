module;

#include <filesystem>
#include <glm/glm.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

export module kataglyphis.vulkan.scene_config;

export namespace sceneConfig {
// KATAGLYPHIS_MODEL_OVERRIDE when set, else defaultModelRelativePath(); relative to Resources/.
std::string startupModelRelativePath();
std::string getModelFile();
glm::mat4 getModelMatrix();
std::span<const std::string> getAvailableModelPaths();
std::span<const std::string> getAvailableModelDisplayNames();
// Test seam, called by no engine code: the scan is cached per process, so a row no scan finds is listed by hand, last,
// until removed. Returns its row; a path already listed keeps its own.
int addModelRowForTesting(const std::string &path);
void removeModelRowForTesting(std::string_view path);
// OxidANT's library tooltip: the path, the credit when known, and the double-click unless the row is loaded.
std::string libraryRowTooltip(std::string_view path, std::string_view credit, bool loaded);
// A display name without the shared Models/ prefix; its suffix, so .data() stays null-terminated.
std::string_view belowModelsFolder(std::string_view displayName);
// The scene's model as the editor and its view file name it: library row `row`, else the stem of the unlisted `path`.
std::string_view shownModelName(int row, std::string_view path);
std::string resolveModelPath(const std::string &relativeModelPath);
std::string_view defaultModelRelativePath();
// The library row holding relativePath, or -1 when none does: nothing loaded, or a path the scan does not list.
int modelIndexOf(std::span<const std::string> availablePaths, std::string_view relativePath);
// A command-line or dropped file as the scene loads it: as the library lists it below `resourcesRoot`'s Models/, else
// absolute; none when the system code page cannot name it.
std::optional<std::string> libraryPathFor(const std::filesystem::path &file,
  const std::filesystem::path &resourcesRoot);
std::optional<std::string> libraryPathFor(const std::filesystem::path &file);

/// Result of one walk of a Models directory. `complete` is false iff the walk
/// could not be started or was aborted by an error partway through - a false
/// `complete` means the caller must be free to retry, not treat `paths` as
/// the final answer.
struct ModelScanResult
{
    std::vector<std::string> paths;
    std::vector<std::string> displayNames;
    bool complete;
};

/// Walks `resourcesRoot / "Models"` and collects every supported model file
/// found underneath it. Does not touch any cache - see scanAvailableModels().
ModelScanResult scanModelsUnder(const std::filesystem::path &resourcesRoot);
}// namespace sceneConfig
