// Build integrity: ray- and path-traced shaders share their hit fetch, index objects right, match the dispatch.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "BuildIntegrityScan.hpp"
#include "renderer/CullUniforms.hpp"
#include "renderer/PathTracingDispatch.hpp"
#include "renderer/PoseDispatch.hpp"

using namespace Kataglyphis::TestSupport::BuildIntegrity;

namespace {

// Counts opcodes instead of recording presence, for gates that need "at least N"; same not-a-module contract.
std::optional<std::map<uint32_t, std::size_t>> parse_spirv_opcode_counts(const fs::path &spv_path)
{
    const auto text = readFileText(spv_path);
    if (!text) { return std::nullopt; }
    const std::vector<char> raw(text->begin(), text->end());
    if (raw.size() < kSpirvHeaderWordCount * sizeof(uint32_t) || raw.size() % sizeof(uint32_t) != 0) {
        return std::nullopt;
    }

    std::vector<uint32_t> words(raw.size() / sizeof(uint32_t));
    std::memcpy(words.data(), raw.data(), raw.size());
    if (words[0] != kSpirvMagicNumber) { return std::nullopt; }

    std::map<uint32_t, std::size_t> counts;
    std::size_t pos = kSpirvHeaderWordCount;
    while (pos < words.size()) {
        const uint32_t instruction_word = words[pos];
        const uint32_t word_count = instruction_word >> 16U;
        const uint32_t opcode = instruction_word & 0xFFFFU;
        if (word_count == 0 || pos + word_count > words.size()) { break; }// malformed stream - stop, do not read OOB

        ++counts[opcode];
        pos += word_count;
    }
    return counts;
}

// The capabilities a module declares, which come first in it.
std::optional<std::set<uint32_t>> parse_spirv_capabilities(const fs::path &spv_path)
{
    constexpr uint32_t kOpCapability = 17;
    const auto text = readFileText(spv_path);
    if (!text || text->size() < kSpirvHeaderWordCount * sizeof(uint32_t)) { return std::nullopt; }
    std::vector<uint32_t> words(text->size() / sizeof(uint32_t));
    std::memcpy(words.data(), text->data(), words.size() * sizeof(uint32_t));
    if (words[0] != kSpirvMagicNumber) { return std::nullopt; }
    std::set<uint32_t> capabilities;
    for (std::size_t pos = kSpirvHeaderWordCount; pos + 1U < words.size(); pos += 2U) {
        if (words[pos] != ((2U << 16U) | kOpCapability)) { break; }
        capabilities.insert(words[pos + 1U]);
    }
    return capabilities;
}

constexpr uint32_t kDecorationBuiltIn = 11;

// BuiltIn values of OpDecorate, which opcode counts cannot tell apart; same not-a-module contract.
std::optional<std::set<uint32_t>> parse_spirv_builtin_decorations(const fs::path &spv_path)
{
    const auto text = readFileText(spv_path);
    if (!text) { return std::nullopt; }
    const std::vector<char> raw(text->begin(), text->end());
    if (raw.size() < kSpirvHeaderWordCount * sizeof(uint32_t) || raw.size() % sizeof(uint32_t) != 0) {
        return std::nullopt;
    }

    std::vector<uint32_t> words(raw.size() / sizeof(uint32_t));
    std::memcpy(words.data(), raw.data(), raw.size());
    if (words[0] != kSpirvMagicNumber) { return std::nullopt; }

    std::set<uint32_t> builtins;
    std::size_t pos = kSpirvHeaderWordCount;
    while (pos < words.size()) {
        const uint32_t instruction_word = words[pos];
        const uint32_t word_count = instruction_word >> 16U;
        const uint32_t opcode = instruction_word & 0xFFFFU;
        if (word_count == 0 || pos + word_count > words.size()) { break; }// malformed stream - stop, do not read OOB

        if (opcode == kOpDecorate && word_count >= 4 && words[pos + 2] == kDecorationBuiltIn) {
            builtins.insert(words[pos + 3]);
        }

        pos += word_count;
    }
    return builtins;
}

}// namespace

