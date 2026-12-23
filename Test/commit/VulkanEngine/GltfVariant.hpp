#pragma once

#include <filesystem>
#include <fstream>
#include <functional>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

#include "temp_files.hpp"

namespace Kataglyphis::TestSupport {

// A temp copy of a glTF fixture with an edit applied, for a control the repo need not track.
class GltfVariant : public antfrastructure::temp_files::TempPath
{
  public:
    // nullopt when the fixture cannot be read or the copy cannot be written.
    static std::optional<GltfVariant> create(const std::filesystem::path &fixture,
      std::string_view fileName,
      const std::function<void(nlohmann::json &)> &edit)
    {
        std::ifstream in(fixture);
        if (!in.is_open()) { return std::nullopt; }
        std::stringstream text;
        text << in.rdbuf();
        nlohmann::json gltf = nlohmann::json::parse(text.str(), nullptr, false);
        if (gltf.is_discarded() || !gltf.contains("materials") || gltf["materials"].empty()) { return std::nullopt; }
        edit(gltf);

        const std::filesystem::path name(fileName);
        GltfVariant variant(antfrastructure::temp_files::fresh_path(name.stem(), name.extension()));
        if (!antfrastructure::temp_files::write_file(variant.path(), gltf.dump())) { return std::nullopt; }
        return variant;
    }

    [[nodiscard]] std::string string() const { return path().string(); }

  private:
    explicit GltfVariant(std::filesystem::path path) : TempPath(std::move(path)) {}
};

}// namespace Kataglyphis::TestSupport
