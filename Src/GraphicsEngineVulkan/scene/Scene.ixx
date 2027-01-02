module;
#include <algorithm>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "scene/ModelPicker.hpp"
#include "scene/SceneEdits.hpp"
#include "scene/TextureFit.hpp"
#include "scene/sky_box/SkyVisibility.hpp"

export module kataglyphis.vulkan.scene;

import kataglyphis.vulkan.obj_material;
import kataglyphis.vulkan.vertex;
import kataglyphis.vulkan.model;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.async_model_parse;
import kataglyphis.vulkan.gltf_loader;
import kataglyphis.vulkan.upload_queue;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.object_description;
import kataglyphis.vulkan.scene_config;

export namespace Kataglyphis {

/// What posing the scene changed since its last pose.
struct ScenePoseChange
{
    bool meshes = false;
    bool lights = false;
    /// A pose mirrored a mesh or turned it back, so its object description changed.
    bool windings = false;
};

/// What a parse has to know of the device its result goes to.
struct LoadTarget
{
    /// The block families it samples, in which a KTX2 may arrive.
    BlockSupport blocks{};
    /// A compute pass traces there, so a load brings what it walks.
    bool traceBvh = false;
    /// The vertex stage reads a shared mesh's places by address; without one each place is a copy.
    bool readsPlaces = true;
};
[[nodiscard]] LoadTarget loadTargetOf(const VulkanDevice &device);

/// How far Scene::prepareRestore is.
enum class RestoreState : std::uint8_t { Parsing, Ready, Failed };

/// A load that did not install its model: the model as it was asked for, and OxidANT's reason or the upload's.
struct ModelLoadFailure
{
    std::string modelPath;
    std::string error;
    /// A library pick or a drop, which keeps the scene; false for the startup load.
    bool replacesScene = false;
};

class Scene
{
  public:
    Scene();
    /// Every glTF this scene loads, from any path, parses with these.
    explicit Scene(GltfLoadOptions gltfLoadOptions);
    /// `startupModel`, absolute or below Resources/, is what beginModelLoadAsync() loads; empty for the configured one.
    Scene(GltfLoadOptions gltfLoadOptions, std::string startupModel);

    /// Every later load parses for this device; the renderer sets its own before the first.
    void setLoadTarget(const LoadTarget &target) { gltfLoadOptions = loadOptionsFor(target); }
    /// The block families alone, which a test takes from a device that has more.
    void setBlockSupport(const BlockSupport &blocks) { gltfLoadOptions.blocks = blocks; }

    /// Whether later loads store a mesh that several nodes use once; a test copies it instead, to compare the two.
    void setMeshSharing(bool share) { gltfLoadOptions.shareMeshes = share; }

    /// Whether every later load builds the meshes' levels of detail; the renderer sets it to the switch each frame.
    void setLevelChains(bool wanted) { gltfLoadOptions.levelChains = wanted; }

    void update_model_matrix(glm::mat4 model_matrix, uint32_t model_id);

    // The same `model_index >= model_list.size()` rule was spelled out by
    // hand in eleven places across three files: ten Scene.ixx accessors and
    // Scene.cpp's update_model_matrix, plus the mesh half repeated per-call
    // in MeshDrawRecorder.cpp's and CascadedShadowMap.cpp's per-mesh record
    // loops (four Scene calls per mesh, each re-deriving the same model and
    // mesh pointer). findModel()/findMesh() are the one definition; every
    // fallback value stays byte-identical to what it replaced - in
    // particular getMeshBounds()'s inverted box, which isVisible() treats as
    // visible, so a missing bound must never skip a draw.
    //
    // Public, not private: MeshDrawRecorder and CascadedShadowMap are
    // separate translation units and hoist their own Mesh* with these.
    [[nodiscard]] Model *findModel(uint32_t model_index) const
    { return model_index < model_list.size() ? model_list[static_cast<size_t>(model_index)].get() : nullptr; };
    /// findModel() chained through Model::getMesh(), which is already
    /// nullptr out of range - so the mesh half of the rule is one null
    /// test, not a second bounds check.
    [[nodiscard]] Mesh *findMesh(uint32_t model_index, uint32_t mesh_index) const
    {
        Model *model = findModel(model_index);
        return model != nullptr ? model->getMesh(static_cast<size_t>(mesh_index)) : nullptr;
    };

