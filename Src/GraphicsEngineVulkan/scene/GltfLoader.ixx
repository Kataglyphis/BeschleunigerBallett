module;

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <vulkan/vulkan.hpp>

#include <glm/glm.hpp>

#include "scene/ModelEmitters.hpp"
#include "scene/ModelPicker.hpp"
#include "scene/SceneEdits.hpp"
#include "scene/TextureFit.hpp"
#include "scene/sky_box/SkyVisibility.hpp"

export module kataglyphis.vulkan.gltf_loader;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.model;
import kataglyphis.vulkan.obj_material;
import kataglyphis.vulkan.vertex;
// Re-exported: getRig() returns a ParsedRig.
export import kataglyphis.vulkan.model_rig;
import kataglyphis.vulkan.trace_meshes;
// Re-exported: setUploadQueue takes an UploadQueue.
export import kataglyphis.vulkan.upload_queue;
// Re-exported: MeshRange appears in getMeshRanges()'s return type, so consumers
// (and the parse tests) that import this module see it without a second import.
export import kataglyphis.vulkan.mesh_range;
// Re-exported: GltfSamplerDesc appears in getTextureSamplerDescs()'s return
// type, for the same reason.
export import kataglyphis.vulkan.sampler_builder;

export namespace Kataglyphis {

/// What a load asks of OxidANT's loader beyond the file.
struct GltfLoadOptions
{
    /// MikkTSpace tangents instead of Lengyel's where the file has none.
    bool mikktspaceTangents = false;
    /// The block families the device samples: a KTX2 arrives as their blocks, transcoded once, else as RGBA8.
    BlockSupport blocks{};
    /// Also builds what a compute pass traces, for a device without ray tracing.
    bool traceBvh = false;
    /// Stores a still mesh that several nodes, or EXT_mesh_gpu_instancing, use once with its places; false copies it.
    bool shareMeshes = true;
    /// Also builds the levels of detail of each mesh that stands still, which takes seconds for a million triangles.
    bool levelChains = false;
};

/// One texture slot as parseCpu leaves it: a mip chain, level 0 first and packed back to back, of RGBA8 texels halving
/// down to 1x1 or of a KTX2's blocks with its own levels. OxidANT's chains view the bridge's arrays; a format only stb
/// reads (PSD, PIC) arrives as the file's bytes in `encoded`, which parseCpu decodes into `decoded`'s chain, and keeps
/// `levelCount` 0 when they do not decode.
struct ParsedTexture
{
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t levelCount = 0;
    ChainFormat format = ChainFormat::Rgba8;
    std::span<const unsigned char> data;
    std::span<const unsigned char> encoded;
    std::shared_ptr<const std::vector<unsigned char>> decoded;
};

/// `KATAGLYPHIS_MIKKTSPACE_TANGENTS` set and not empty means MikkTSpace; App::run reads it once, no loader does.
GltfLoadOptions gltfLoadOptionsFromEnvironment();

/// The credit a library row shows before a load, through OxidANT: a glTF's `asset.copyright`, else the
/// `ATTRIBUTION.txt` beside the model; empty for none.
std::string modelCredit(const std::filesystem::path &file);

/// OxidANT's status-bar line while the model at `modelPath` parses: `Loading <file stem>`, then `parsing`.
std::string loadParsingText(const std::filesystem::path &modelPath);
/// The same line for the parsed model's last stage: `Loading <file stem>`, then `uploading`.
std::string loadUploadingText(const std::filesystem::path &modelPath);

/// OxidANT's error notice for a load of `modelPath` that failed with `error`: `Could not load <file stem>: <error>`.
std::string loadFailedText(const std::filesystem::path &modelPath, std::string_view error);

/// All that a parse leaves, in one piece: handed over or dropped as a whole, so no field can be left behind.
struct ParsedGltf
{
    // OxidANT's result, which the views below point into; untyped, as no module interface may include a bridge header.
    std::shared_ptr<const void> bridge;

