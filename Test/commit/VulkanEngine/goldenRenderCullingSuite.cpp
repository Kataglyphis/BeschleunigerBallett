// Goldens: occlusion culling draws the picture it would draw without it, and none of what nearer surfaces hide.

#include "ScopedTempDir.hpp"
#include "renderer/CullUniforms.hpp"
#include "vulkan_base/PhysicalDeviceChoices.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "GoldenRenderHarness.hpp"

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.hi_z_pyramid;
import kataglyphis.vulkan.image;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.occlusion_culler;
import kataglyphis.vulkan.renderer;
import kataglyphis.vulkan.vertex;

using namespace Kataglyphis::TestSupport::GoldenRender;
using Kataglyphis::VulkanRendererInternals::DrawList;
using Kataglyphis::VulkanRendererInternals::HiZPyramid;
using Kataglyphis::VulkanRendererInternals::OcclusionCuller;

namespace {

// More than the swapchain's images, whose newest finished frame the counts come from.
constexpr int COUNTED_FRAMES = 8;

struct RasterPath
{
    const char *name;
    RasterizationMode mode;
    float ssao;
    MsaaMode msaa;
};
constexpr std::array<RasterPath, 5> RASTER_PATHS = { {
  { "forward", RasterizationMode::Forward, 0.0F, MsaaMode::Off },
  { "forward over SSAO's prepass", RasterizationMode::Forward, 0.7F, MsaaMode::Off },
  { "forward at four samples", RasterizationMode::Forward, 0.0F, MsaaMode::Four },
  { "forward at four samples with SSAO", RasterizationMode::Forward, 0.7F, MsaaMode::Four },
  { "deferred", RasterizationMode::Deferred, 0.0F, MsaaMode::Off },
} };

void draw_by(EngineHarness &harness, const RasterPath &path)
{
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.rasterizationMode = path.mode;
    renderer_vars.ssao_strength = path.ssao;
    renderer_vars.msaaMode = path.msaa;
}

bool draws_a_prepass(const RasterPath &path) { return path.mode == RasterizationMode::Forward && path.ssao > 0.0F; }

constexpr std::size_t HIDDEN_COLUMNS = 6;
constexpr std::size_t HIDDEN_ROWS = 4;
constexpr std::size_t HIDDEN_CARDS = HIDDEN_COLUMNS * HIDDEN_ROWS;
constexpr unsigned int OPAQUE_CARDS = HIDDEN_CARDS + 3U;
constexpr float WALL_DISTANCE = 10.0F;

nlohmann::json upright_card(const glm::vec3 &centre, float side)
{ return card_node(centre, glm::vec3(side, 0.0F, 0.0F), glm::vec3(0.0F, side, 0.0F)); }

// A wall with a card on either side, 24 cards behind it and glass before it; every other hidden card has one side.
std::optional<GltfVariant> write_wall_scene(bool with_wall = true, bool lit = false)
{
    const std::string file =
      std::string("kataglyphis_cull_") + (lit ? "lit_" : "") + (with_wall ? "wall" : "cards") + ".gltf";
    return write_gltf_variant(EMISSIVE_CARD_MODEL, file.c_str(), [with_wall, lit](auto &gltf) {
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit" });
        std::vector<nlohmann::json> materials;
        std::vector<std::pair<std::size_t, nlohmann::json>> nodes;
        const auto add = [&](const glm::dvec4 &color, const nlohmann::json &node) {
            nodes.emplace_back(materials.size(), node);
            materials.push_back(unlit_material(color));
            if (!lit) { return; }
            materials.back().erase("extensions");
            materials.back()["pbrMetallicRoughness"]["metallicFactor"] = 0.0;
        };
        for (std::size_t card = 0; card < HIDDEN_CARDS; ++card) {
            const auto column = static_cast<float>(card % HIDDEN_COLUMNS);
            const auto row = static_cast<float>(card / HIDDEN_COLUMNS);
            const double shade = 0.2 + 0.03 * static_cast<double>(card);
            const glm::vec3 centre(column - 2.5F, row - 1.5F, -4.0F);
            // Each lit card stands close before a plate, whose rim it darkens by SSAO.
            const glm::vec3 behind = centre - glm::vec3(0.0F, 0.0F, 0.15F);
            if (lit) { add(glm::dvec4(0.8, 0.8, 0.8, 1.0), upright_card(behind, 0.85F)); }
            add(glm::dvec4(shade, 0.9 - shade, 0.1, 1.0), upright_card(centre, 0.6F));
            if (card % 2U == 1U) { materials.back()["doubleSided"] = false; }
        }
        if (with_wall) { add(glm::dvec4(0.1, 0.2, 0.7, 1.0), upright_card(glm::vec3(0.0F), 6.0F)); }
        add(glm::dvec4(0.8, 0.2, 0.2, 1.0), upright_card(glm::vec3(-4.5F, 0.0F, 0.0F), 1.5F));
        add(glm::dvec4(0.2, 0.8, 0.2, 1.0), upright_card(glm::vec3(4.5F, 0.0F, 0.0F), 1.5F));
        add(glm::dvec4(0.9, 0.9, 0.1, 0.5), upright_card(glm::vec3(0.0F, 1.0F, 3.0F), 0.5F));
        make_card_scene(gltf, materials, nodes);
    });
}

// On a circle round the wall's middle, looking at it; at 0 degrees the wall hides its 24 cards.
void look_from(EngineHarness &harness, float degrees)
{
    const float turn = glm::radians(degrees);
    harness.camera->set_camera_position(WALL_DISTANCE * glm::vec3(std::sin(turn), 0.0F, std::cos(turn)));
    harness.camera->set_orientation(-90.0F - degrees, 0.0F);
}

std::size_t pixels_apart(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b)
{
    if (a.empty() || a.size() != b.size()) { return std::max<std::size_t>(a.size(), 1U); }
    std::size_t apart = 0;
    for (std::size_t pixel = 0; pixel < a.size() / 4U; ++pixel) {
        if (channel_delta(a, b, pixel) != 0) { ++apart; }
    }
    return apart;
}

std::vector<uint8_t> frame_of(EngineHarness &harness)
{
    uint32_t width = 0;
    uint32_t height = 0;
    return harness.capture_frame(width, height);
}

std::string base64(std::span<const float> values)
{
    constexpr std::string_view DIGITS = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const std::span<const std::byte> bytes = std::as_bytes(values);
    std::string text;
    for (std::size_t first = 0; first < bytes.size(); first += 3U) {
        uint32_t three = 0;
        for (std::size_t i = 0; i < 3U; ++i) {
            const std::byte next = first + i < bytes.size() ? bytes[first + i] : std::byte{ 0 };
            three = (three << 8U) | std::to_integer<uint32_t>(next);
        }
        for (std::size_t digit = 0; digit < 4U; ++digit) {
            const bool written = first + digit <= bytes.size();
            text += written ? DIGITS[(three >> (18U - 6U * digit)) & 63U] : '=';
        }
    }
    return text;
}

// A sheet of `quads` squared quads at `side` squared places that fill the view, 4 units from a wall on one side.
std::optional<GltfVariant> write_sheets(std::size_t quads, std::size_t side)
{
    return write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_cull_sheets.gltf", [=](auto &gltf) {
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit" });
        const float step = 6.0F / static_cast<float>(side);
        std::vector<std::pair<std::size_t, nlohmann::json>> nodes = { { 0U,
          upright_card(glm::vec3(0.0F, 0.0F, 4.0F), 7.5F) } };
        for (std::size_t place = 0; place < side * side; ++place) {
            const glm::vec3 corner(static_cast<float>(place % side), static_cast<float>(place / side), 0.0F);
            nodes.emplace_back(1U,
              upright_card(glm::vec3(-3.0F, -3.0F, 0.0F) + step * (corner + glm::vec3(0.5F, 0.5F, 0.0F)), 0.8F * step));
        }
        make_card_scene(
          gltf, { unlit_material(glm::dvec4(0.1, 0.2, 0.7, 1.0)), unlit_material(glm::dvec4(1.0)) }, nodes);
        std::vector<float> corners;
        const float edge = 1.0F / static_cast<float>(quads);
        for (std::size_t quad = 0; quad < quads * quads; ++quad) {
            const float x = static_cast<float>(quad % quads) * edge - 0.5F;
            const float y = static_cast<float>(quad / quads) * edge - 0.5F;
            for (const auto &[right, up] :
              std::array<std::array<float, 2>, 6>{
                { { 0.0F, 0.0F }, { 1.0F, 0.0F }, { 1.0F, 1.0F }, { 0.0F, 0.0F }, { 1.0F, 1.0F }, { 0.0F, 1.0F } } }) {
                corners.insert(corners.end(), { x + right * edge, y + up * edge, 0.0F });
            }
        }
        const std::size_t bytes = corners.size() * sizeof(float);
        gltf["buffers"].push_back(
          { { "byteLength", bytes }, { "uri", "data:application/octet-stream;base64," + base64(corners) } });
        gltf["bufferViews"].push_back({ { "buffer", gltf["buffers"].size() - 1U }, { "byteLength", bytes } });
        gltf["accessors"].push_back({ { "bufferView", gltf["bufferViews"].size() - 1U },
          { "componentType", 5126 },
          { "count", corners.size() / 3U },
          { "type", "VEC3" },
          { "min", { -0.5, -0.5, 0.0 } },
          { "max", { 0.5, 0.5, 0.0 } } });
        gltf["meshes"][1]["primitives"][0] = { { "attributes", { { "POSITION", gltf["accessors"].size() - 1U } } },
            { "material", 1 } };
    });
}