// Normals take WorldToObject as a row multiply, mul(v, M); the column form agrees only for orthonormal models.
TEST(BuildIntegrity, RayTracedNormalsUseTheInverseTransposeTransform)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    static const char *kFailureMessage =
      "the object->world normal transform must be the inverse-transpose of WorldToObject, applied as a row "
      "multiply (mul(normal, M)), not a column multiply (mul(M, normal)) - a column multiply only agrees "
      "with the correct transform when the model matrix has no rotation/scale, which the default scene never "
      "exercises";

    // Both traced modes take their normal from traced_hit.slang's one fetch.
    const fs::path traced_hit_path = repo_root / "Resources/ShadersSlang/common/traced_hit.slang";
    const auto traced_hit_text_opt = readFileText(traced_hit_path);
    ASSERT_TRUE(traced_hit_text_opt.has_value()) << "could not open " << traced_hit_path.string();
    const std::string &traced_hit_text = *traced_hit_text_opt;
    // Each corner's normal is transformed by itself.
    for (const std::string normal : { "v0.normal", "v1.normal", "v2.normal" }) {
        EXPECT_EQ(traced_hit_text.find("mul((float3x3)worldToObject, " + normal), std::string::npos)
          << "traced_hit.slang column-multiplies worldToObject for " << normal << " again. " << kFailureMessage;
        EXPECT_EQ(traced_hit_text.find("mul(worldToObject, float4(" + normal), std::string::npos)
          << "traced_hit.slang column-multiplies worldToObject for " << normal << " again. " << kFailureMessage;
        EXPECT_NE(traced_hit_text.find("mul(" + normal + ", (float3x3)worldToObject)"), std::string::npos)
          << "traced_hit.slang no longer row-multiplies worldToObject for " << normal << ". " << kFailureMessage;
    }
}

// A traced object-index source and how many instance-plus-geometry index pairs it must contain.
struct TracedObjectIndexFile
{
    std::string relative_path;
    int expected_pair_count;
};

// Update these counts when a traced object-index site is added, removed or moved.
const std::vector<TracedObjectIndexFile> kTracedObjectIndexFiles = {
    { "common/ray_queries.slang", 1 },
    { "common/alpha_test.slang", 1 },
    { "raytracing/raytrace.rchit.slang", 1 },
    { "raytracing/raytrace.rahit.slang", 1 },
};