    std::span<const Vertex> vertices;
    IndexView indices;
    std::vector<ObjMaterial> materials;
    // Per-face (per-triangle) material id.
    IndexView materialIndex;
    // One decoded texture per slot (see getTextures).
    std::vector<ParsedTexture> textures;
    // Index-parallel with textures; see getTextureSamplerDescs.
    std::vector<GltfSamplerDesc> textureSamplerDescs;
    // Index-parallel with textures; see getTextureSrgbFlags.
    std::vector<unsigned char> textureSrgb;
    // One slice per glTF primitive; see MeshRange / getMeshRanges.
    std::vector<MeshRange> meshRanges;
    // The ranges' levels of detail and the arrays they slice; empty unless GltfLoadOptions::levelChains asked for them.
    MeshLevelArrays levels;
    std::vector<glm::mat4> instances;
    std::vector<PunctualLight> punctualLights;
    std::optional<PunctualLight> sun;
    SceneMetadata metadata;
    std::shared_ptr<const ParsedRig> rig;
    std::shared_ptr<const SkyOccluders> skyOccluders;
    std::shared_ptr<const ParsedTraceMeshes> traceMeshes;
    std::shared_ptr<const ModelPicker> picker;
    std::shared_ptr<const EditableScene> editable;
    // Null for a file in which nothing glows.
    std::shared_ptr<const ModelEmitters> emitters;
    std::thread::id textureDecodeThread;
};

/// Loads `.gltf`, `.glb` and `.obj` geometry into flat CPU-side arrays that plug
/// into `Model`/`Mesh` and the `AsyncModelParse` worker. Touches no Vulkan - that
/// is the point, the parse is the expensive part worth moving off the render
/// thread. The parse is OxidANT's Rust readers over the cxx bridge, the WebGPU
/// renderer's own; the bridge picks one by the file's extension.
class GltfLoader : private ParsedGltf
{
  public:
    /// Device-owning: `loadModel` can upload. `parseCpu` alone needs no device,
    /// so the default constructor stays available for the CPU-only path.
    GltfLoader(std::shared_ptr<VulkanDevice> device, vk::CommandPool command_pool);// DEVICE_SINK_OK: moved into member
    /// Defined in the unit: a defaulted one here would ask every caller for the definition of vk::CommandPool.
    GltfLoader();
    /// Uploads through `queue` from here on: no fill waits, and each Model waits for its fills only at release.
    /// Null, the default, waits for every fill on the graphics queue. The queue must outlive the uploads.
    void setUploadQueue(UploadQueue *queue) { upload_queue = queue; }
    GltfLoader(const GltfLoader &) = default;
    GltfLoader &operator=(const GltfLoader &) = default;
    /// A move is adoptParsed: the moved-from loader reads as unparsed, not as views into the parse it gave away.
    GltfLoader(GltfLoader &&other) noexcept;
    GltfLoader &operator=(GltfLoader &&other) noexcept;
    ~GltfLoader() = default;

    /// Parses `modelFile` then builds the Vulkan-side Model from it - i.e.
    /// parseCpu + uploadParsed. Returns nullptr on a device-free loader or a
    /// failed parse.
    std::shared_ptr<Model> loadModel(const std::string &modelFile, const GltfLoadOptions &options = {});

    /// Builds the Vulkan-side Model from the LAST parseCpu result - the GPU half,
    /// separated so a device-free worker can parse and a device-owning loader
    /// upload (the async split). Must run on the thread owning the device;
    /// returns nullptr on a device-free loader or before a successful parse.
    std::shared_ptr<Model> uploadParsed();

    /// Moves another loader's parse results in, so a device-owning loader can
    /// upload what a device-free worker produced without copying the arrays.
    /// Copying a loader shares its parse instead: the arrays are read-only.
    void adoptParsed(GltfLoader &&other);

    /// Parses the document into vertices/indices/materials/materialIndex with
    /// OxidANT's Rust loader. Returns false on a missing or malformed file,
    /// leaving the instance empty.
    bool parseCpu(const std::string &modelFile, const GltfLoadOptions &options = {});

    /// Why the last parseCpu failed, OxidANT's reason; empty after a parse that succeeded.
    const std::string &getParseError() const { return parseError; }

