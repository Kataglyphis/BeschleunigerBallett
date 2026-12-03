// Build integrity: a checked Vulkan call takes the overload that returns its result, not vulkan.hpp's asserting one.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "BuildIntegrityScan.hpp"

using namespace Kataglyphis::TestSupport::BuildIntegrity;

namespace {

bool is_blank(char character) { return std::isspace(static_cast<unsigned char>(character)) != 0; }

std::string trimmed(const std::string &text)
{
    const std::size_t first = text.find_first_not_of(" \t");
    if (first == std::string::npos) { return {}; }
    return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

// Blank runs as one space, so a statement split over lines reads as one in a violation.
std::string collapsed(const std::string &text)
{
    std::string single;
    for (const char character : text) {
        if (!is_blank(character)) {
            single += character;
        } else if (!single.empty() && single.back() != ' ') {
            single += ' ';
        }
    }
    return trimmed(single);
}

std::string identifier_at(const std::string &code, std::size_t start)
{
    std::size_t end = start;
    while (end < code.size() && is_identifier_char(code[end])) { ++end; }
    return code.substr(start, end - start);
}

// One file's code on one line: string literals emptied, then line comments and CRs dropped.
std::string code_text(const std::vector<std::string> &lines)
{
    static const std::regex kStringLiteral(R"("([^"\\]|\\.)*")");
    std::string code;
    for (const std::string &line : lines) {
        std::string text = strip_line_comment(std::regex_replace(line, kStringLiteral, "\"\""));
        if (!text.empty() && text.back() == '\r') { text.pop_back(); }
        code += text;
        code += ' ';
    }
    return code;
}

// What a file declares vk::CommandBuffer, and what it declares a container of them, so the scan types a receiver.
struct CommandBufferNames
{
    std::set<std::string> handles;
    std::set<std::string> containers;
};

// Past the blanks, '&', '*' and 'const' between a declaration's type and its name.
std::size_t declared_name_start(const std::string &code, std::size_t position)
{
    for (;;) {
        while (position < code.size() && (is_blank(code[position]) || code[position] == '&' || code[position] == '*')) {
            ++position;
        }
        if (identifier_at(code, position) != "const") { return position; }
        position += std::string_view("const").size();
    }
}

void collect_command_buffer_names(const std::string &code, CommandBufferNames &names)
{
    static const std::string kType = "vk::CommandBuffer";
    for (std::size_t found = code.find(kType); found != std::string::npos; found = code.find(kType, found + 1)) {
        std::size_t next = found + kType.size();
        if (next < code.size() && is_identifier_char(code[next])) { continue; }
        while (next < code.size() && is_blank(code[next])) { ++next; }
        // An element type: the container's name follows its closing '>'.
        const bool element = next < code.size() && (code[next] == '>' || code[next] == ',');
        if (element) {
            next = code.find('>', next);
            if (next == std::string::npos) { return; }
            ++next;
        }
        const std::string name = identifier_at(code, declared_name_start(code, next));
        if (!name.empty() && std::isdigit(static_cast<unsigned char>(name.front())) == 0) {
            (element ? names.containers : names.handles).insert(name);
        }
    }
}

// The expression a member call is made on: its last name, whether that was indexed, and where the expression starts.
struct Receiver
{
    std::string name;
    bool subscripted = false;
    std::size_t start = 0;
};

// The index before the '(' or '[' that opens the group closing at `close`; -1 when none opens it.
std::ptrdiff_t before_group(const std::string &code, std::ptrdiff_t close)
{
    const char closing = code[static_cast<std::size_t>(close)];
    const char opening = closing == ')' ? '(' : '[';
    int depth = 0;
    for (std::ptrdiff_t index = close; index >= 0; --index) {
        const char character = code[static_cast<std::size_t>(index)];
        if (character == closing) { ++depth; }
        if (character == opening && --depth == 0) { return index - 1; }
    }
    return -1;
}

// Walks back from the '.' or '->' at `link` over names, '::', '.', '->' and bracketed groups.
Receiver receiver_of(const std::string &code, std::size_t link)
{
    const auto at = [&code](std::ptrdiff_t position) { return code[static_cast<std::size_t>(position)]; };
    Receiver receiver;
    bool named = false;
    auto index = static_cast<std::ptrdiff_t>(link) - 1;
    for (;;) {
        while (index >= 0 && is_blank(at(index))) { --index; }
        if (index >= 0 && (at(index) == ')' || at(index) == ']')) {
            receiver.subscripted = receiver.subscripted || (!named && at(index) == ']');
            index = before_group(code, index);
            continue;
        }
        const std::ptrdiff_t name_end = index + 1;
        while (index >= 0 && is_identifier_char(at(index))) { --index; }
        if (index + 1 == name_end) { break; }
        if (!named) {
            const auto name_start = static_cast<std::size_t>(index + 1);
            receiver.name = code.substr(name_start, static_cast<std::size_t>(name_end) - name_start);
            named = true;
        }
        std::ptrdiff_t joint = index;
        while (joint >= 0 && is_blank(at(joint))) { --joint; }
        if (joint >= 1 && ((at(joint - 1) == ':' && at(joint) == ':') || (at(joint - 1) == '-' && at(joint) == '>'))) {
            index = joint - 2;
        } else if (joint >= 0 && at(joint) == '.') {
            index = joint - 1;
        } else {
            break;
        }
    }
    std::ptrdiff_t start = index + 1;
    while (start > 0 && (at(start - 1) == '*' || at(start - 1) == '&')) { --start; }
    receiver.start = static_cast<std::size_t>(start);
    return receiver;
}

// A call's top-level arguments from its '(' at `open`; `close` ends on the ')' that closes it.
std::vector<std::string> call_arguments(const std::string &code, std::size_t open, std::size_t &close)
{
    std::vector<std::string> arguments;
    std::string current;
    int depth = 0;
    for (close = open; close < code.size(); ++close) {
        const char character = code[close];
        if (character == '(' || character == '[' || character == '{') { ++depth; }
        if (character == ')' || character == ']' || character == '}') { --depth; }
        if (depth == 0) { break; }
        if (depth == 1 && character == ',') {
            arguments.push_back(trimmed(current));
            current.clear();
        } else if (close != open) {
            current += character;
        }
    }
    if (!arguments.empty() || !trimmed(current).empty()) { arguments.push_back(trimmed(current)); }
    return arguments;
}

// A statement starts after the last ';', '{' or '}' before it and ends at the next one.
std::size_t statement_start(const std::string &code, std::size_t before)
{
    if (before == 0) { return 0; }
    const std::size_t delimiter = code.find_last_of(";{}", before - 1);
    return delimiter == std::string::npos ? 0 : delimiter + 1;
}

std::size_t statement_end(const std::string &code, std::size_t after)
{
    const std::size_t delimiter = after < code.size() ? code.find_first_of(";{}", after) : std::string::npos;
    return delimiter == std::string::npos ? code.size() : delimiter;
}

// A '.' or '->' call of a name the gate rules on, with what its rules read around it.
struct MemberCall
{
    std::string name;
    Receiver receiver;
    std::vector<std::string> arguments;
    std::string before;
    std::string after;
    std::string statement;
};

std::vector<MemberCall> member_calls(const std::string &code)
{
    static const std::set<std::string> kRuled = { "end",
        "reset",
        "begin",
        "waitIdle",
        "getFenceStatus",
        "acquireNextImageKHR",
        "waitSemaphores",
        "presentKHR",
        "setDebugUtilsObjectNameEXT",
        "submit2",
        "submit",
        "waitForFences",
        "resetFences" };
    std::vector<MemberCall> calls;
    for (std::size_t link = 0; link + 1 < code.size(); ++link) {
        const bool arrow = code.compare(link, 2, "->") == 0;
        if (code[link] != '.' && !arrow) { continue; }
        std::size_t name_start = link + (arrow ? 2U : 1U);
        while (name_start < code.size() && is_blank(code[name_start])) { ++name_start; }
        MemberCall call;
        call.name = identifier_at(code, name_start);
        std::size_t open = name_start + call.name.size();
        while (open < code.size() && is_blank(code[open])) { ++open; }
        if (!kRuled.contains(call.name) || open >= code.size() || code[open] != '(') { continue; }
        call.receiver = receiver_of(code, link);
        std::size_t close = open;
        call.arguments = call_arguments(code, open, close);
        const std::size_t first = statement_start(code, call.receiver.start);
        const std::size_t last = statement_end(code, close + 1);
        call.before = trimmed(code.substr(first, call.receiver.start - first));
        call.after = close + 1 < last ? code.substr(close + 1, last - close - 1) : std::string{};
        call.statement = collapsed(code.substr(first, last - first));
        calls.push_back(std::move(call));
    }
    return calls;
}

// Calls only Vulkan has: the enhanced overload takes fewer arguments, or a reference where the other takes a pointer.
bool takes_the_enhanced_overload(const MemberCall &call)
{
    const std::size_t count = call.arguments.size();
    const bool pointer_first = count > 0 && call.arguments.front().starts_with('&');
    const std::string &name = call.name;
    std::string receiver = call.receiver.name;
    std::transform(receiver.begin(), receiver.end(), receiver.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    if (name == "waitIdle" || name == "getFenceStatus") { return true; }
    if (name == "waitSemaphores" || name == "presentKHR" || name == "setDebugUtilsObjectNameEXT") {
        return !pointer_first;
    }
    return (name == "acquireNextImageKHR" && count < 5U) || (name == "submit2" && count < 3U)
           || (name == "submit" && count < 3U && receiver.find("queue") != std::string::npos)
           || (name == "waitForFences" && count < 4U) || (name == "resetFences" && count < 2U);
}

// A command buffer's end(), reset() and begin(info), told from a container's or a pointer's by type or by use.
bool command_buffer_call_asserts(const MemberCall &call, const CommandBufferNames &names)
{
    static const std::regex kControlHeader(R"(^((else\s+)?(if|for|while)\s*\(.*\)|else|do|case\b.*:|default\s*:)?$)");
    static const std::regex kResultBefore(
      R"((std::ignore\s*=|static_cast<void>\(|\(void\)|vkCheck\(|vk::Result\s+(const\s+)?\w+\s*=|\bresult\s*=)$)");
    static const std::regex kResultAfter(R"(^\s*[!=]=\s*vk::Result::)");
    const Receiver &receiver = call.receiver;
    const bool typed =
      receiver.subscripted ? names.containers.contains(receiver.name) : names.handles.contains(receiver.name);
    const std::string first = call.arguments.empty() ? std::string{} : call.arguments.front();
    if (call.name == "end") {
        const bool result_used =
          std::regex_search(call.before, kResultBefore) || std::regex_search(call.after, kResultAfter);
        return call.arguments.empty() && (typed || result_used);
    }
    if (call.name == "reset") {
        // A pointer's or an optional's reset() returns void, so theirs stands as a statement of its own.
        return !std::regex_match(call.before, kControlHeader)
               || first.find("vk::CommandBufferReset") != std::string::npos;
    }
    return call.name == "begin" && typed && !first.empty() && !first.starts_with('&');
}

bool asserts_instead_of_returning(const MemberCall &call, const CommandBufferNames &names)
{ return takes_the_enhanced_overload(call) || command_buffer_call_asserts(call, names); }

// How many calls of `line` the gate fails, its receivers typed as these declarations would type them.
std::size_t failed_calls(const std::string &line)
{
    CommandBufferNames names;
    collect_command_buffer_names(code_text({ "vk::CommandBuffer commandBuffer; vk::CommandBuffer &command_buffer;",
                                   "std::vector<vk::CommandBuffer> command_buffers;" }),
      names);
    const std::vector<MemberCall> calls = member_calls(code_text({ line }));
    return static_cast<std::size_t>(std::count_if(calls.begin(), calls.end(), [&names](const MemberCall &call) {
        return asserts_instead_of_returning(call, names);
    }));
}

}// namespace

// Under VULKAN_HPP_NO_EXCEPTIONS these enhanced calls abort in resultCheck, so the check after them never runs.
TEST(BuildIntegrity, CheckedVulkanCallsTakeTheOverloadThatReturnsTheirResult)
{
    static const std::array<const char *, 22> kAsserting = { "result = command_buffers[image_index].reset({});",
        "if (commandBuffer.reset() != vk::Result::eSuccess) { return; }",
        "std::ignore = commandBuffer.reset(vk::CommandBufferResetFlagBits::eReleaseResources);",
        "return commandBuffer.end();",
        "const auto ended = commandBuffer.end();",
        "std::ignore = command_buffers[image_index].end();",
        "static_cast<void>(command_buffer.end());",
        "vkCheck(commandBuffer.end(), \"the frame did not end\");",
        "if (unknown().end() != vk::Result::eSuccess) {}",
        "const vk::Result idle = device->getLogicalDevice().waitIdle();",
        "waited = queue.waitIdle();",
        "if (fence && device.getFenceStatus(fence) == vk::Result::eSuccess) {}",
        "std::tie(result, index) = device.acquireNextImageKHR(chain, ~0ULL, semaphore, nullptr);",
        "result = commandBuffer.begin(begin_info);",
        "result = queue.submit2(submit_info, fence);",
        "result = queue.submit(submit_info, fence);",
        "result = device.waitSemaphores(wait_info, timeout);",
        "result = device.waitForFences(fence, VK_TRUE, timeout);",
        "result = device.resetFences(fence);",
        "result = queue.presentKHR(present_info);",
        "if (device.setDebugUtilsObjectNameEXT(info) != vk::Result::eSuccess) { return false; }",
        "    std::ignore = command_buffers[0].end();\r" };
    static const std::array<const char *, 20> kReturning = { "command.insert(command.end(), rest.begin(), rest.end());",
        "if (const auto found = names.find(name); found != names.end()) {}",
        "result = Kataglyphis::endCommandBuffer(command_buffers[image_index]);",
        "result = device.acquireNextImageKHR(chain, ~0ULL, semaphore, nullptr, &index);",
        "pointer.reset();",
        "for (auto &average : averages) { average.reset(); }",
        "retire([model = std::move(replaced)]() mutable { model.reset(); });",
        "if (split.adapter.has_value()) split.adapter.reset();",
        "switch (mode) { case 1: holder.reset(); break; }",
        "frameSerials.reset(frameSync.inFlightFenceCount());",
        "result = commandBuffer.begin(&begin_info);",
        "const vk::Result submitted = queue.submit2(1, &submit_info, vk::Fence{});",
        "const UploadPoint point = queue->submit(commands, Ring{ std::move(staging), size }, images, buffers);",
        "return trails_[*recording_].end();",
        "return trails_[*recording_].begin(name);",
        "const auto last = command_buffers.end();",
        "waited = device.waitForFences(1, &fence, VK_TRUE, UINT64_MAX);",
        "result = device.waitSemaphores(&wait_info, timeout);",
        "result = queue.presentKHR(&present_info);",
        "    log(\"falling back to queue.waitIdle()!\"); // x.end();\r" };
    for (const char *line : kAsserting) { EXPECT_EQ(failed_calls(line), 1U) << line; }
    for (const char *line : kReturning) { EXPECT_EQ(failed_calls(line), 0U) << line; }

    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";
    const fs::path engine_root = repo_root / "Src" / "GraphicsEngineVulkan";
    ASSERT_TRUE(sourceExists(engine_root)) << "missing " << engine_root.string();

    std::map<fs::path, std::string> sources;
    std::error_code error;
    for (fs::recursive_directory_iterator it(engine_root, error), end; it != end; it.increment(error)) {
        if (error) { break; }
        const fs::path &path = it->path();
        const fs::path extension = path.extension();
        if (!it->is_regular_file(error) || (extension != ".cpp" && extension != ".ixx" && extension != ".hpp")) {
            continue;
        }
        if (const auto lines = readFileLines(path)) { sources.emplace(path, code_text(*lines)); }
    }
    EXPECT_GE(sources.size(), 100U) << "the scan found too few engine sources to mean anything";

    std::vector<std::string> violations;
    for (const auto &[path, code] : sources) {
        // A class's members are declared in its interface, beside the .cpp that calls them.
        CommandBufferNames names;
        for (const char *extension : { ".cpp", ".ixx", ".hpp" }) {
            fs::path twin = path;
            twin.replace_extension(extension);
            if (const auto declared = sources.find(twin); declared != sources.end()) {
                collect_command_buffer_names(declared->second, names);
            }
        }
        for (const MemberCall &call : member_calls(code)) {
            if (asserts_instead_of_returning(call, names)) {
                violations.push_back(fs::relative(path, repo_root).generic_string() + ": " + call.statement);
            }
        }
    }
    EXPECT_TRUE(violations.empty()) << "take common/ResultReturningCalls.hpp's call or the pointer overload, whose "
                                       "result reaches the check:\n"
                                    << joinViolations(violations);
}