// The custom index names a model's first mesh, so every traced index must add the geometry index to reach the hit mesh.
TEST(BuildIntegrity, TracedObjectIndexAddsTheGeometryIndex)
{
    const fs::path slang_root = slangRoot();
    ASSERT_TRUE(sourceExists(slang_root)) << "missing " << slang_root.string();

    static const std::regex kInstanceIndexRegex(R"(((?:Committed|Candidate)?)InstanceID\(\))");

    std::vector<std::string> violations;
    for (const auto &file : kTracedObjectIndexFiles) {
        const fs::path path = slang_root / file.relative_path;
        const auto lines = readFileLines(path);
        ASSERT_TRUE(lines.has_value()) << "could not read " << path.string();

        int pair_count = 0;
        for (const auto &raw_line : *lines) {
            const std::string line = strip_line_comment(raw_line);

            for (auto it = std::sregex_iterator(line.begin(), line.end(), kInstanceIndexRegex);
              it != std::sregex_iterator();
              ++it) {
                const std::string prefix = (*it)[1].str();
                const std::string geometry_call = prefix + "GeometryIndex()";
                if (line.find(geometry_call) == std::string::npos) {
                    violations.push_back(file.relative_path + ": '" + it->str() + "' with no matching '" + geometry_call
                                         + "' on the same line");
                } else {
                    ++pair_count;
                }
            }
        }

        EXPECT_EQ(pair_count, file.expected_pair_count)
          << file.relative_path << ": expected " << file.expected_pair_count
          << " instance+geometry index pair(s), found " << pair_count
          << " - update kTracedObjectIndexFiles in TracedObjectIndexAddsTheGeometryIndex "
             "if this file's traced object-index sites changed";
    }

    EXPECT_TRUE(violations.empty())
      << violations.size()
      << " traced object-index site(s) use an instance accessor with no matching geometry accessor - "
         "a multi-mesh model resolves every mesh past its first to mesh 0's vertex/index/material "
         "buffers unless the geometry term is added (see raytrace.rchit.slang's "
         "InstanceID() + GeometryIndex() shape):"
      << joinViolations(violations);

    constexpr uint32_t kOpRayQueryGetIntersectionGeometryIndexKHR = 6022;
    // alpha_test.slang's one candidate loop, which both queries run, and the committed-hit block of ray_queries.slang.
    constexpr std::size_t kMinGeometryIndexOpcodeCount = 2;

    const fs::path spv_path = spirvRoot() / "path_tracing" / "path_tracing.path_tracing_main.spv";
    if (!sourceExists(spv_path)) {
        GTEST_SKIP() << "missing " << spv_path.string() << " - shaders have not been compiled";
    }

    const auto counts = parse_spirv_opcode_counts(spv_path);
    ASSERT_TRUE(counts.has_value()) << "could not parse " << spv_path.string() << " as SPIR-V";

    const auto count_it = counts->find(kOpRayQueryGetIntersectionGeometryIndexKHR);
    const std::size_t actual_count = (count_it == counts->end()) ? 0 : count_it->second;
    EXPECT_GE(actual_count, kMinGeometryIndexOpcodeCount)
      << spv_path.string() << ": expected OpRayQueryGetIntersectionGeometryIndexKHR at least "
      << kMinGeometryIndexOpcodeCount << " times (one per RayQuery candidate/committed-hit site), found "
      << actual_count
      << " - ray_queries.slang may have regressed to a bare instance index, or the compiled .spv is "
         "stale (recompile with Build-SlangShaders.ps1)";
}