    std::vector<Texture> &getTextures(uint32_t model_index)
    {
        Model *model = findModel(model_index);
        if (model == nullptr) {
            static std::vector<Texture> empty;
            return empty;
        }
        return model->getTextures();
    };
    std::vector<vk::Sampler> &getTextureSampler(uint32_t model_index)
    {
        Model *model = findModel(model_index);
        if (model == nullptr) {
            static std::vector<vk::Sampler> empty;
            return empty;
        }
        return model->getTextureSamplers();
    };
    uint32_t getTextureCount(uint32_t model_index) const
    {
        Model *model = findModel(model_index);
        return model != nullptr ? model->getTextureCount() : 0;
    };
    uint32_t getModelCount() const { return static_cast<uint32_t>(model_list.size()); };
    glm::mat4 getModelMatrix(uint32_t model_index) const
    {
        Model *model = findModel(model_index);
        return model != nullptr ? model->getModel() : glm::mat4(1.0f);
    };
    /// The sky visibility of the scene's one model; null for an empty scene, or for several, which no grid covers.
    std::shared_ptr<SkyVisibilityBake> startSkyVisibilityBake()
    { return getModelCount() == 1 ? model_list.front()->startSkyVisibilityBake() : nullptr; }
    uint32_t getMeshCount(uint32_t model_index) const
    {
        Model *model = findModel(model_index);
        return model != nullptr ? model->getMeshCount() : 0;
    };
    // This ordering is the contract assignTextureOffsets and
    // planFlattenedTextureSlots are both indexed by; consumers must use this
    // accessor rather than re-deriving the per-model vector themselves.
    std::vector<uint32_t> getTextureCountPerModel() const
    {
        std::vector<uint32_t> counts;
        counts.reserve(model_list.size());
        for (uint32_t i = 0; i < static_cast<uint32_t>(model_list.size()); ++i) {
            counts.push_back(getTextureCount(i));
        }
        return counts;
    };
    std::vector<uint32_t> getMeshCountPerModel() const
    {
        std::vector<uint32_t> counts;
        counts.reserve(model_list.size());
        for (uint32_t i = 0; i < static_cast<uint32_t>(model_list.size()); ++i) { counts.push_back(getMeshCount(i)); }
        return counts;
    };
    /// How many of each model's meshes, its last ones, a clip moves; index-parallel with getMeshCountPerModel().
    std::vector<uint32_t> getPosedMeshCountPerModel() const
    {
        std::vector<uint32_t> counts;
        counts.reserve(model_list.size());
        for (const std::shared_ptr<Model> &model : model_list) { counts.push_back(model->getPosedMeshCount()); }
        return counts;
    };
    /// Model::getStillMeshRuns() of each model; index-parallel with getMeshCountPerModel().
    std::vector<std::vector<uint32_t>> getStillMeshRunsPerModel() const
    {
        std::vector<std::vector<uint32_t>> runs;
        runs.reserve(model_list.size());
        for (const std::shared_ptr<Model> &model : model_list) { runs.push_back(model->getStillMeshRuns()); }
        return runs;
    };
    vk::Buffer getVertexBuffer(uint32_t model_index, uint32_t mesh_index) const
    {
        Mesh *mesh = findMesh(model_index, mesh_index);
        return mesh != nullptr ? mesh->getVertexBuffer() : vk::Buffer{};
    };
    vk::Buffer getIndexBuffer(uint32_t model_index, uint32_t mesh_index) const
    {
        Mesh *mesh = findMesh(model_index, mesh_index);
        return mesh != nullptr ? mesh->getIndexBuffer() : vk::Buffer{};
    };
    uint32_t getIndexCount(uint32_t model_index, uint32_t mesh_index) const
    {
        Mesh *mesh = findMesh(model_index, mesh_index);
        return mesh != nullptr ? mesh->getIndexCount() : 0;
    };
    /// glTF material.doubleSided for a mesh, so the raster pass can disable
    /// back-face culling for it. Out-of-range defaults to single-sided.
    bool isMeshDoubleSided(uint32_t model_index, uint32_t mesh_index) const
    {
        Mesh *mesh = findMesh(model_index, mesh_index);
        return mesh != nullptr && mesh->isDoubleSided();
    };
    /// Object-space bounds of a mesh, for frustum culling. An invalid box is
    /// returned for an out-of-range index, which isVisible() treats as
    /// visible - a missing bound must never be a reason to skip a draw.
    const AABB &getMeshBounds(uint32_t model_index, uint32_t mesh_index) const
    {
        static const AABB unknown{ glm::vec3(1.0F), glm::vec3(-1.0F) };
        Mesh *mesh = findMesh(model_index, mesh_index);
        return mesh != nullptr ? mesh->getBounds() : unknown;
    };
    std::vector<ObjectDescription> getObjectDescriptions() const { return object_descriptions; };
    /// The scene's primary model (index 0) as its load named it, relative to
    /// Resources/ like the model library; empty while nothing has loaded. A
    /// failed replace keeps it, additional models leave it alone.
    [[nodiscard]] const std::string &getLoadedModelPath() const { return loadedModelPath; }
    /// The primary model's Sun, its glTF's first directional light; none for an OBJ or while nothing has loaded.
    [[nodiscard]] std::optional<PunctualLight> getLoadedModelSun() const
    {
        const Model *model = loadedModelPath.empty() ? nullptr : findModel(0);
        return model != nullptr ? model->getSun() : std::nullopt;
    }
    /// The primary model's cameras, credit and bounds; empty while nothing has loaded.
    [[nodiscard]] SceneMetadata getLoadedModelMetadata() const
    {
        const Model *model = loadedModelPath.empty() ? nullptr : findModel(0);
        return model != nullptr ? model->getMetadata() : SceneMetadata{};
    }
    /// The primary model's clips, which the editor lists; empty for a still model or while nothing has loaded.
    [[nodiscard]] std::span<const AnimationClip> getLoadedModelClips() const
    {
        const Model *model = loadedModelPath.empty() ? nullptr : findModel(0);
        const ModelRig *rig = model != nullptr ? model->getRig() : nullptr;
        return rig != nullptr ? std::span<const AnimationClip>(rig->getClips()) : std::span<const AnimationClip>{};
    }
    /// What an editor may change of the primary model; null while nothing has loaded.
    [[nodiscard]] std::shared_ptr<const EditableScene> getLoadedModelEditable() const
    {
        const Model *model = loadedModelPath.empty() ? nullptr : findModel(0);
        return model != nullptr ? model->getEditable() : nullptr;
    }
    /// Takes the editor's values into the primary model.
    EditChange edit(const SceneEdits &wanted)
    {
        Model *model = loadedModelPath.empty() ? nullptr : findModel(0);
        return model != nullptr ? model->edit(wanted) : EditChange{};
    }
    /// Picks what `ray` meets first in the primary model, or nothing.
    void pick(const PickRay &ray)
    {
        const Model *model = findModel(0);
        picked = model != nullptr ? model->pick(ray) : std::nullopt;
    }
    /// The picked part where the last pose has it; none after a load.
    [[nodiscard]] std::optional<PickedPart> pickedPart() const
    {
        const Model *model = picked.has_value() ? findModel(0) : nullptr;
        return model != nullptr ? model->locate(*picked) : std::nullopt;
    }
    /// From the picked mesh's vertices to the world; for a scene that has a pickedPart().
    [[nodiscard]] glm::mat4 pickedPlace() const
    {
        const Model *model = picked.has_value() ? findModel(0) : nullptr;
        return model != nullptr ? model->placeOf(*picked) : glm::mat4(1.0F);
    }
    /// Boxes, windings and lights by the one clock; the pose pass moves the vertices, the device needs new windings.
    ScenePoseChange pose(const AnimationClock &clock);
    std::vector<std::shared_ptr<Model>> const &get_model_list() const { return model_list; };

