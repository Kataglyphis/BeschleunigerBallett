// The build-integrity suites rely on these readers for every source scan.

#include <filesystem>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "RepoFiles.hpp"
#include "ScopedTempDir.hpp"

using antfrastructure::temp_files::fresh_path;
using antfrastructure::temp_files::TempFile;
using Kataglyphis::TestSupport::joinViolations;
using Kataglyphis::TestSupport::readFileLines;
using Kataglyphis::TestSupport::readFileText;
using Kataglyphis::TestSupport::ScopedTempDir;

TEST(RepoFilesUnit, ReadsOwnedShadersWithoutALocalSourceCopy)
{
    using namespace Kataglyphis::TestSupport;
    const auto logical = slangRoot() / "forward/forward.slang";
    const auto owned = sharedSlangRoot() / "forward/forward.slang";
    ASSERT_TRUE(std::filesystem::is_regular_file(owned));
    EXPECT_FALSE(std::filesystem::exists(logical));
    EXPECT_EQ(readFileText(logical), readFileText(owned));
    EXPECT_EQ(shaderSourcePath(logical), owned);
}

TEST(RepoFilesUnit, SourceCorpusContainsVulkanAndThePinnedOwnersShaders)
{
    using namespace Kataglyphis::TestSupport;
    std::error_code error;
    const auto files = shaderSourceFiles(slangRoot(), error);
    ASSERT_FALSE(error);
    bool vulkan = false;
    bool webgpu = false;
    for (const auto &path : files) {
        vulkan |= shaderRelativePath(path, slangRoot()) == "rasterizer/rasterizer.slang";
        webgpu |= path == sharedSlangRoot() / "forward/forward.slang";
    }
    EXPECT_TRUE(vulkan);
    EXPECT_TRUE(webgpu);
}

TEST(RepoFilesUnit, ReadFileLinesNulloptForMissingPath)
{ EXPECT_FALSE(readFileLines(fresh_path("repofiles-missing", ".txt")).has_value()); }

TEST(RepoFilesUnit, ReadFileLinesNulloptForDirectoryPath)
{
    const ScopedTempDir dir("repofiles-dir");
    EXPECT_FALSE(readFileLines(dir.path()).has_value());
}

// On Linux a directory opens fine and only fails on read.
TEST(RepoFilesUnit, ReadFileTextNulloptForDirectoryPath)
{
    const ScopedTempDir dir("repofiles-dir");
    EXPECT_FALSE(readFileText(dir.path()).has_value());
}

TEST(RepoFilesUnit, ReadFileTextNulloptForMissingPath)
{ EXPECT_FALSE(readFileText(fresh_path("repofiles-missing", ".txt")).has_value()); }

TEST(RepoFilesUnit, ReadFileTextEmptyFileReturnsEmptyStringNotNullopt)
{
    const TempFile file("repofiles_text_empty", ".txt", "");

    const auto text = readFileText(file.path());
    ASSERT_TRUE(text.has_value());
    EXPECT_TRUE(text->empty());
}

TEST(RepoFilesUnit, ReadFileTextKeepsBytesVerbatim)
{
    const TempFile file("repofiles_text_verbatim", ".txt", "a\r\nb\n");

    const auto text = readFileText(file.path());
    ASSERT_TRUE(text.has_value());
    EXPECT_EQ(*text, "a\r\nb\n") << "binary mode must not translate line endings on Windows";
}

TEST(RepoFilesUnit, ReadFileLinesEmptyFileReturnsEmptyVectorNotNullopt)
{
    const TempFile file("repofiles_empty", ".txt", "");

    const auto lines = readFileLines(file.path());
    ASSERT_TRUE(lines.has_value());
    EXPECT_TRUE(lines->empty());
}

TEST(RepoFilesUnit, ReadFileLinesSplitsOnLf)
{
    const TempFile file("repofiles_lf", ".txt", "a\nb\n");

    const auto lines = readFileLines(file.path());
    ASSERT_TRUE(lines.has_value());
    EXPECT_EQ(*lines, (std::vector<std::string>{ "a", "b" }));
}

TEST(RepoFilesUnit, ReadFileLinesStripsCrlf)
{
    const TempFile file("repofiles_crlf", ".txt", "a\r\nb\r\n");

    const auto lines = readFileLines(file.path());
    ASSERT_TRUE(lines.has_value());
    EXPECT_EQ(*lines, (std::vector<std::string>{ "a", "b" }))
      << "CRLF line endings must produce the same lines on Linux and Windows";
}

TEST(RepoFilesUnit, ReadFileLinesReturnsLastLineWithNoTrailingNewline)
{
    const TempFile file("repofiles_no_trailing_newline", ".txt", "a\nb");

    const auto lines = readFileLines(file.path());
    ASSERT_TRUE(lines.has_value());
    EXPECT_EQ(*lines, (std::vector<std::string>{ "a", "b" }));
}

TEST(RepoFilesUnit, JoinViolationsEmptyVectorReturnsEmptyString) { EXPECT_EQ(joinViolations({}), ""); }

TEST(RepoFilesUnit, JoinViolationsDefaultPrefixesEachEntryWithIndentedNewline)
{
    EXPECT_EQ(joinViolations({ "one" }), "\n  one");
    EXPECT_EQ(joinViolations({ "one", "two" }), "\n  one\n  two");
}

TEST(RepoFilesUnit, JoinViolationsSupportsExplicitPrefixAndSuffix)
{
    EXPECT_EQ(joinViolations({ "one", "two" }, "", "\n"), "one\ntwo\n");
    EXPECT_EQ(joinViolations({ "x" }, "\n  add `", "` to the srgb row's .mtl column"),
      "\n  add `x` to the srgb row's .mtl column");
}