// One hit fetch, one lighting and one integrator, whether the RT pipeline, ray queries or OxidANT's BVH walk the scene.
TEST(BuildIntegrity, TracedModesShareOneHitFetchAndOneIntegrator)
{
    const fs::path slang_root = slangRoot();
    ASSERT_TRUE(sourceExists(slang_root)) << "missing " << slang_root.string();
    const auto read = [](const fs::path &path) {
        const auto text = readFileText(path);
        EXPECT_TRUE(text.has_value()) << "missing " << path.string();
        return text.value_or(std::string{});
    };
    const std::string traced_hit = read(slang_root / "common" / "traced_hit.slang");
    EXPECT_NE(traced_hit.find("TracedSurface traced_surface("), std::string::npos)
      << "traced_hit.slang no longer defines the one hit fetch, traced_surface()";
    const std::string alpha_test = read(slang_root / "common" / "alpha_test.slang");
    EXPECT_NE(
      alpha_test.find("void commit_unmasked_candidates(inout RayQuery<0> query, uint blends)"), std::string::npos)
      << "alpha_test.slang no longer owns the ray queries' one alpha candidate loop";

    for (const char *relative :
      { "raytracing/raytrace.rchit.slang", "raytracing/ray_traced_bvh.slang", "path_tracing/path_tracing.slang" }) {
        const std::string text = read(slang_root / relative);
        EXPECT_NE(text.find("import traced_hit;"), std::string::npos) << relative << " no longer imports traced_hit";
        EXPECT_NE(text.find("traced_surface("), std::string::npos)
          << relative << " no longer reads its hit through traced_surface()";
        // A second copy of the fetch is what this module replaced: rchit and the path tracer drifted apart twice.
        EXPECT_EQ(text.find("vertices->v["), std::string::npos) << relative << " reads hit vertices itself again";
        EXPECT_EQ(text.find("Proceed()"), std::string::npos) << relative << " runs a candidate loop of its own again";
    }

    // The pipeline's closest hit and the compute pass differ in who traces their shadow rays, not in the light.
    for (const char *relative : { "raytracing/raytrace.rchit.slang", "raytracing/ray_traced_bvh.slang" }) {
        const std::string text = read(slang_root / relative);
        EXPECT_NE(text.find("ray_traced_light(rays, sceneUBO, s, "), std::string::npos)
          << relative << " no longer lights its hit through ray_traced.slang";
        EXPECT_EQ(text.find("brdf_direct("), std::string::npos) << relative << " lights a hit itself again";
    }
    for (const char *relative : { "raytracing/raytrace.rgen.slang", "raytracing/ray_traced_bvh.slang" }) {
        EXPECT_NE(read(slang_root / relative).find("ray_traced_pixel(globalUBO, sceneUBO, "), std::string::npos)
          << relative << " no longer writes its pixel through ray_traced.slang";
    }

    const std::string path_tracing = read(slang_root / "path_tracing" / "path_tracing.slang");
    EXPECT_NE(path_tracing.find("import path_integrator;"), std::string::npos)
      << "path_tracing.slang no longer imports OxidANT's path_integrator.slang";
    EXPECT_NE(path_tracing.find(": ITracedScene"), std::string::npos)
      << "path_tracing.slang no longer gives the integrator an ITracedScene";
    EXPECT_NE(path_tracing.find("trace_path(scene, segment,"), std::string::npos)
      << "path_tracing.slang no longer walks its paths with the shared trace_path()";
    // The Sun's Ambient slider scales a bounce's sky, as the raster's ambient term; a fixed 0.35 once ignored it.
    EXPECT_NE(path_tracing.find("return sky * sceneUBO.dirLight.direction.w;"), std::string::npos)
      << "path_tracing.slang's bounce sky no longer follows the Ambient slider";
    EXPECT_EQ(path_tracing.find("BOUNCE_SKY_SCALE"), std::string::npos)
      << "path_tracing.slang scales its bounce sky by a fixed constant again";

    const std::string integrator = read(sharedSlangRoot() / "common" / "path_integrator.slang");
    EXPECT_NE(integrator.find("float3 trace_path<S : ITracedScene>("), std::string::npos)
      << "path_integrator.slang no longer defines the shared trace_path";
}

// InstanceIndex() is the TLAS instance index, not the stamped custom one; presence only, as counts move with inlining.
TEST(BuildIntegrity, TracedObjectIndexReadsTheInstanceCustomIndex)
{
    constexpr uint32_t kBuiltInInstanceId = 6;
    constexpr uint32_t kBuiltInInstanceCustomIndexKHR = 5327;
    constexpr uint32_t kOpRayQueryGetIntersectionInstanceCustomIndexKHR = 6019;
    constexpr uint32_t kOpRayQueryGetIntersectionInstanceIdKHR = 6020;

    for (const char *relative_spv :
      { "raytracing/raytrace.rchit.rchit_main.spv", "raytracing/raytrace.rahit.rahit_main.spv" }) {
        const fs::path spv_path = spirvRoot() / relative_spv;
        if (!sourceExists(spv_path)) {
            GTEST_SKIP() << "missing " << spv_path.string() << " - shaders have not been compiled";
        }

        const auto builtins = parse_spirv_builtin_decorations(spv_path);
        ASSERT_TRUE(builtins.has_value()) << "could not parse " << spv_path.string() << " as SPIR-V";

        EXPECT_TRUE(builtins->count(kBuiltInInstanceCustomIndexKHR) > 0)
          << spv_path.string()
          << ": expected BuiltIn InstanceCustomIndexKHR (5327) - InstanceID() may have regressed to "
             "InstanceIndex(), or the compiled .spv is stale (recompile with Build-SlangShaders.ps1)";
        EXPECT_EQ(builtins->count(kBuiltInInstanceId), 0U)
          << spv_path.string()
          << ": expected no BuiltIn InstanceId (6) - it reads the TLAS instance index, not the "
             "host-written instanceCustomIndex";
    }

    const fs::path path_tracing_spv = spirvRoot() / "path_tracing" / "path_tracing.path_tracing_main.spv";
    if (!sourceExists(path_tracing_spv)) {
        GTEST_SKIP() << "missing " << path_tracing_spv.string() << " - shaders have not been compiled";
    }

    const auto counts = parse_spirv_opcode_counts(path_tracing_spv);
    ASSERT_TRUE(counts.has_value()) << "could not parse " << path_tracing_spv.string() << " as SPIR-V";

    const auto custom_index_it = counts->find(kOpRayQueryGetIntersectionInstanceCustomIndexKHR);
    EXPECT_TRUE(custom_index_it != counts->end() && custom_index_it->second > 0)
      << path_tracing_spv.string()
      << ": expected OpRayQueryGetIntersectionInstanceCustomIndexKHR to be present - Candidate/Committed "
         "InstanceID() may have regressed to InstanceIndex(), or the compiled .spv is stale (recompile "
         "with Build-SlangShaders.ps1)";

    // A candidate reads both, as the instance tells a shared mesh's places apart; a hit needs the custom one alone.
    const std::size_t custom_index_count = custom_index_it == counts->end() ? 0 : custom_index_it->second;
    const auto instance_id_it = counts->find(kOpRayQueryGetIntersectionInstanceIdKHR);
    const std::size_t instance_id_count = (instance_id_it == counts->end()) ? 0 : instance_id_it->second;
    EXPECT_LT(instance_id_count, custom_index_count)
      << path_tracing_spv.string()
      << ": an object index reads OpRayQueryGetIntersectionInstanceIdKHR, the TLAS instance index, instead of "
         "the host-written instanceCustomIndex";
}