    /// Every model's punctual lights placed by its matrix, packed for the punctual-light buffer.
    [[nodiscard]] std::vector<glm::vec4> packPunctualLights() const
    {
        std::vector<PlacedPunctualLights> placed;
        placed.reserve(model_list.size());
        for (const std::shared_ptr<Model> &model : model_list) {
            if (model != nullptr) { placed.push_back({ model->getPunctualLights(), model->getModel() }); }
        }
        return Kataglyphis::packPunctualLights(placed);
    }

    /// Every load uploads through `queue` while it lives, the renderer's, instead of waiting for its fills.
    void setUploadQueue(std::weak_ptr<UploadQueue> queue) { uploadQueue = std::move(queue); }

    void loadModel(const std::shared_ptr<VulkanDevice> &device, vk::CommandPool commandPool);

    /// Starts parsing the startup model on a worker thread and returns
    /// immediately. The scene has NO model until pollModelLoad() reports one.
    ///
    /// The parse is ~2800 ms of the ~2815 ms load (measured on the bundled
    /// 27 MB model), and the window froze for all of it.
    void beginModelLoadAsync();

    /// Parses `modelPath` (absolute or relative to Resources/) on the worker; pollModelLoad() replaces the whole scene
    /// with it, or keeps it on a failure. The editor's library pick and a drop both load this way. While a parse runs
    /// it waits, the newest replacing an older one, and supersedes that parse when it ends.
    void beginModelReplaceAsync(std::string modelPath);

