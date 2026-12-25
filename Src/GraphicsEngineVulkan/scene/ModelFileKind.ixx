module;

#include <algorithm>
#include <filesystem>
#include <string>

export module kataglyphis.vulkan.model_file_kind;

namespace {

/// Lowercased `std::filesystem::path::extension()` - the classification key
/// isSupportedModelPath uses. Deliberately not `ends_with` on the whole path,
/// which misroutes a path like "C:/assets.glb/model.obj".
std::u8string lowercaseExtension(const std::filesystem::path &path)
{
    std::u8string extension = path.extension().u8string();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](char8_t c) {
        return c >= u8'A' && c <= u8'Z' ? static_cast<char8_t>(c - u8'A' + u8'a') : c;
    });
    return extension;
}

}// namespace

export namespace Kataglyphis {

/// True for every model format the engine can load: `.obj`, `.gltf` and `.glb`.
bool isSupportedModelPath(const std::filesystem::path &path)
{
    const std::u8string extension = lowercaseExtension(path);
    return extension == u8".obj" || extension == u8".gltf" || extension == u8".glb";
}

}// namespace Kataglyphis