// The dispatch constants have no compiler link to [numthreads]; a mismatch under-covers the image every frame.
TEST(BuildIntegrity, TracingDispatchesMatchTheirShadersWorkgroupSize)
{
    ASSERT_FALSE(repoRoot().empty()) << "could not locate the repository root";
    for (const char *relative : { "path_tracing/path_tracing.slang", "raytracing/ray_traced_bvh.slang" }) {
        const fs::path path = slangRoot() / relative;
        const auto threads = parse_numthreads(path);
        ASSERT_TRUE(threads.has_value()) << "no [numthreads(...)] attribute found in " << path.string();
        EXPECT_EQ((*threads)[0], static_cast<int>(Kataglyphis::kPathTracingWorkgroupSizeX))
          << path.string() << "'s X does not match PathTracingDispatch.hpp's kPathTracingWorkgroupSizeX";
        EXPECT_EQ((*threads)[1], static_cast<int>(Kataglyphis::kPathTracingWorkgroupSizeY))
          << path.string() << "'s Y does not match PathTracingDispatch.hpp's kPathTracingWorkgroupSizeY";
        EXPECT_EQ((*threads)[2], 1) << path.string() << "'s Z is not 1";
    }
}

// The dispatch budget counts a hit's sun rays, which the shared kernel sends without a word to C++.
TEST(BuildIntegrity, RayTracedDispatchCountsTheSunRaysTheShaderSends)
{
    const fs::path path = sharedSlangRoot() / "common" / "sun_disk.slang";
    const auto text = readFileText(path);
    ASSERT_TRUE(text.has_value()) << "missing " << path.string();
    EXPECT_NE(text->find("static const uint SUN_RAYS = " + std::to_string(Kataglyphis::kRayTracedSunRays) + "u;"),
      std::string::npos)
      << "PathTracingDispatch.hpp's kRayTracedSunRays is no longer sun_disk.slang's SUN_RAYS";
}

// It counts the surfaces a camera ray lights behind glass as well.
TEST(BuildIntegrity, RayTracedDispatchCountsTheLayersTheShaderLights)
{
    const fs::path path = sharedSlangRoot() / "common" / "blend_chance.slang";
    const auto text = readFileText(path);
    ASSERT_TRUE(text.has_value()) << "missing " << path.string();
    EXPECT_NE(
      text->find("static const uint BLEND_LAYERS = " + std::to_string(Kataglyphis::kRayTracedBlendLayers) + "u;"),
      std::string::npos)
      << "PathTracingDispatch.hpp's kRayTracedBlendLayers is no longer blend_chance.slang's BLEND_LAYERS";
}