// Records and waits, with every earlier frame done.
void run_once(const std::shared_ptr<Kataglyphis::VulkanDevice> &device,
  const std::function<void(vk::CommandBuffer)> &record)
{
    const vk::Device logical = device->getLogicalDevice();
    ASSERT_EQ(logical.waitIdle(), vk::Result::eSuccess);
    vk::CommandPoolCreateInfo pool_info{};
    pool_info.queueFamilyIndex = device->getGraphicsQueueFamily();
    auto [pool_result, pool] = logical.createCommandPoolUnique(pool_info);
    ASSERT_EQ(pool_result, vk::Result::eSuccess);
    const auto [allocated, buffers] =
      logical.allocateCommandBuffers(vk::CommandBufferAllocateInfo{ pool.get(), vk::CommandBufferLevel::ePrimary, 1 });
    ASSERT_EQ(allocated, vk::Result::eSuccess);
    const vk::CommandBuffer commands = buffers.front();
    const vk::CommandBufferBeginInfo begin{ vk::CommandBufferUsageFlagBits::eOneTimeSubmit };
    ASSERT_EQ(commands.begin(&begin), vk::Result::eSuccess);
    record(commands);
    ASSERT_EQ(commands.end(), vk::Result::eSuccess);
    const vk::CommandBufferSubmitInfo submitted{ commands };
    vk::SubmitInfo2 submit{};
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &submitted;
    ASSERT_EQ(device->getGraphicsQueue().submit2(1, &submit, nullptr), vk::Result::eSuccess);
    ASSERT_EQ(logical.waitIdle(), vk::Result::eSuccess);
}

void create_host_buffer(Kataglyphis::VulkanBuffer &buffer,
  const std::shared_ptr<Kataglyphis::VulkanDevice> &device,
  vk::DeviceSize bytes)
{
    buffer.create(device,
      "culling test",
      bytes,
      vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eTransferDst,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
}

// What the last frame's indirect calls were told, from the buffer they read.
std::vector<vk::DrawIndexedIndirectCommand> draws_told(EngineHarness &harness, DrawList list)
{
    const OcclusionCuller &culling = harness.renderer->occlusionCulling();
    const std::size_t count = culling.drawCount();
    std::vector<vk::DrawIndexedIndirectCommand> told(count);
    if (count == 0U) { return told; }
    const std::shared_ptr<Kataglyphis::VulkanDevice> device = harness.renderer->sharedDevice();
    const vk::DeviceSize bytes = count * sizeof(vk::DrawIndexedIndirectCommand);
    Kataglyphis::VulkanBuffer host;
    create_host_buffer(host, device, bytes);
    run_once(device, [&](vk::CommandBuffer commands) {
        const vk::BufferCopy region{ static_cast<vk::DeviceSize>(list) * bytes, 0, bytes };
        commands.copyBuffer(culling.drawArguments(), host.getBuffer(), 1, &region);
    });
    std::memcpy(told.data(), host.getMappedData(), bytes);
    return told;
}

std::size_t drawn_of(const std::vector<vk::DrawIndexedIndirectCommand> &told)
{
    return static_cast<std::size_t>(
      std::count_if(told.begin(), told.end(), [](const auto &draw) { return draw.instanceCount != 0U; }));
}

// One switch, one settled picture each way; the counts must be those of the culled frames.
void expect_the_same_picture(EngineHarness &harness, const std::string &when)
{
    auto &renderer_vars = harness.settings.renderer;
    renderer_vars.occlusion_culling_enabled = false;
    harness.render_frames(SETTLE_FRAMES);
    const std::vector<uint8_t> all = frame_of(harness);
    EXPECT_EQ(harness.feedback.visibility.occlusion_considered, 0U) << when << ": counts without culling";
    renderer_vars.occlusion_culling_enabled = true;
    harness.render_frames(COUNTED_FRAMES);
    const std::vector<uint8_t> culled = frame_of(harness);
    EXPECT_GT(luminance_stddev(all), 1.0) << when << ": nothing to compare";
    EXPECT_EQ(pixels_apart(all, culled), 0U) << when << ": culling changed pixels";
    EXPECT_GT(harness.feedback.visibility.occlusion_considered, 0U) << when << ": nothing was culled on the GPU";
    EXPECT_FALSE(harness.renderer->hasDeviceLost()) << when;
}

}// namespace

