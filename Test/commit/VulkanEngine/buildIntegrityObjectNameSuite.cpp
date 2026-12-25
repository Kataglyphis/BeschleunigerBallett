// Build integrity: every buffer the engine creates passes a name, so a capture never shows an unnamed one.

#include <gtest/gtest.h>

#include <cctype>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

#include "BuildIntegrityScan.hpp"

using namespace Kataglyphis::TestSupport::BuildIntegrity;

namespace {

// Comments out, so a comma or parenthesis in prose cannot split an argument; the engine's literals hold no "//".
std::string withoutLineComments(const std::string &text)
{
    std::string out;
    out.reserve(text.size());
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t comment = text.find("//", pos);
        if (comment == std::string::npos) {
            out.append(text, pos, std::string::npos);
            break;
        }
        out.append(text, pos, comment - pos);
        const std::size_t newline = text.find('\n', comment);
        pos = newline == std::string::npos ? text.size() : newline;
    }
    return out;
}

// The top-level arguments of the call whose '(' is at `open`; std::nullopt when the parentheses never close.
std::optional<std::vector<std::string>> callArguments(const std::string &text, std::size_t open)
{
    std::vector<std::string> arguments(1);
    int depth = 0;
    bool in_string = false;
    for (std::size_t pos = open + 1; pos < text.size(); ++pos) {
        const char ch = text[pos];
        if (in_string) {
            arguments.back() += ch;
            if (ch == '\\' && pos + 1 < text.size()) {
                arguments.back() += text[++pos];
            } else if (ch == '"') {
                in_string = false;
            }
            continue;
        }
        if (ch == '"') { in_string = true; }
        if (ch == '(' || ch == '{') { ++depth; }
        if (ch == ')' && depth == 0) { return arguments; }
        if (ch == ')' || ch == '}') { --depth; }
        if (ch == ',' && depth == 0) {
            arguments.emplace_back();
            continue;
        }
        arguments.back() += ch;
    }
    return std::nullopt;
}

std::string trimmed(const std::string &text)
{
    const std::size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) { return {}; }
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

// A non-empty literal, debug::ObjectName("non-empty", index), or the forwarded `name` parameter.
bool namesTheObject(const std::string &argument)
{
    static const std::regex kLiteral(R"re("[^"]+")re");
    static const std::regex kIndexed(R"re((debug::)?ObjectName\(\s*"[^"]+"\s*,[^,]+\))re");
    const std::string arg = trimmed(argument);
    return std::regex_match(arg, kLiteral) || std::regex_match(arg, kIndexed) || arg == "name";
}

struct BufferCreation
{
    std::size_t offset = 0;
    std::string call;
    std::string nameArgument;
};

// Calls of VulkanBuffer::create and tryCreate (told by a buffer-usage argument) and of the helpers that forward to it.
std::vector<BufferCreation> bufferCreations(const std::string &source)
{
    static const std::regex kCall(
      R"((\.|->|[^A-Za-z0-9_:])(create|tryCreate|createBufferAndUploadOnDevice|createBufferAndUploadVectorOnDevice|uploadDeviceLocalBuffer)\()");
    const std::string text = withoutLineComments(source);
    std::vector<BufferCreation> found;
    for (std::sregex_iterator it(text.begin(), text.end(), kCall), end; it != end; ++it) {
        const std::string prefix = (*it)[1].str();
        const std::string function = (*it)[2].str();
        const auto start = static_cast<std::size_t>(it->position(0)) + prefix.size();
        const std::size_t open = start + function.size();
        const std::size_t line_start = text.rfind('\n', start);
        const std::string before = trimmed(text.substr(line_start == std::string::npos ? 0 : line_start + 1,
          start - (line_start == std::string::npos ? 0 : line_start + 1)));
        // A declaration or a definition, not a call.
        if (before.ends_with("bool") || before.ends_with("void") || before.ends_with("::")) { continue; }
        const auto arguments = callArguments(text, open);
        if (!arguments) { continue; }
        // The name's position: VulkanBuffer::create's second argument, Mesh's third, the manager's fourth.
        std::size_t name_index = 3;
        if (function == "create" || function == "tryCreate") {
            if (prefix != "." && prefix != "->") { continue; }
            std::string lowered;
            for (const std::string &argument : *arguments) { lowered += argument; }
            for (char &ch : lowered) { ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch))); }
            if (lowered.find("bufferusage") == std::string::npos) { continue; }
            name_index = 1;
        } else if (function == "uploadDeviceLocalBuffer") {
            name_index = 2;
        }
        found.push_back(
          BufferCreation{ start, function, arguments->size() > name_index ? (*arguments)[name_index] : std::string{} });
    }
    return found;
}

}// namespace

