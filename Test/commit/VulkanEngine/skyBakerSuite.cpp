// CPU tests for OxidANT's computed sky behind the bridge; no device.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>

#include <glm/glm.hpp>

#include "oxidant_bridge/atmosphere.h"
#include "scene/sky_box/CloudAmbient.hpp"
#include "scene/sky_box/SkyBaker.hpp"

namespace {

using Kataglyphis::SkyBaker;
using Kataglyphis::SkyInputs;

SkyInputs low_sun() { return { .haze = 1.0F, .towardsSun = { 1.0F, 0.1F, 0.0F }, .light = { 5.0F, 4.0F, 3.0F } }; }

}// namespace

// The engine creates its table before the first sky, so its size is a constant here.
TEST(SkyBakerUnit, TheTableHasTheSizeOxidantBakes)
{
    const kataglyphis::oxidant::atmosphere::TableSize size = kataglyphis::oxidant::atmosphere::sky_table_size();
    EXPECT_EQ(Kataglyphis::kSkyTableWidth, size.width);
    EXPECT_EQ(Kataglyphis::kSkyTableHeight, size.height);

    SkyBaker baker;
    EXPECT_TRUE(baker.texels().empty()) << "no sky yet";
    baker.follow(low_sun());
    EXPECT_EQ(baker.texels().size(), Kataglyphis::kSkyTableFloats);
}

// follow() answers whether there is a new table to upload and new maps to bake.
TEST(SkyBakerUnit, OnlyAnotherSkyIsBakedAgain)
{
    SkyBaker baker;
    EXPECT_TRUE(baker.follow(low_sun())) << "the first sky";
    EXPECT_FALSE(baker.follow(low_sun())) << "the same one";

    SkyInputs turned = low_sun();
    turned.towardsSun = { 0.0F, 0.1F, -1.0F };
    EXPECT_FALSE(baker.follow(turned)) << "the table is relative to the sun's azimuth";

    SkyInputs hazy = low_sun();
    hazy.haze = 4.0F;
    EXPECT_TRUE(baker.follow(hazy));
    SkyInputs higher = hazy;
    higher.towardsSun.y = 0.5F;
    EXPECT_TRUE(baker.follow(higher));
    SkyInputs dimmer = higher;
    dimmer.light *= 0.5F;
    EXPECT_TRUE(baker.follow(dimmer));
}

// Each of the far air's vectors arrives in its place: how much it takes, whose light it sends and the glow.
TEST(SkyBakerUnit, TheAirBeforeTheSceneIsBlueAndGrowsWithTheDistance)
{
    const SkyInputs inputs = low_sun();
    SkyBaker baker;
    baker.follow(inputs);
    const Kataglyphis::FarAir near = baker.farAir(1.0F);
    const Kataglyphis::FarAir far = baker.farAir(10.0F);
    for (int c = 0; c < 3; ++c) {
        EXPECT_NEAR(far.takes[c], 10.0F * near.takes[c], 1e-6F) << "channel " << c;
        EXPECT_EQ(far.molecules[c], near.molecules[c]) << "channel " << c;
        EXPECT_GT(far.haze[c], 0.0F) << "channel " << c;
        EXPECT_GT(far.glow[c], 0.0F) << "channel " << c;
        // Molecules and haze scatter at most what they take of the sun's light.
        EXPECT_LT(far.molecules[c] + far.haze[c], baker.sunlight()[c]) << "channel " << c;
    }
    EXPECT_GT(far.takes.b, 2.0F * far.takes.r) << "the air takes the most of blue";
    EXPECT_GT(far.haze.r / far.molecules.r, far.haze.b / far.molecules.b) << "the haze scatters every colour alike";
    EXPECT_EQ(baker.farAir(0.0F).takes, glm::vec3(0.0F));
    EXPECT_EQ(baker.farAir(0.0F).glow, glm::vec3(0.0F));
}

// The baker's light is the scene's sun and the clouds' ambient: each vector arrives in its place and channel order.
TEST(SkyBakerUnit, TheAirDimsAndReddensALowSunAndLightsTheSky)
{
    SkyInputs inputs = low_sun();
    inputs.light = glm::vec3(5.0F);
    SkyBaker baker;
    baker.follow(inputs);
    const glm::vec3 sun = baker.sunlight();
    EXPECT_LT(sun.r, 5.0F) << "the air takes some of every colour";
    EXPECT_GT(sun.r, 1.2F * sun.g);
    EXPECT_GT(sun.g, 1.2F * sun.b);
    EXPECT_GT(sun.b, 0.0F);

    // Away from the sun the sky is blue; the ground under it is lit too, though less than the sky.
    const glm::vec3 opposite = baker.radiance({ -1.0F, 0.6F, 0.0F }, inputs.towardsSun);
    EXPECT_GT(opposite.b, opposite.r);
    const Kataglyphis::CloudAmbient ambient = baker.ambient();
    for (int c = 0; c < 3; ++c) {
        EXPECT_GT(ambient.bottom[c], 0.0F) << "channel " << c;
        EXPECT_GT(ambient.top[c], ambient.bottom[c]) << "channel " << c;
    }

    inputs.towardsSun = { 1.0F, -0.2F, 0.0F };
    baker.follow(inputs);
    EXPECT_EQ(baker.sunlight(), glm::vec3(0.0F)) << "it has set";
    EXPECT_GT(baker.ambient().top.b, 0.0F) << "and the sky still glows";
}