// The 24 cards behind the wall cost no draw, on every raster path, and no pixel tells.
TEST(GoldenRender, OcclusionCullingDrawsTheSamePictureWithoutWhatAWallHides)
{
    SKIP_WITHOUT_GPU();

    const auto wall = write_wall_scene();
    ASSERT_TRUE(wall.has_value()) << "could not write the wall scene";
    const std::string wall_path = wall->string();
    const ScopedModelOverride model_override(wall_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    ASSERT_TRUE(harness.feedback.offersOcclusionCulling) << "llvmpipe draws indirectly; the feature choice broke";
    const ScopedValidationErrorCounter validation;
    look_from(harness, 0.0F);

    for (const RasterPath &path : RASTER_PATHS) {
        SCOPED_TRACE(path.name);
        draw_by(harness, path);
        harness.settings.renderer.occlusion_culling_enabled = false;
        harness.render_frames(SETTLE_FRAMES);
        EXPECT_EQ(harness.feedback.visibility.meshes_drawn, OPAQUE_CARDS + 1U);
        EXPECT_EQ(harness.feedback.visibility.prepass_drawn, draws_a_prepass(path) ? OPAQUE_CARDS : 0U);
        EXPECT_EQ(harness.renderer->sceneTargetFootprint().cullingBytes, 0U) << "held without the switch";

        expect_the_same_picture(harness, path.name);
        const auto &visibility = harness.feedback.visibility;
        EXPECT_EQ(visibility.occlusion_considered, OPAQUE_CARDS) << "the glass has no place in the GPU's draws";
        EXPECT_EQ(visibility.occlusion_drawn, 3U) << "only the wall and the cards beside it show";
        EXPECT_EQ(visibility.meshes_drawn, 4U) << "those and the glass";
        EXPECT_EQ(visibility.prepass_drawn, draws_a_prepass(path) ? 3U : 0U) << "SSAO's prepass draws what is hidden";
        EXPECT_EQ(visibility.meshes_total, OPAQUE_CARDS + 1U);

        // The counts come from the shader that culls; these are the words the device drew by.
        EXPECT_GT(harness.renderer->occlusionCulling().callCount(), 1U) << "two cull modes went into one call";
        EXPECT_EQ(drawn_of(draws_told(harness, DrawList::Early)), 3U);
        EXPECT_EQ(drawn_of(draws_told(harness, DrawList::Late)), 0U) << "a still view found something new";
        const std::vector<vk::DrawIndexedIndirectCommand> told = draws_told(harness, DrawList::All);
        ASSERT_EQ(told.size(), OPAQUE_CARDS);
        EXPECT_EQ(drawn_of(told), 3U);
        for (std::size_t card = 0; card < HIDDEN_CARDS; ++card) {
            EXPECT_EQ(told[card].instanceCount, 0U) << "hidden card " << card << " was drawn";
        }
        EXPECT_GT(harness.renderer->sceneTargetFootprint().cullingBytes, 0U);
    }
    EXPECT_EQ(validation.errorCount(), 0);
}

// Cards that reach past a wall by a seventh of a pixel show in one sample of four and at no pixel's middle.
TEST(GoldenRender, OcclusionCullingKeepsWhatOneOfFourSamplesShows)
{
    SKIP_WITHOUT_GPU();

    // The last column of a texel on the pyramid's first four levels, so no level reads past the wall for a small card.
    constexpr uint32_t COLUMN = 879;
    constexpr std::size_t CARDS = 12;
    constexpr float CARD_PIXELS = 6.0F;
    constexpr float CARD_Z = -4.0F;
    // Of the standard pattern's columns, at 1/8 to 7/8 of a pixel, only the last lies between the two edges.
    constexpr float WALL_EDGE = static_cast<float>(COLUMN) + 0.8F;
    constexpr float CARD_EDGE = static_cast<float>(COLUMN) + 0.95F;
    const float focal = 0.5F * static_cast<float>(WINDOW_HEIGHT) / std::tan(glm::radians(45.0F) * 0.5F);
    const auto world = [focal](float pixels, float z) { return pixels * (WALL_DISTANCE - z) / focal; };
    const auto right_of_middle = [](float x) { return x - 0.5F * static_cast<float>(WINDOW_WIDTH); };
    const auto card_row = [](std::size_t card) { return -220.0F + 40.0F * static_cast<float>(card); };
    const auto scene = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_cull_edge.gltf", [&](auto &gltf) {
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit" });
        const float half_wall = world(right_of_middle(WALL_EDGE), 0.0F);
        std::vector<nlohmann::json> materials = { unlit_material(glm::dvec4(0.0, 0.2, 0.3, 1.0)) };
        std::vector<std::pair<std::size_t, nlohmann::json>> nodes = { { 0U,
          upright_card(glm::vec3(0.0F), 2.0F * half_wall) } };
        for (std::size_t card = 0; card < CARDS; ++card) {
            const glm::vec3 centre(
              world(right_of_middle(CARD_EDGE) - 0.5F * CARD_PIXELS, CARD_Z), world(card_row(card), CARD_Z), CARD_Z);
            nodes.emplace_back(materials.size(), upright_card(centre, world(CARD_PIXELS, CARD_Z)));
            materials.push_back(unlit_material(glm::dvec4(1.0)));
        }
        make_card_scene(gltf, materials, nodes);
    });
    ASSERT_TRUE(scene.has_value()) << "could not write the wall and the cards at its edge";
    const std::string scene_path = scene->string();
    const ScopedModelOverride model_override(scene_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    ASSERT_EQ(harness.renderer->sceneExtent(), (vk::Extent2D{ WINDOW_WIDTH, WINDOW_HEIGHT }));
    const ScopedValidationErrorCounter validation;
    harness.settings.scene.skybox_enabled = false;
    look_from(harness, 0.0F);
    // How many cards brighten the wall's last column over the row midway to the next card.
    const auto cards_seen = [&](const std::vector<uint8_t> &frame) {
        const auto red = [&](float up) {
            const auto row = static_cast<std::size_t>(0.5F * static_cast<float>(WINDOW_HEIGHT) - up);
            return static_cast<int>(frame.at((row * WINDOW_WIDTH + COLUMN) * 4U));
        };
        std::size_t seen = 0;
        for (std::size_t card = 0; card < CARDS; ++card) {
            if (red(card_row(card)) > red(card_row(card) + 20.0F) + 20) { ++seen; }
        }
        return seen;
    };

    for (const RasterPath &path : RASTER_PATHS) {
        SCOPED_TRACE(path.name);
        draw_by(harness, path);
        expect_the_same_picture(harness, path.name);
        const bool sampled = path.msaa == MsaaMode::Four;
        EXPECT_EQ(cards_seen(frame_of(harness)), sampled ? CARDS : 0U) << "the cards stand at the wrong place";
        EXPECT_EQ(harness.feedback.visibility.occlusion_considered, CARDS + 1U);
        EXPECT_EQ(harness.feedback.visibility.occlusion_drawn, sampled ? CARDS + 1U : 1U)
          << "one depth a pixel hides the cards, and four do not";

        // From the left the wall covers the cards whole, so the first frame from the middle has not shown them before.
        const auto step_to_the_middle = [&](bool culling) {
            harness.settings.renderer.occlusion_culling_enabled = culling;
            harness.camera->set_camera_position(glm::vec3(-0.6F, 0.0F, WALL_DISTANCE));
            harness.render_frames(COUNTED_FRAMES);
            look_from(harness, 0.0F);
            return frame_of(harness);
        };
        const std::vector<uint8_t> all = step_to_the_middle(false);
        EXPECT_EQ(pixels_apart(all, step_to_the_middle(true)), 0U) << "a card came a frame late";
        if (sampled && draws_a_prepass(path)) {
            EXPECT_EQ(drawn_of(draws_told(harness, DrawList::All)), 1U) << "the prepass drew cards it cannot show";
            EXPECT_EQ(drawn_of(draws_told(harness, DrawList::Rest)), CARDS)
              << "the forward pass took the prepass's word for what its four samples show";
        }
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation.errorCount(), 0);
}

