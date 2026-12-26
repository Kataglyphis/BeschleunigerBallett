// The last thing a failed vkCheck runs before the process ends, which RendererHost points at a restart.

#include <gtest/gtest.h>

#include <cstdio>
#include <vulkan/vulkan.hpp>

#include "common/FatalHandler.hpp"
#include "common/Utilities.hpp"

using Kataglyphis::ScopedFatalHandler;

TEST(FatalHandlerUnit, TheInnermostHandlerRunsOnceAndTheOneBeforeItReturns)
{
    int outer = 0;
    int inner = 0;
    {
        const ScopedFatalHandler first([&outer] { ++outer; });
        {
            const ScopedFatalHandler second([&inner] {
                ++inner;
                // A failure inside the handler must not run it again.
                ScopedFatalHandler::run();
            });
            ScopedFatalHandler::run();
            ScopedFatalHandler::run();
        }
        EXPECT_EQ(inner, 1);
        EXPECT_EQ(outer, 0);
        ScopedFatalHandler::run();
        EXPECT_EQ(outer, 1);
    }
    ScopedFatalHandler::run();
    EXPECT_EQ(outer, 1) << "a handler outlived its scope";
}

TEST(FatalHandlerDeathTest, AFailedCheckRunsTheHandlerBeforeTheProcessEnds)
{
    EXPECT_DEATH(
      {
          const ScopedFatalHandler handler([] { std::fputs("restarting on the old adapter\n", stderr); });
          Kataglyphis::vkCheck(vk::Result::eErrorOutOfDeviceMemory, "no memory");
      },
      "restarting on the old adapter");
}