// These modules are for devices without either extension, whose drivers refuse a module that declares one.
TEST(BuildIntegrity, ComputeBvhShadersNeedNoRayTracingExtension)
{
    // SPIR-V numbers of RayQueryKHR, RayTracingKHR and RayTraversalPrimitiveCullingKHR.
    constexpr std::array<uint32_t, 3> kRayCapabilities{ 4472, 4479, 4478 };
    const auto declares_ray_capability = [&](const fs::path &spv) -> std::optional<bool> {
        const auto capabilities = parse_spirv_capabilities(spv);
        if (!capabilities) { return std::nullopt; }
        return std::any_of(kRayCapabilities.begin(), kRayCapabilities.end(), [&](uint32_t capability) {
            return capabilities->contains(capability);
        });
    };
    // Control: the ray-query module declares one, or the parser finds none anywhere.
    const fs::path hardware = spirvRoot() / "path_tracing" / "path_tracing.path_tracing_main.spv";
    if (!sourceExists(hardware)) {
        GTEST_SKIP() << "missing " << hardware.string() << " - shaders have not been compiled";
    }
    EXPECT_EQ(declares_ray_capability(hardware), std::optional<bool>(true));
    for (const char *relative :
      { "path_tracing/path_tracing_bvh.path_tracing_main.spv", "raytracing/ray_traced_bvh.ray_traced_bvh_main.spv" }) {
        EXPECT_EQ(declares_ray_capability(spirvRoot() / relative), std::optional<bool>(false)) << relative;
    }
}

// A larger group than the shader's would leave vertices at the file's pose, in the drawn and the traced mesh alike.
TEST(BuildIntegrity, PoseDispatchMatchesTheShaderWorkgroupSize)
{
    ASSERT_FALSE(repoRoot().empty()) << "could not locate the repository root";
    const fs::path pose_path = slangRoot() / "compute" / "pose_vertices.slang";
    const auto threads = parse_numthreads(pose_path);
    ASSERT_TRUE(threads.has_value()) << "no [numthreads(...)] attribute found in " << pose_path.string();
    EXPECT_EQ((*threads)[0], static_cast<int>(Kataglyphis::kPoseWorkgroupSize))
      << pose_path.string() << "'s X does not match PoseDispatch.hpp's kPoseWorkgroupSize";
    EXPECT_EQ((*threads)[1], 1) << pose_path.string() << " poses a line of vertices, so Y must be 1";
    EXPECT_EQ((*threads)[2], 1) << pose_path.string() << " poses a line of vertices, so Z must be 1";
}

// The culling passes' own: a larger one would leave draws untested and texels of the pyramid unwritten.
TEST(BuildIntegrity, CullingDispatchesMatchTheShadersWorkgroupSizes)
{
    ASSERT_FALSE(repoRoot().empty()) << "could not locate the repository root";
    using Kataglyphis::VulkanRendererInternals::kCullWorkgroupSize;
    using Kataglyphis::VulkanRendererInternals::kHiZWorkgroupEdge;
    const std::array<std::pair<const char *, std::array<int, 3>>, 2> passes = { {
      { "hi_z_build.slang", { static_cast<int>(kHiZWorkgroupEdge), static_cast<int>(kHiZWorkgroupEdge), 1 } },
      { "occlusion_cull.slang", { static_cast<int>(kCullWorkgroupSize), 1, 1 } },
    } };
    for (const auto &[file, expected] : passes) {
        const auto threads = parse_numthreads(slangRoot() / "culling" / file);
        ASSERT_TRUE(threads.has_value()) << "no [numthreads(...)] attribute found in " << file;
        EXPECT_EQ(*threads, expected) << file << " and CullUniforms.hpp name different workgroup sizes";
    }
}