// Each frame shows another side of the wall than the last: what was hidden a frame ago must be there at once.
TEST(GoldenRender, OcclusionCullingMissesNothingWhileTheCameraTurns)
{
    SKIP_WITHOUT_GPU();

    const auto wall = write_wall_scene();
    ASSERT_TRUE(wall.has_value()) << "could not write the wall scene";
    const std::string wall_path = wall->string();
    const ScopedModelOverride model_override(wall_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    constexpr std::array<float, 9> TURNS = { 4.0F, 12.0F, 35.0F, 60.0F, 90.0F, 135.0F, 180.0F, 20.0F, 0.0F };

    for (const RasterPath &path : RASTER_PATHS) {
        SCOPED_TRACE(path.name);
        draw_by(harness, path);
        const auto turn = [&](bool culling) {
            harness.settings.renderer.occlusion_culling_enabled = culling;
            look_from(harness, 0.0F);
            harness.render_frames(COUNTED_FRAMES);
            std::vector<std::vector<uint8_t>> frames;
            for (const float degrees : TURNS) {
                look_from(harness, degrees);
                frames.push_back(frame_of(harness));
            }
            return frames;
        };
        const std::vector<std::vector<uint8_t>> all = turn(false);
        const std::vector<std::vector<uint8_t>> culled = turn(true);
        for (std::size_t step = 0; step < TURNS.size(); ++step) {
            EXPECT_EQ(pixels_apart(all[step], culled[step]), 0U) << "at " << TURNS[step] << " degrees";
        }
        // A test that hides nothing would pass the above: the views have to differ, and the last one to cull.
        EXPECT_GT(pixels_apart(all[2], all[8]), 1000U);
        harness.render_frames(COUNTED_FRAMES);
        EXPECT_EQ(harness.feedback.visibility.occlusion_drawn, 3U);
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// SSAO reads a depth without the hidden cards and must darken what a turn uncovers as if they had all been drawn.
TEST(GoldenRender, CullingSsaosPrepassKeepsTheOcclusionWhileTheCameraTurns)
{
    SKIP_WITHOUT_GPU();

    constexpr bool LIT = true;
    const auto wall = write_wall_scene(true, LIT);
    ASSERT_TRUE(wall.has_value()) << "could not write the lit wall scene";
    const std::string wall_path = wall->string();
    const ScopedModelOverride model_override(wall_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    const ScopedValidationErrorCounter validation;
    // The sky's light alone, all of which SSAO may take.
    harness.settings.scene.shadows_enabled = false;
    harness.settings.scene.directional_light_radiance = 0.0F;
    harness.settings.scene.directional_light_ambient = 1.0F;
    constexpr std::array<float, 5> TURNS = { 12.0F, 35.0F, 60.0F, 20.0F, 0.0F };
    constexpr std::size_t WIDEST = 2;
    constexpr unsigned int CARDS_AND_PLATES = OPAQUE_CARDS + HIDDEN_CARDS;
    const auto &visibility = harness.feedback.visibility;

    for (const RasterPath &path : RASTER_PATHS) {
        if (path.ssao == 0.0F) { continue; }
        SCOPED_TRACE(path.name);
        draw_by(harness, path);
        const auto turn = [&](bool culling, float ssao) {
            harness.settings.renderer.occlusion_culling_enabled = culling;
            harness.settings.renderer.ssao_strength = ssao;
            look_from(harness, 0.0F);
            harness.render_frames(COUNTED_FRAMES);
            if (ssao > 0.0F) {
                EXPECT_EQ(visibility.prepass_drawn, culling ? 3U : CARDS_AND_PLATES)
                  << (culling ? "the prepass draws what the wall hides" : "the prepass left out a card");
            }
            std::vector<std::vector<uint8_t>> frames;
            for (const float degrees : TURNS) {
                look_from(harness, degrees);
                frames.push_back(frame_of(harness));
            }
            return frames;
        };
        const std::vector<std::vector<uint8_t>> open = turn(false, 0.0F);
        const std::vector<std::vector<uint8_t>> all = turn(false, 1.0F);
        const std::vector<std::vector<uint8_t>> culled = turn(true, 1.0F);
        for (std::size_t step = 0; step < TURNS.size(); ++step) {
            EXPECT_EQ(pixels_apart(all[step], culled[step]), 0U) << "at " << TURNS[step] << " degrees";
        }
        EXPECT_GT(pixels_apart(open[WIDEST], all[WIDEST]), 1000U) << "SSAO darkens nothing that culling could spoil";
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation.errorCount(), 0);
}

// The wall is a model of its own and is gone from one frame to the next, then back.
TEST(GoldenRender, ACardBehindAWallIsDrawnInTheFrameTheWallLeaves)
{
    SKIP_WITHOUT_GPU();

    const auto wall = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_cull_wall_alone.gltf", [](auto &gltf) {
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit" });
        make_card_scene(
          gltf, { unlit_material(glm::dvec4(0.1, 0.2, 0.7, 1.0)) }, { { 0U, upright_card(glm::vec3(0.0F), 6.0F) } });
    });
    const auto cards = write_wall_scene(false);
    ASSERT_TRUE(wall.has_value() && cards.has_value()) << "could not write the wall and the cards";
    const std::string wall_path = wall->string();
    const ScopedModelOverride model_override(wall_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    ASSERT_TRUE(harness.renderer->addModel(cards->string(), glm::mat4(1.0F)).has_value());
    look_from(harness, 0.0F);
    auto &scene_vars = harness.settings.scene;
    const auto put_wall = [&](float height) {
        scene_vars.model_position[1] = height;
        scene_vars.model_transform_changed = true;
        std::vector<uint8_t> frame = frame_of(harness);
        scene_vars.model_transform_changed = false;
        return frame;
    };

    for (const RasterPath &path : RASTER_PATHS) {
        SCOPED_TRACE(path.name);
        draw_by(harness, path);
        std::array<std::vector<uint8_t>, 2> gone;
        std::array<std::vector<uint8_t>, 2> back;
        for (const bool culling : { false, true }) {
            harness.settings.renderer.occlusion_culling_enabled = culling;
            harness.render_frames(COUNTED_FRAMES);
            if (culling) { EXPECT_EQ(harness.feedback.visibility.occlusion_drawn, 3U) << "the wall hides nothing"; }
            gone.at(culling ? 1U : 0U) = put_wall(100.0F);
            if (culling) {
                EXPECT_EQ(drawn_of(draws_told(harness, DrawList::Late)), HIDDEN_CARDS)
                  << "the second half of the frame did not draw what the wall had hidden";
            }
            harness.render_frames(SETTLE_FRAMES);
            back.at(culling ? 1U : 0U) = put_wall(0.0F);
        }
        EXPECT_GT(pixels_apart(gone[0], back[0]), 1000U) << "the cards behind the wall never showed";
        EXPECT_EQ(pixels_apart(gone[0], gone[1]), 0U) << "a card came a frame late";
        EXPECT_EQ(pixels_apart(back[0], back[1]), 0U);
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// Calls that read every record, the shaders' uniform-index twins, and a device whose draws stay with the CPU.
TEST(GoldenRender, OcclusionCullingDrawsTheSameOnDevicesThatLackAFeature)
{
    SKIP_WITHOUT_GPU();

    const auto wall = write_wall_scene();
    ASSERT_TRUE(wall.has_value()) << "could not write the wall scene";
    const std::string wall_path = wall->string();
    const ScopedModelOverride model_override(wall_path.c_str());
    {
        const ScopedEnvVar no_count("KATAGLYPHIS_NO_DRAW_COUNT", "1");
        const ScopedEnvVar uniform_index("KATAGLYPHIS_FORCE_UNIFORM_TEXTURE_INDEX", "1");
        EngineHarness harness;
        SKIP_WITHOUT_FRAME_CAPTURE(harness);
        const ScopedValidationErrorCounter validation;
        EXPECT_EQ(harness.renderer->sharedDevice()->indirectDraws(), Kataglyphis::IndirectDraws::Whole);
        look_from(harness, 0.0F);
        for (const RasterPath &path : RASTER_PATHS) {
            SCOPED_TRACE(path.name);
            draw_by(harness, path);
            expect_the_same_picture(harness, path.name);
            EXPECT_EQ(harness.feedback.visibility.occlusion_drawn, 3U);
        }
        EXPECT_EQ(validation.errorCount(), 0);
    }
    const ScopedEnvVar no_draws("KATAGLYPHIS_NO_INDIRECT_DRAWS", "1");
    EngineHarness harness;
    EXPECT_FALSE(harness.feedback.offersOcclusionCulling) << "the editor offers a switch that does nothing";
    look_from(harness, 0.0F);
    harness.useForwardRaster().occlusion_culling_enabled = true;
    harness.render_frames(COUNTED_FRAMES);
    EXPECT_EQ(harness.feedback.visibility.meshes_drawn, OPAQUE_CARDS + 1U) << "the CPU's path does not draw it all";
    EXPECT_EQ(harness.feedback.visibility.occlusion_considered, 0U);
    EXPECT_EQ(harness.renderer->sceneTargetFootprint().cullingBytes, 0U);
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// Meshes past what one merged buffer holds stay with the CPU; with no memory for any, all do until there is some.
TEST(GoldenRender, OcclusionCullingLeavesTheCpuWhatTheDeviceHasNoMemoryFor)
{
    SKIP_WITHOUT_GPU();

    const auto wall = write_wall_scene();
    ASSERT_TRUE(wall.has_value()) << "could not write the wall scene";
    const std::string wall_path = wall->string();
    const ScopedModelOverride model_override(wall_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    const ScopedValidationErrorCounter validation;
    look_from(harness, 0.0F);
    // The first ten cards stand behind the wall; how many vertices one takes is the loader's to say.
    constexpr unsigned int FIT = 10;
    const Kataglyphis::Mesh *const card = harness.scene->findMesh(0, 0);
    ASSERT_NE(card, nullptr);
    const std::string ten_cards = std::to_string(FIT * card->getVertexCount() * sizeof(Vertex));
    const auto &visibility = harness.feedback.visibility;

    for (const RasterPath &path : RASTER_PATHS) {
        SCOPED_TRACE(path.name);
        draw_by(harness, path);
        {
            const ScopedEnvVar one_buffer("KATAGLYPHIS_CULLED_BUFFER_BYTES", ten_cards);
            expect_the_same_picture(harness, "with room for ten cards");
            EXPECT_EQ(visibility.occlusion_considered, FIT);
            EXPECT_EQ(visibility.occlusion_drawn, 0U) << "the wall that the CPU draws hides none of them";
            EXPECT_EQ(visibility.meshes_drawn, OPAQUE_CARDS + 1U - FIT);
        }
        {
            const ScopedEnvVar no_room("KATAGLYPHIS_CULLED_GEOMETRY_BYTES", "1");
            harness.settings.renderer.occlusion_culling_enabled = false;
            harness.render_frames(SETTLE_FRAMES);
            const std::vector<uint8_t> all = frame_of(harness);
            harness.settings.renderer.occlusion_culling_enabled = true;
            harness.render_frames(COUNTED_FRAMES);
            EXPECT_EQ(pixels_apart(all, frame_of(harness)), 0U);
            EXPECT_EQ(visibility.occlusion_considered, 0U) << "the geometry went into memory that is not there";
            EXPECT_EQ(visibility.meshes_drawn, OPAQUE_CARDS + 1U);
            EXPECT_EQ(harness.renderer->sceneTargetFootprint().cullingBytes, 0U);
        }
        // Nothing in the scene changes, only the memory.
        harness.render_frames(COUNTED_FRAMES);
        EXPECT_EQ(visibility.occlusion_considered, OPAQUE_CARDS) << "the draws never came back";
        EXPECT_EQ(visibility.occlusion_drawn, 3U);
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation.errorCount(), 0);
}

// The clip changes a posed mesh's winding, which no indirect draw has a use for: the wall's draws must stay.
TEST(GoldenRender, AWindingAClipTurnsLeavesTheIndirectDrawsAlone)
{
    SKIP_WITHOUT_GPU();

    const auto wall = write_wall_scene();
    ASSERT_TRUE(wall.has_value()) << "could not write the wall scene";
    const std::string wall_path = wall->string();
    const ScopedModelOverride model_override(wall_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    const std::string cubes = Kataglyphis::TestSupport::oxidantGltfFixture("skinned_mirroring.gltf");
    const glm::mat4 before_the_wall = glm::translate(glm::mat4(1.0F), glm::vec3(0.0F, -1.5F, 4.0F));
    ASSERT_TRUE(harness.renderer->addModel(cubes, before_the_wall).has_value());
    look_from(harness, 0.0F);
    auto &animation = harness.settings.scene.animation;
    animation.playing = false;
    animation.timeS = 0.25F;
    harness.useForwardRaster().occlusion_culling_enabled = true;
    harness.render_frames(COUNTED_FRAMES);
    const OcclusionCuller &culling = harness.renderer->occlusionCulling();
    const vk::Buffer drawn_by = culling.drawArguments();
    ASSERT_TRUE(drawn_by);
    ASSERT_EQ(harness.scene->getObjectDescriptions().back().winding, 0U);

    animation.timeS = 0.75F;
    harness.render_frame();
    ASSERT_NE(harness.scene->getObjectDescriptions().back().winding, 0U) << "the clip did not mirror a joint";
    EXPECT_EQ(culling.drawArguments(), drawn_by) << "the whole scene's geometry was copied anew";
    EXPECT_EQ(drawn_of(draws_told(harness, DrawList::Late)), 0U) << "the culler forgot what the last frame showed";
    expect_the_same_picture(harness, "after the clip mirrored a joint");
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// No memory type is all of these, as on a device whose memory is full; the next create() must find a clean buffer.
TEST(Integration, ABufferTheDeviceHasNoMemoryForIsReportedAndLeavesNothingBehind)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride rig(SHADOW_RIG_MODEL);
    const EngineHarness harness;
    const std::shared_ptr<Kataglyphis::VulkanDevice> device = harness.renderer->sharedDevice();
    const ScopedValidationErrorCounter validation;
    const vk::BufferUsageFlags usage = vk::BufferUsageFlagBits::eTransferDst;
    Kataglyphis::VulkanBuffer buffer;
    EXPECT_TRUE(buffer.tryCreate(device, "culling test", 64, usage, vk::MemoryPropertyFlagBits::eDeviceLocal));
    EXPECT_TRUE(buffer.getBuffer());
    EXPECT_FALSE(buffer.tryCreate(device,
      "culling test",
      64,
      usage,
      vk::MemoryPropertyFlagBits::eProtected | vk::MemoryPropertyFlagBits::eHostVisible));
    EXPECT_FALSE(buffer.getBuffer()) << "a handle to a buffer that was never made";
    create_host_buffer(buffer, device, 64);
    EXPECT_TRUE(buffer.getBuffer());
    EXPECT_GE(device->getMaxBufferBytes(), vk::DeviceSize{ 1 } << 30U) << "Vulkan guarantees one GiB";
    EXPECT_GT(device->freeDeviceMemory(), 0U);
    EXPECT_EQ(validation.errorCount(), 0);
}

// The default scene with a masked card, a mirrored cube, one whose clip the CPU's path draws, and lights and shadows.
TEST(GoldenRender, OcclusionCullingKeepsThePictureOfEveryKindOfMesh)
{
    SKIP_WITHOUT_GPU();

    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.settings.scene.animation.playing = false;
    const ScopedValidationErrorCounter validation;
    const auto beside = [](float x) { return glm::translate(glm::mat4(1.0F), glm::vec3(x, 4.0F, 15.0F)); };
    ASSERT_TRUE(harness.renderer->addModel(MASK_CARD_MODEL, panel_free_card_placement()).has_value());
    const std::string cube = Kataglyphis::TestSupport::oxidantGltfFixture("cube.gltf");
    ASSERT_TRUE(harness.renderer->addModel(cube, glm::scale(beside(-3.0F), glm::vec3(-1.0F, 1.0F, 1.0F))).has_value());
    const std::string sliding = Kataglyphis::TestSupport::oxidantGltfFixture("cube_animated.gltf");
    ASSERT_TRUE(harness.renderer->addModel(sliding, beside(0.0F)).has_value());

    for (const RasterPath &path : RASTER_PATHS) {
        SCOPED_TRACE(path.name);
        draw_by(harness, path);
        expect_the_same_picture(harness, path.name);
        const auto &visibility = harness.feedback.visibility;
        EXPECT_GT(visibility.meshes_total, visibility.occlusion_considered) << "the posed cube is no GPU draw";
        EXPECT_GT(visibility.meshes_drawn, visibility.occlusion_drawn) << "the CPU did not draw the posed cube";
    }
    EXPECT_EQ(validation.errorCount(), 0);
}

// OxidANT's scene of repeated meshes, half of it behind a wall that hides some places of a mesh and not the others.
TEST(GoldenRender, OcclusionCullingDrawsEveryPlaceOfASharedMesh)
{
    SKIP_WITHOUT_GPU();

    const std::string props = Kataglyphis::TestSupport::oxidantGltfFixture("instanced_props.gltf");
    const ScopedModelOverride model_override(props.c_str());
    const auto wall = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_cull_half.gltf", [](auto &gltf) {
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit" });
        make_card_scene(gltf,
          { unlit_material(glm::dvec4(0.1, 0.2, 0.7, 1.0)) },
          { { 0U, upright_card(glm::vec3(1.6F, 0.3F, 3.0F), 3.0F) } });
    });
    ASSERT_TRUE(wall.has_value()) << "could not write the wall";
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.settings.scene.animation.playing = false;
    const ScopedValidationErrorCounter validation;
    ASSERT_EQ(harness.scene->getMeshCount(0), 12U) << "the scene's repeated meshes were not shared";
    ASSERT_TRUE(harness.renderer->addModel(wall->string(), glm::mat4(1.0F)).has_value());
    // The fixture's own camera.
    harness.camera->set_camera_position(glm::vec3(0.0F, 0.3F, 5.5F));
    harness.camera->set_orientation(-90.0F, 0.0F);
    for (const RasterPath &path : RASTER_PATHS) {
        SCOPED_TRACE(path.name);
        draw_by(harness, path);
        expect_the_same_picture(harness, path.name);
        const auto &visibility = harness.feedback.visibility;
        EXPECT_EQ(visibility.meshes_total, 22U) << "a place counts as a mesh";
        EXPECT_GT(visibility.occlusion_considered, 13U) << "a place is no draw of its own";
        EXPECT_LT(visibility.occlusion_drawn, visibility.occlusion_considered);
        EXPECT_GT(visibility.meshes_drawn, visibility.occlusion_drawn) << "the panes and the posed mesh are the CPU's";
        // The places of one mesh share its indices, so its first index tells their draws.
        std::map<uint32_t, std::array<bool, 2>> meshes;
        for (const vk::DrawIndexedIndirectCommand &draw : draws_told(harness, DrawList::All)) {
            meshes[draw.firstIndex].at(draw.instanceCount != 0U ? 1U : 0U) = true;
        }
        EXPECT_TRUE(
          std::any_of(meshes.begin(), meshes.end(), [](const auto &mesh) { return mesh.second[0] && mesh.second[1]; }))
          << "no mesh is hidden at one place and drawn at another";
    }
    EXPECT_EQ(validation.errorCount(), 0);
}

// One mesh of 28 places: 24 behind a wall, two beside it and two mirrored ones, which show their only side.
TEST(GoldenRender, OcclusionCullingSkipsTheHiddenPlacesOfAMeshUpToALimit)
{
    SKIP_WITHOUT_GPU();

    constexpr unsigned int PLACES = HIDDEN_CARDS + 4U;
    const auto scene = write_gltf_variant(EMISSIVE_CARD_MODEL, "kataglyphis_cull_places.gltf", [](auto &gltf) {
        gltf["extensionsUsed"] = nlohmann::json::array({ "KHR_materials_unlit" });
        std::vector<nlohmann::json> materials = { unlit_material(glm::dvec4(0.1, 0.2, 0.7, 1.0)),
            unlit_material(glm::dvec4(0.9, 0.3, 0.1, 1.0)) };
        materials[1]["doubleSided"] = false;
        std::vector<std::pair<std::size_t, nlohmann::json>> nodes = { { 0U, upright_card(glm::vec3(0.0F), 6.0F) } };
        for (const float side : { -1.0F, 1.0F }) {
            nodes.emplace_back(1U, upright_card(glm::vec3(4.5F * side, 1.2F, 0.0F), 1.5F));
            nodes.emplace_back(1U,
              nlohmann::json{ { "translation", { 4.5F * side, -1.2F, 0.0F } }, { "scale", { -1.5F, 1.5F, 1.0F } } });
        }
        for (std::size_t card = 0; card < HIDDEN_CARDS; ++card) {
            const auto column = static_cast<float>(card % HIDDEN_COLUMNS);
            const auto row = static_cast<float>(card / HIDDEN_COLUMNS);
            nodes.emplace_back(1U, upright_card(glm::vec3(column - 2.5F, row - 1.5F, -4.0F), 0.6F));
        }
        make_card_scene(gltf, materials, nodes);
    });
    ASSERT_TRUE(scene.has_value()) << "could not write the wall and the mesh of many places";
    const std::string scene_path = scene->string();
    const ScopedModelOverride model_override(scene_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    ASSERT_EQ(harness.scene->getMeshCount(0), 2U) << "the cards do not share their mesh";
    const ScopedValidationErrorCounter validation;
    look_from(harness, 0.0F);
    const auto &visibility = harness.feedback.visibility;

    for (const RasterPath &path : RASTER_PATHS) {
        SCOPED_TRACE(path.name);
        draw_by(harness, path);
        {
            const ScopedEnvVar fewer("KATAGLYPHIS_CULLED_PLACES", std::to_string(PLACES - 1U));
            expect_the_same_picture(harness, "one place past the limit");
            EXPECT_EQ(visibility.occlusion_considered, 1U) << "the wall alone is the GPU's";
            EXPECT_EQ(visibility.meshes_drawn, PLACES + 1U) << "the CPU did not draw every place";
        }
        const ScopedEnvVar enough("KATAGLYPHIS_CULLED_PLACES", std::to_string(PLACES));
        expect_the_same_picture(harness, "at the limit");
        EXPECT_EQ(visibility.occlusion_considered, PLACES + 1U);
        EXPECT_EQ(visibility.occlusion_drawn, 5U) << "the wall and the four cards beside it show";
        EXPECT_EQ(visibility.meshes_drawn, 5U);
        EXPECT_EQ(visibility.meshes_total, PLACES + 1U);
        EXPECT_EQ(harness.renderer->occlusionCulling().callCount(), 3U)
          << "the wall's two sides, the cards' one, and the mirrored cards' winding";
        const std::vector<vk::DrawIndexedIndirectCommand> told = draws_told(harness, DrawList::All);
        ASSERT_EQ(told.size(), PLACES + 1U);
        EXPECT_TRUE(std::all_of(told.begin() + 2,
          told.end(),
          [&](const auto &draw) {
              return draw.firstIndex == told[1].firstIndex && draw.vertexOffset == told[1].vertexOffset;
          }))
          << "a place has a copy of the geometry of its own";

        // A moved model changes the matrix and the box of every record.
        harness.settings.scene.model_position[0] = 0.4F;
        harness.settings.scene.model_transform_changed = true;
        harness.render_frame();
        harness.settings.scene.model_transform_changed = false;
        expect_the_same_picture(harness, "after a move");
        EXPECT_EQ(visibility.occlusion_drawn, 5U);
        harness.settings.scene.model_position[0] = 0.0F;
        harness.settings.scene.model_transform_changed = true;
        harness.render_frame();
        harness.settings.scene.model_transform_changed = false;
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
    EXPECT_EQ(validation.errorCount(), 0);
}

// Disabled: times a record a place against one instanced draw, for OcclusionCuller.cpp's kMostPlaces.
TEST(GoldenRender, DISABLED_PlacesSweepTimesRecordsAgainstAnInstancedDraw)
{
    SKIP_WITHOUT_GPU();

    // Past GpuPassAverage's window, so each reading is its own setting's.
    constexpr int TIMED_FRAMES = static_cast<int>(Kataglyphis::GpuTimingSubsystem::GpuPassAverage::WINDOW) + 3;
    constexpr const char *LIMIT = "KATAGLYPHIS_CULLED_PLACES";
    for (const std::size_t quads : { 2U, 16U }) {
        for (const std::size_t side : { 4U, 16U, 32U, 64U }) {
            const auto scene = write_sheets(quads, side);
            ASSERT_TRUE(scene.has_value()) << "could not write the sheets";
            const std::string scene_path = scene->string();
            const ScopedModelOverride model_override(scene_path.c_str());
            EngineHarness harness;
            harness.useForwardRaster();
            harness.settings.scene.shadows_enabled = false;
            const auto &timings = harness.feedback.gpuTimings;
            for (const bool hidden : { false, true }) {
                look_from(harness, hidden ? 0.0F : 180.0F);
                std::array<double, 2> main_ms{};
                for (const bool records : { false, true }) {
                    const ScopedEnvVar limit(LIMIT, records ? std::to_string(side * side) : std::string("1"));
                    harness.settings.renderer.occlusion_culling_enabled = false;
                    harness.render_frames(SETTLE_FRAMES);
                    harness.settings.renderer.occlusion_culling_enabled = true;
                    harness.render_frames(TIMED_FRAMES);
                    const auto &visibility = harness.feedback.visibility;
                    EXPECT_EQ(visibility.occlusion_considered, records ? side * side + 1U : 1U);
                    if (records && hidden) { EXPECT_EQ(visibility.occlusion_drawn, 1U); }
                    if (records && !hidden) { EXPECT_GE(visibility.occlusion_drawn, side * side); }
                    main_ms.at(records ? 1U : 0U) =
                      static_cast<double>(timings.pass_ms[static_cast<std::size_t>(GpuTimedPass::Main)]);
                }
                GTEST_LOG_(INFO) << side * side << " places of " << quads * quads * 6U << " vertices, "
                                 << (hidden ? "hidden" : "in sight") << ": instanced " << main_ms[0]
                                 << " ms, a record each " << main_ms[1] << " ms";
            }
            ASSERT_FALSE(harness.renderer->hasDeviceLost());
        }
    }
}

// What makes the pyramid, the lists and the pipelines anew: another size, scale, scene and shader, and F12's shot.
TEST(GoldenRender, OcclusionCullingFollowsResizesReloadsAndNewScenes)
{
    SKIP_WITHOUT_GPU();

    const auto wall = write_wall_scene();
    ASSERT_TRUE(wall.has_value()) << "could not write the wall scene";
    const std::string wall_path = wall->string();
    const ScopedModelOverride model_override(wall_path.c_str());
    const Kataglyphis::TestSupport::ScopedTempDir shots("culled-shots");
    ASSERT_FALSE(shots.path().empty());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    harness.renderer->setScreenshotDirectory(shots.path());
    const ScopedValidationErrorCounter validation;
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.occlusion_culling_enabled = true;
    look_from(harness, 0.0F);
    harness.render_frames(COUNTED_FRAMES);
    const auto pyramid_is_the_scenes = [&] {
        return harness.renderer->occlusionCulling().depthPyramid().depthExtent() == harness.renderer->sceneExtent();
    };

    renderer_vars.render_scale = 0.61F;
    expect_the_same_picture(harness, "at another render scale");
    EXPECT_TRUE(pyramid_is_the_scenes());
    EXPECT_EQ(harness.feedback.visibility.occlusion_drawn, 3U);
    renderer_vars.render_scale = 1.0F;

    // While it culls, so the resize meets a pyramid.
    harness.resize_window(WINDOW_WIDTH / 2 + 7, WINDOW_HEIGHT / 2 + 5);
    harness.render_frames(COUNTED_FRAMES);
    EXPECT_TRUE(pyramid_is_the_scenes());
    expect_the_same_picture(harness, "at another window size");
    EXPECT_EQ(harness.feedback.visibility.occlusion_drawn, 3U);

    renderer_vars.shader_hot_reload_triggered = true;
    harness.render_frames(SETTLE_FRAMES);
    expect_the_same_picture(harness, "after a hot reload");
    EXPECT_EQ(harness.feedback.visibility.occlusion_drawn, 3U);

    // The reload drops the pipelines of both sample counts and makes those in use.
    renderer_vars.msaaMode = MsaaMode::Four;
    expect_the_same_picture(harness, "at four samples");
    renderer_vars.shader_hot_reload_triggered = true;
    harness.render_frames(SETTLE_FRAMES);
    expect_the_same_picture(harness, "after a hot reload at four samples");
    EXPECT_EQ(harness.feedback.visibility.occlusion_drawn, 3U);
    renderer_vars.msaaMode = MsaaMode::Off;
    expect_the_same_picture(harness, "back at one sample");
    EXPECT_EQ(harness.feedback.visibility.occlusion_drawn, 3U);

    const auto counts_before = harness.feedback.visibility;
    renderer_vars.screenshot_requested = true;
    harness.render_frame();
    harness.renderer->waitForScreenshots();
    harness.render_frames(COUNTED_FRAMES);
    EXPECT_FALSE(std::filesystem::is_empty(shots.path())) << "F12 saved nothing";
    EXPECT_TRUE(pyramid_is_the_scenes()) << "the shot kept its own pyramid";
    EXPECT_EQ(harness.feedback.visibility.occlusion_drawn, counts_before.occlusion_drawn);

    const glm::mat4 before_the_wall = glm::translate(glm::mat4(1.0F), glm::vec3(0.0F, 0.0F, 4.0F));
    ASSERT_TRUE(harness.renderer->addModel(MASK_CARD_MODEL, before_the_wall).has_value());
    expect_the_same_picture(harness, "with another model");
    EXPECT_EQ(harness.feedback.visibility.occlusion_drawn, 4U) << "the added card is before the wall";

    harness.renderer->recreateSwapChain();
    expect_the_same_picture(harness, "after the swapchain's recreation");
    EXPECT_FALSE(harness.renderer->hasFatalFrameError());
    EXPECT_EQ(validation.errorCount(), 0);
}

// Temporal AA moves the projection inside a pixel every frame; the still wall must go on hiding the same cards.
TEST(GoldenRender, OcclusionCullingHoldsStillUnderTemporalAasJitter)
{
    SKIP_WITHOUT_GPU();

    const auto wall = write_wall_scene();
    ASSERT_TRUE(wall.has_value()) << "could not write the wall scene";
    const std::string wall_path = wall->string();
    const ScopedModelOverride model_override(wall_path.c_str());
    EngineHarness harness;
    SKIP_WITHOUT_FRAME_CAPTURE(harness);
    auto &renderer_vars = harness.useForwardRaster();
    renderer_vars.temporal_aa = true;
    renderer_vars.occlusion_culling_enabled = true;
    look_from(harness, 0.0F);
    harness.render_frames(COUNTED_FRAMES);
    for (int frame = 0; frame < 2 * COUNTED_FRAMES; ++frame) {
        harness.render_frame();
        EXPECT_EQ(harness.feedback.visibility.occlusion_drawn, 3U) << "in frame " << frame;
    }
    EXPECT_FALSE(harness.renderer->hasDeviceLost());
}

// A texel is the smallest of the depths that halve down to it; an odd side's last row or column joins the last texel.
TEST(Integration, TheDepthPyramidHoldsTheFarthestDepthUnderEveryTexelAtOddSizes)
{
    SKIP_WITHOUT_GPU();

    const ScopedModelOverride rig(SHADOW_RIG_MODEL);
    EngineHarness harness;
    const std::shared_ptr<Kataglyphis::VulkanDevice> device = harness.renderer->sharedDevice();
    const ScopedValidationErrorCounter validation;
    HiZPyramid pyramid;
    pyramid.init(device, 1);
    std::mt19937 random(20261224U);

    for (const vk::Extent2D extent : { vk::Extent2D{ 321, 45 },
           vk::Extent2D{ 255, 129 },
           vk::Extent2D{ 64, 64 },
           vk::Extent2D{ 1, 7 },
           vk::Extent2D{ 3, 2 },
           vk::Extent2D{ 1, 1 } }) {
        SCOPED_TRACE(std::to_string(extent.width) + "x" + std::to_string(extent.height));
        std::vector<float> depth(std::size_t{ extent.width } * extent.height);
        for (float &value : depth) { value = std::generate_canonical<float, 24>(random); }

        pyramid.createPicture(extent);
        const std::vector<vk::Extent2D> &levels = pyramid.levelExtents();
        ASSERT_FALSE(levels.empty());
        std::vector<vk::BufferImageCopy> regions;
        std::size_t texels = 0;
        for (const vk::Extent2D &level : levels) {
            const auto mip = static_cast<uint32_t>(regions.size());
            regions.push_back(vk::BufferImageCopy{ texels * sizeof(float),
              0,
              0,
              vk::ImageSubresourceLayers{ vk::ImageAspectFlagBits::eColor, mip, 0, 1 },
              vk::Offset3D{},
              vk::Extent3D{ level.width, level.height, 1 } });
            texels += std::size_t{ level.width } * level.height;
        }
        Kataglyphis::VulkanBuffer upload;
        create_host_buffer(upload, device, depth.size() * sizeof(float));
        std::memcpy(upload.getMappedData(), depth.data(), depth.size() * sizeof(float));
        Kataglyphis::VulkanBuffer readback;
        create_host_buffer(readback, device, texels * sizeof(float));

        Kataglyphis::VulkanImage source;
        source.create(device,
          "culling test depth",
          extent.width,
          extent.height,
          1,
          vk::Format::eR32Sfloat,
          vk::ImageTiling::eOptimal,
          vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled,
          vk::MemoryPropertyFlagBits::eDeviceLocal);
        const vk::ImageViewCreateInfo view_info{ {},
            source.getImage(),
            vk::ImageViewType::e2D,
            vk::Format::eR32Sfloat,
            {},
            vk::ImageSubresourceRange{ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 } };
        const auto [made, view] = device->getLogicalDevice().createImageViewUnique(view_info);
        ASSERT_EQ(made, vk::Result::eSuccess);

        run_once(device, [&](vk::CommandBuffer commands) {
            Kataglyphis::recordImageBarrier(commands,
              Kataglyphis::buildImageMemoryBarrier(source.getImage(),
                vk::ImageLayout::eUndefined,
                vk::ImageLayout::eTransferDstOptimal,
                vk::PipelineStageFlagBits2::eNone,
                vk::AccessFlagBits2::eNone,
                vk::PipelineStageFlagBits2::eTransfer,
                vk::AccessFlagBits2::eTransferWrite));
            const vk::BufferImageCopy whole{ 0,
                0,
                0,
                vk::ImageSubresourceLayers{ vk::ImageAspectFlagBits::eColor, 0, 0, 1 },
                vk::Offset3D{},
                vk::Extent3D{ extent.width, extent.height, 1 } };
            commands.copyBufferToImage(
              upload.getBuffer(), source.getImage(), vk::ImageLayout::eTransferDstOptimal, 1, &whole);
            Kataglyphis::recordImageBarrier(commands,
              Kataglyphis::buildImageMemoryBarrier(source.getImage(),
                vk::ImageLayout::eTransferDstOptimal,
                vk::ImageLayout::eShaderReadOnlyOptimal,
                vk::PipelineStageFlagBits2::eTransfer,
                vk::AccessFlagBits2::eTransferWrite,
                vk::PipelineStageFlagBits2::eComputeShader,
                vk::AccessFlagBits2::eShaderSampledRead));
            pyramid.recordBuild(commands, 0, view.get());
            Kataglyphis::recordMemoryBarrier(commands,
              vk::PipelineStageFlagBits2::eComputeShader,
              vk::AccessFlagBits2::eShaderStorageWrite,
              vk::PipelineStageFlagBits2::eTransfer,
              vk::AccessFlagBits2::eTransferRead);
            commands.copyImageToBuffer(pyramid.image(),
              vk::ImageLayout::eGeneral,
              readback.getBuffer(),
              static_cast<uint32_t>(regions.size()),
              regions.data());
            Kataglyphis::recordMemoryBarrier(commands,
              vk::PipelineStageFlagBits2::eTransfer,
              vk::AccessFlagBits2::eTransferWrite,
              vk::PipelineStageFlagBits2::eHost,
              vk::AccessFlagBits2::eHostRead);
        });
        if (HasFatalFailure()) { return; }

        std::vector<float> built(texels);
        std::memcpy(built.data(), readback.getMappedData(), texels * sizeof(float));
        std::size_t first = 0;
        for (std::size_t mip = 0; mip < levels.size(); ++mip) {
            const vk::Extent2D level = levels[mip];
            std::vector<float> farthest(std::size_t{ level.width } * level.height, 2.0F);
            for (uint32_t y = 0; y < extent.height; ++y) {
                for (uint32_t x = 0; x < extent.width; ++x) {
                    const uint32_t tx = std::min(x >> (mip + 1U), level.width - 1U);
                    const uint32_t ty = std::min(y >> (mip + 1U), level.height - 1U);
                    float &texel = farthest[std::size_t{ ty } * level.width + tx];
                    texel = std::min(texel, depth[std::size_t{ y } * extent.width + x]);
                }
            }
            EXPECT_TRUE(
              std::equal(farthest.begin(), farthest.end(), built.begin() + static_cast<std::ptrdiff_t>(first)))
              << "level " << mip << " of " << level.width << "x" << level.height;
            first += farthest.size();
        }
        EXPECT_EQ((levels.back()), (vk::Extent2D{ 1, 1 })) << "the pyramid does not end in one texel";
    }
    EXPECT_EQ(validation.errorCount(), 0);
}