TEST(BuildIntegrity, EveryBufferCreationPassesAName)
{
    // Prove the scanner fires and grades first, so a neutered one cannot report zero violations forever.
    const auto probe = bufferCreations(
      "buffer.create(device, \"probe\", 4, vk::BufferUsageFlagBits::eUniformBuffer);\n"
      "staging.create(device, {}, 4, bufferUsageFlags, props);\n"
      "if (!spare.tryCreate(device, {}, 4, bufferUsageFlags, props)) {}\n"
      "image.create(device, \"probe\", 4, 4, vk::ImageUsageFlagBits::eSampled);\n"
      "if (!m.createBufferAndUploadVectorOnDevice(device, pool, buf, "
      "debug::ObjectName(\"probe\", i), usage, props, data)) {}\n");
    ASSERT_EQ(probe.size(), 4U) << "the scanner missed a buffer creation or took an image's for one";
    EXPECT_TRUE(namesTheObject(probe[0].nameArgument));
    EXPECT_FALSE(namesTheObject(probe[1].nameArgument)) << "an empty ObjectName passed for a name";
    EXPECT_FALSE(namesTheObject(probe[2].nameArgument)) << "tryCreate may leave a buffer without a name";
    EXPECT_TRUE(namesTheObject(probe[3].nameArgument)) << probe[3].nameArgument;
    EXPECT_FALSE(namesTheObject("\"\"")) << "an empty literal passed for a name";

    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";
    const fs::path engine_root = repo_root / "Src" / "GraphicsEngineVulkan";
    ASSERT_TRUE(sourceExists(engine_root)) << "missing " << engine_root.string();

    const auto declaration = readFileText(engine_root / "vulkan_base" / "VulkanBuffer.ixx");
    ASSERT_TRUE(declaration.has_value());
    static const std::regex kDefaultedName(R"(const\s+debug::ObjectName\s*&\s*name\s*=)");
    EXPECT_FALSE(std::regex_search(*declaration, kDefaultedName))
      << "VulkanBuffer::create's name must stay mandatory, or a new buffer can forget it";

    std::size_t sites = 0;
    std::vector<std::string> violations;
    std::error_code error;
    for (fs::recursive_directory_iterator it(engine_root, error), end; it != end; it.increment(error)) {
        if (error) { break; }
        const fs::path &path = it->path();
        if (!it->is_regular_file(error) || (path.extension() != ".cpp" && path.extension() != ".ixx")) { continue; }
        const auto text = readFileText(path);
        if (!text) { continue; }
        for (const BufferCreation &creation : bufferCreations(*text)) {
            ++sites;
            if (namesTheObject(creation.nameArgument)) { continue; }
            violations.push_back(fs::relative(path, engine_root).generic_string() + ": " + creation.call + " names it '"
                                 + trimmed(creation.nameArgument) + "'");
        }
    }
    EXPECT_GE(sites, 30U) << "the scan found " << sites << " buffer creations; the scanner no longer matches them";
    EXPECT_TRUE(violations.empty()) << "buffers created without a short, non-empty name:" << joinViolations(violations);
}