    /// The bridge's own arrays, valid while this loader holds the parse; nothing copies them before the upload.
    std::span<const Vertex> getVertices() const { return vertices; }
    std::span<const unsigned int> getIndices() const { return indices.span(); }
    const std::vector<ObjMaterial> &getMaterials() const { return materials; }
    std::span<const unsigned int> getMaterialIndices() const { return materialIndex.span(); }
    /// One entry per *distinct* texture slot, decoded by OxidANT or, for a format only stb reads, by parseCpu;
    /// materials sharing an image share a slot, indexed by that material's textureID. uploadParsed uploads each with
    /// Texture::createFromLevels and decodes nothing; a test can assert the CPU extraction without a device.
    const std::vector<ParsedTexture> &getTextures() const { return textures; }

    /// The glTF sampler (wrap modes + filters) each entry of getTextures()
    /// was authored with, index-parallel with it. Two textures sharing one
    /// image but sampling it differently get distinct slots (see parseCpu's
    /// dedup key), so this stays index-parallel rather than needing its own
    /// lookup.
    const std::vector<GltfSamplerDesc> &getTextureSamplerDescs() const { return textureSamplerDescs; }

    /// Colour space each entry of getTextures() was authored in,
    /// index-parallel with it: 1 for sRGB (base colour, emissive), 0 for
    /// linear (normal maps). `unsigned char`, not `std::vector<bool>` - the
    /// proxy reference is a trap in a parallel-array getter. An image used as
    /// both base colour and normal map gets two slots, one per colour space,
    /// since a slot can only carry one image format.
    const std::vector<unsigned char> &getTextureSrgbFlags() const { return textureSrgb; }

    // One entry per glTF primitive (see the shared kataglyphis.vulkan.mesh_range
    // module): its slice of the flat vertices/indices/materialIndex arrays.
    // uploadParsed builds one Mesh per range, so a multi-primitive glTF becomes a
    // multi-mesh Model (backlog #10) while parseCpu still produces the flat arrays
    // the tests assert on.
    const std::vector<MeshRange> &getMeshRanges() const { return meshRanges; }
    /// What MeshRange::firstLevel counts in.
    const MeshLevelArrays &getMeshLevels() const { return levels; }

    /// The places MeshRange::firstInstance counts in, in the model's space; a mesh's mirrored ones come last.
    const std::vector<glm::mat4> &getInstances() const { return instances; }

    /// The KHR_lights_punctual lights of every visited node, posed by its world transform, without the Sun.
    const std::vector<PunctualLight> &getPunctualLights() const { return punctualLights; }

    /// The first directional light, with a unit direction: the editor adopts it as its Sun instead of shading it.
    const std::optional<PunctualLight> &getSun() const { return sun; }

    /// The file's cameras, its credit and the vertices' world-space box.
    const SceneMetadata &getMetadata() const { return metadata; }

    /// The file's clips and what they move; null for a file without a clip.
    const ParsedRig *getRig() const { return rig.get(); }

    /// What hides the sky from places in the model; null before a parse.
    const std::shared_ptr<const SkyOccluders> &getSkyOccluders() const { return skyOccluders; }
    const std::shared_ptr<const ModelPicker> &getPicker() const { return picker; }
    /// What an editor may change of the model; null before a parse.
    const std::shared_ptr<const EditableScene> &getEditable() const { return editable; }
    /// What the path tracer draws the model's glowing triangles by; null without one, and before a parse.
    const std::shared_ptr<const ModelEmitters> &getEmitters() const { return emitters; }

    /// The thread whose parseCpu decoded the textures, so a test sees the device thread decodes none.
    std::thread::id getTextureDecodeThread() const { return textureDecodeThread; }

    /// How many submits the last uploadParsed spent on its textures and mesh buffers: one per fill of the staging ring.
    std::size_t getUploadSubmits() const { return uploadSubmits; }

  private:
    void clearParsed();

    /// Decodes each slot OxidANT left to stb into a full RGBA8 chain, on the parsing thread.
    void decodeStbTextures();

    /// Fills the arrays from OxidANT's `load_gltf_flat` (GltfLoaderRust.cpp).
    bool parseWithRust(const std::string &modelFile, const GltfLoadOptions &options);

    std::shared_ptr<VulkanDevice> device;
    vk::CommandPool command_pool;
    UploadQueue *upload_queue = nullptr;

    std::size_t uploadSubmits = 0;
    std::string parseError;
};

}// namespace Kataglyphis