    /// The replace a running parse holds back; empty when none waits.
    [[nodiscard]] const std::optional<std::string> &queuedModelReplace() const { return queuedReplacePath; }

    /// True between beginModelLoadAsync() and the model being installed, and from releaseDevice() to its return.
    [[nodiscard]] bool isModelLoadPending() const;

    /// True while the pending load waits only for pollModelLoad() to upload what the worker parsed.
    [[nodiscard]] bool isModelParsed() const;

    /// The model the pending load installs: the queued replace, else the one parsing; empty while none is pending.
    [[nodiscard]] std::string_view pendingModelLoadPath() const;

    /// The last load that failed since the previous call; the scene it would have replaced stays.
    [[nodiscard]] std::optional<ModelLoadFailure> takeModelLoadFailure() { return std::exchange(loadFailure, {}); }

    /// Finishes a completed async load: uploads on THIS thread (the one that
    /// owns the device) and adds the model. Returns true on the frame the
    /// model becomes available, so the caller can rebuild whatever depends on
    /// scene contents. Cheap to call every frame. A replace drains nothing: the
    /// models it replaced wait in takeReplacedModels() for the frames in flight.
    bool pollModelLoad(const std::shared_ptr<VulkanDevice> &device, vk::CommandPool commandPool);

    /// Parses every model's file again for another device, while the scene draws on; call until Ready.
    [[nodiscard]] RestoreState prepareRestore(const LoadTarget &target) { return parseAgain(loadOptionsFor(target)); }
    /// The file prepareRestore could not read again, and why.
    [[nodiscard]] const ModelLoadFailure &restoreFailure() const { return restoreError; }
    void cancelRestore();
    /// Frees all that the scene holds on its device and remembers where each model stood, for pollRestore.
    void releaseDevice();
    /// Puts those models on `device` once their files are parsed, and is true on that call; no load has landed then.
    bool pollRestore(const std::shared_ptr<VulkanDevice> &device, vk::CommandPool commandPool);

    /// Loads an ADDITIONAL model, leaving existing ones in place, and returns
    /// its model index (the value the raster paths push as objectIndex) or
    /// std::nullopt if loading failed.
    ///
    /// loadModel() deliberately loads exactly one model from SceneConfig and
    /// beginModelReplaceAsync() replaces the scene, so until now nothing could
    /// produce a scene with two models - which meant the per-draw objectIndex
    /// could not be exercised even though the shaders index with it.
    std::optional<uint32_t> loadAdditionalModel(const std::shared_ptr<VulkanDevice> &device,
      vk::CommandPool commandPool,
      const std::string &modelPath,
      const glm::mat4 &modelMatrix);

    /// Appends model to the scene and returns the index it landed at, or
    /// std::nullopt for the null-model guard (a failed load upstream) - the
    /// caller no longer has to re-derive "which model did I just add".
    std::optional<uint32_t> add_model(const std::shared_ptr<Model> &model);

    /// The models a finished replace took out of the scene; the caller frees them once no frame in flight draws them.
    [[nodiscard]] std::vector<std::shared_ptr<Model>> takeReplacedModels() { return std::exchange(replacedModels, {}); }

    void cleanUp();
    ~Scene();

  private:
    GltfLoadOptions gltfLoadOptions{};
    std::string startupModelPath{};
    AsyncModelParse pendingModelParse;
    bool modelLoadPending{ false };
    bool pendingLoadReplacesScene{ false };
    std::optional<std::string> queuedReplacePath{};
    std::string pendingModelPath{};
    std::string loadedModelPath{};
    std::optional<PickedMesh> picked{};
    std::optional<ModelLoadFailure> loadFailure{};
    std::vector<ObjectDescription> object_descriptions;
    std::vector<std::shared_ptr<Model>> model_list;
    std::vector<std::shared_ptr<Model>> replacedModels;
    std::weak_ptr<UploadQueue> uploadQueue;

    // One model on its way to another device: its file, parsed on a worker, and what only the scene knows of it.
    struct RestoredModel
    {
        std::string path{};
        glm::mat4 matrix{ 1.0F };
        std::shared_ptr<SkyVisibilityBake> skyVisibility{};
        std::unique_ptr<AsyncModelParse> parse{};
    };
    std::vector<RestoredModel> restore;
    GltfLoadOptions restoreOptions{};
    bool restorePending{ false };
    ModelLoadFailure restoreError{};

    [[nodiscard]] GltfLoadOptions loadOptionsFor(const LoadTarget &target) const;
    [[nodiscard]] RestoreState parseAgain(const GltfLoadOptions &options);
    void startModelParse(std::string modelPath, bool replacesScene);
};
}// namespace Kataglyphis
