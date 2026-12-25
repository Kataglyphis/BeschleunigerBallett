// OxidANT reads the `.cube` file; its own tests hold the format. Here: what crosses the bridge and the variable.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "ScopedEnvVar.hpp"
#include "renderer/ColorTableFile.hpp"

TEST(ColorTableUnit, AFileGivesItsColoursAndABrokenOneItsReason)
{
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "kataglyphis-color-table.cube";
    std::filesystem::remove(file);
    const Kataglyphis::LoadedColorTable missing = Kataglyphis::loadColorTableFile(file);
    EXPECT_FALSE(missing.ok);
    EXPECT_NE(missing.error.find("kataglyphis-color-table"), std::string::npos) << missing.error;

    std::ofstream(file) << "LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n0.5 1 1\n";
    const Kataglyphis::LoadedColorTable table = Kataglyphis::loadColorTableFile(file);
    std::filesystem::remove(file);
    ASSERT_TRUE(table.ok) << table.error;
    EXPECT_EQ(table.size, 2U);
    ASSERT_EQ(table.texels.size(), 32U);
    EXPECT_EQ(std::vector<float>(table.texels.begin() + 4, table.texels.begin() + 8),
      (std::vector<float>{ 1.0F, 0.0F, 0.0F, 1.0F }))
      << "red runs fastest";
    EXPECT_EQ(table.texels[28], 0.5F);
}

TEST(ColorTableUnit, TheVariableNamesTheFile)
{
    {
        const Kataglyphis::TestSupport::ScopedEnvVar unset("KATAGLYPHIS_COLOR_LUT", "");
        EXPECT_FALSE(Kataglyphis::colorTableRequest().has_value());
    }
    const Kataglyphis::TestSupport::ScopedEnvVar named("KATAGLYPHIS_COLOR_LUT", "some/grade.cube");
    const auto requested = Kataglyphis::colorTableRequest();
    ASSERT_TRUE(requested.has_value());
    EXPECT_EQ(*requested, std::filesystem::path("some/grade.cube"));
}
