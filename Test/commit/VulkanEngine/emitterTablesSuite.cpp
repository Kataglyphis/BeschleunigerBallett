// CPU tests for the glowing meshes the path tracer draws from: where they stand and how a hit finds them; no device.

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "renderer/accelerationStructures/EmitterTables.hpp"
#include "scene/ModelEmitters.hpp"

namespace {

using Kataglyphis::MeshEmitters;
using Kataglyphis::ModelEmitters;
using Kataglyphis::VulkanRendererInternals::emitterRecords;
using Kataglyphis::VulkanRendererInternals::EmitterPlaces;
using Kataglyphis::VulkanRendererInternals::joinEmitterCells;
using Kataglyphis::VulkanRendererInternals::kEmitterRecordBytes;
using Kataglyphis::VulkanRendererInternals::kNoEmitterPlace;
using Kataglyphis::VulkanRendererInternals::kNoInstance;
using Kataglyphis::VulkanRendererInternals::PlacedEmitter;

using Places = std::vector<glm::mat4>;

glm::mat4 at(float x) { return glm::translate(glm::mat4(1.0F), glm::vec3(x, 0.0F, 0.0F)); }

// scene_emitters.slang's emitter_place_of.
std::uint32_t place_of(const EmitterPlaces &places, std::uint32_t object, std::uint32_t instance)
{ return places.objects[object] + instance; }

// A dark mesh, a lamp that stands twice and a lamp alone, whose instances follow four of another model.
EmitterPlaces three_meshes(const glm::mat4 &model)
{
    const ModelEmitters emitters{ .cells = {},
        .meshes = {
          MeshEmitters{}, MeshEmitters{ .head = 0, .light = 2.0F }, MeshEmitters{ .head = 3, .light = 1.0F } } };
    const std::array<std::uint32_t, 3> firsts{ 4, 5, 7 };
    const std::array<Places, 3> repeats{ Places{}, Places{ at(1.0F), at(2.0F) }, Places{} };
    EmitterPlaces places;
    // Another model before it, without a light.
    places.addModel(nullptr, 0, glm::mat4(1.0F), std::array<std::uint32_t, 1>{ 0 }, [](std::size_t) {
        return std::span<const glm::mat4>{};
    });
    places.addModel(
      &emitters, 10, model, firsts, [&repeats](std::size_t mesh) { return std::span<const glm::mat4>(repeats[mesh]); });
    return places;
}

template<typename Value> Value read(const std::vector<std::uint8_t> &records, std::size_t offset)
{
    Value value{};
    std::memcpy(&value, records.data() + offset, sizeof(value));
    return value;
}

}// namespace

TEST(EmitterTablesUnit, AHitFindsThePlaceItsInstanceStandsAt)
{
    const EmitterPlaces places = three_meshes(at(10.0F));
    ASSERT_EQ(places.objects.size(), 4U);
    ASSERT_EQ(places.placed.size(), 3U);
    EXPECT_EQ(place_of(places, 2, 5), 0U);
    EXPECT_EQ(place_of(places, 2, 6), 1U);
    EXPECT_EQ(place_of(places, 3, 7), 2U);
    for (const std::uint32_t dark : { 0U, 1U }) {
        EXPECT_GE(place_of(places, dark, 7), kNoEmitterPlace) << "object " << dark << " sends no light";
    }
    for (const PlacedEmitter &placed : places.placed) {
        EXPECT_EQ(&placed, &places.placed[place_of(places, placed.object, placed.place)]);
    }
    EXPECT_EQ(places.placed[1].world, at(12.0F)) << "a place stands in its model's space";
    EXPECT_EQ(places.placed[2].world, at(10.0F));
    EXPECT_EQ(places.placed[0].mesh.head, 10U);
    EXPECT_EQ(places.placed[2].mesh.head, 13U) << "a head counts from the scene's first cell";
}

TEST(EmitterTablesUnit, AMovedModelMakesOtherPlaces)
{
    EXPECT_TRUE(three_meshes(at(1.0F)) == three_meshes(at(1.0F)));
    EXPECT_FALSE(three_meshes(at(1.0F)) == three_meshes(at(1.5F)));
}

// The compute pass's parse can refuse a model's hierarchy, and a lamp that no ray meets must not shine.
TEST(EmitterTablesUnit, AMeshThatNoRayMeetsIsNeverDrawn)
{
    const ModelEmitters emitters{ .cells = {}, .meshes = { MeshEmitters{ .head = 0, .light = 2.0F } } };
    EmitterPlaces places;
    places.addModel(&emitters, 0, glm::mat4(1.0F), std::array{ kNoInstance }, [](std::size_t) {
        return std::span<const glm::mat4>{};
    });
    EXPECT_TRUE(places.placed.empty());
    EXPECT_EQ(places.objects, std::vector<std::uint32_t>{ kNoEmitterPlace });
}

TEST(EmitterTablesUnit, TheModelsCellsLieOneBehindTheOther)
{
    const auto first =
      std::make_shared<const ModelEmitters>(ModelEmitters{ .cells = std::vector<std::uint32_t>(8, 1), .meshes = {} });
    const auto last =
      std::make_shared<const ModelEmitters>(ModelEmitters{ .cells = std::vector<std::uint32_t>(4, 2), .meshes = {} });
    const std::array<std::shared_ptr<const ModelEmitters>, 3> models{ first, nullptr, last };
    const auto joined = joinEmitterCells(models);
    EXPECT_EQ(joined.headBases, (std::vector<std::uint32_t>{ 0, 2, 2 }));
    EXPECT_EQ(joined.words, (std::vector<std::uint32_t>{ 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2 }));
}

// scene_emitters.slang's EmitterPlace, whose offsets the struct-layout suite holds to the compiled shader.
TEST(EmitterTablesUnit, ARecordHoldsItsPlaceBothWaysAndWhatAHitNames)
{
    // Twice as wide, so it sends twice the light of its file's mesh and four times the other's.
    const glm::mat4 wide = glm::scale(at(3.0F), glm::vec3(2.0F, 1.0F, 1.0F));
    const std::vector<PlacedEmitter> placed{
        { .world = wide, .mesh = { .head = 5, .light = 2.0F }, .object = 7, .place = 9 },
        { .world = at(0.0F), .mesh = { .head = 6, .light = 1.0F }, .object = 8, .place = 0 },
    };
    const std::vector<std::uint8_t> records = emitterRecords(placed);
    ASSERT_EQ(records.size(), 2U * kEmitterRecordBytes);
    EXPECT_EQ(read<std::uint32_t>(records, 12), 5U) << "the mesh's head";
    EXPECT_EQ(read<glm::vec4>(records, 16), glm::vec4(2.0F, 0.0F, 0.0F, 3.0F)) << "the first row to the world";
    EXPECT_EQ(read<glm::vec4>(records, 64), glm::vec4(0.5F, 0.0F, 0.0F, -1.5F)) << "and back";
    EXPECT_EQ(read<std::uint32_t>(records, 112), 7U);
    EXPECT_EQ(read<std::uint32_t>(records, 116), 9U);
    EXPECT_EQ(read<std::uint32_t>(records, kEmitterRecordBytes + 112), 8U);
    EXPECT_FLOAT_EQ(read<float>(records, 8) + read<float>(records, kEmitterRecordBytes + 8), 1.0F) << "the chances";
    EXPECT_GT(read<float>(records, 8), read<float>(records, kEmitterRecordBytes + 8));
    EXPECT_TRUE(emitterRecords({}).empty());
}