// TMin and TMax assume a unit bounce direction (see docs/source/path-tracing.md's Bounce bullet).
TEST(BuildIntegrity, PathTracingBounceDirectionIsNormalized)
{
    const fs::path repo_root = repoRoot();
    ASSERT_FALSE(repo_root.empty()) << "could not locate the repository root";

    static const char *kFailureMessage =
      "the bounce direction must be renormalized after the hemisphere sample - the unnormalized "
      "sum (normal + a unit vector) has length in [0, 2], which corrupts ray.TMin's "
      "self-intersection epsilon, ray.TMax's visibility distance, and the miss branch's sky "
      "gradient, all of which are measured in units of rayDirection's length";

    // The shared estimator draws the bounce for both path tracers.
    const fs::path estimator_path = sharedSlangRoot() / "common" / "path_estimator.slang";
    const auto estimator = readFileText(estimator_path);
    ASSERT_TRUE(estimator.has_value()) << "missing " << estimator_path.string();
    EXPECT_NE(estimator->find("o.direction = normalize(direction);"), std::string::npos)
      << estimator_path.string() << " no longer normalizes the bounce direction. " << kFailureMessage;

    // The shared integrator walks the path for both renderers.
    const fs::path integrator_path = sharedSlangRoot() / "common" / "path_integrator.slang";
    const auto contentsOpt = readFileText(integrator_path);
    ASSERT_TRUE(contentsOpt.has_value()) << "missing " << integrator_path.string();
    const std::string &contents = *contentsOpt;
    EXPECT_NE(contents.find("ray.direction = next.direction;"), std::string::npos)
      << integrator_path.string() << " no longer takes the shared sample_bounce()'s direction. " << kFailureMessage;
    EXPECT_EQ(contents.find("ray.direction = newDirection;"), std::string::npos)
      << integrator_path.string() << " assigns a bounce direction of its own without normalizing it. "
      << kFailureMessage;
}

// The depth probe costs a view of the first hit, so only the clouds and the denoiser ask for it.
TEST(BuildIntegrity, PathTracedDepthIsProbedOnlyForTheCloudsAndTheDenoiser)
{
    const fs::path repo_root = repoRoot();
    const fs::path shader_path = repo_root / "Resources/ShadersSlang/path_tracing/path_tracing.slang";
    const auto shader = readFileText(shader_path);
    ASSERT_TRUE(shader.has_value()) << "could not open " << shader_path.string();
    // The depth probe rides the frame's first sample's closest-hit pass.
    EXPECT_NE(
      shader->find("bool depthWanted = (pc_ray.trace_cloud_depth != 0u || denoises) && pc_ray.first_sample == 0u;"),
      std::string::npos)
      << shader_path.string() << " probes the depth although nothing reads it, or in every sample chunk";
    EXPECT_NE(shader->find("probe.wanted = depthWanted;"), std::string::npos)
      << shader_path.string() << " no longer gates its depth probe on depthWanted";
    const std::size_t gate = shader->find("if (depthWanted && pc_ray.trace_cloud_depth != 0u)");
    const std::size_t write = shader->find("tracedDepth[pixel] = depth;");
    ASSERT_NE(write, std::string::npos) << shader_path.string() << " no longer writes the probed depth";
    ASSERT_NE(gate, std::string::npos) << shader_path.string()
                                       << " writes the cloud depth whether or not clouds are on";
    EXPECT_TRUE(gate < write && write - gate < 240U)
      << shader_path.string() << " does not guard its depth write with trace_cloud_depth";

    const fs::path renderer_path = repo_root / "Src/GraphicsEngineVulkan/renderer/VulkanRenderer.cpp";
    const auto renderer = readFileText(renderer_path);
    ASSERT_TRUE(renderer.has_value()) << "could not open " << renderer_path.string();
    EXPECT_NE(
      renderer->find("recordRaytracingOrPathTracing(commandBuffer, image_index, sceneSettings.clouds_enabled);"),
      std::string::npos)
      << renderer_path.string() << " no longer hands the frame's clouds_enabled to the path tracer";
}
