module;
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "scene/ModelEmitters.hpp"
#include "scene/ModelPicker.hpp"
#include "scene/SceneEdits.hpp"
#include "scene/sky_box/SkyVisibility.hpp"

export module kataglyphis.vulkan.model;

import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.obj_material;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.upload_queue;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.vertex;
// Re-exported: placeTraceMeshes returns TracePlacements.
export import kataglyphis.vulkan.trace_meshes;
// Re-exported: ModelRig and what its pose changed are the rig accessors' types.
export import kataglyphis.vulkan.model_rig;
export import kataglyphis.vulkan.punctual_light;
// Re-exported: SceneMetadata is getMetadata()'s return type.
export import kataglyphis.vulkan.scene_framing;
// Re-exported: GltfSamplerDesc appears in addTexture()'s parameter type, so
// consumers that import this module can pass one without a second import.
export import kataglyphis.vulkan.sampler_builder;

export namespace Kataglyphis {

/// What an editor's values changed since the last ones.
struct EditChange
{
    bool materials = false;
    bool lights = false;
};

class Model
{
  public:
    Model();
    Model(const std::shared_ptr<VulkanDevice> &device);

    void cleanUp();

    /// `firstVertex` is the vertex of the caller's array that `indices` count from (Mesh's constructor); with a `batch`
    /// the mesh's buffers are written once the batch is finished. `levels` are its levels of detail, fine to coarse.
    void add_new_mesh(const std::shared_ptr<VulkanDevice> &vulkan_device,
      vk::CommandPool command_pool,
      std::span<const Vertex> vertices,
      std::span<const unsigned int> indices,
      std::span<const unsigned int> materialIndex,
      std::span<const ObjMaterial> materials,
      bool double_sided = false,
      bool alpha_blended = false,
      unsigned int firstVertex = 0,
      UploadBatch *batch = nullptr,
      std::span<const MeshLevel> levels = {});

    /// The materials every mesh reads by the file's numbers, written once `batch` is finished; before the first mesh.
    void setMaterials(std::span<const ObjMaterial> newMaterials, UploadBatch &batch);
    /// The places of the meshes drawn more than once, written once `batch` is finished; before the first mesh that views
    /// them, and only once.
    void setInstances(std::vector<glm::mat4> places, UploadBatch &batch);
    /// Draws the mesh added last at `count` of the places from `first` on.
    void placeLastMesh(std::size_t first, std::size_t count);
    /// How many still meshes in a row share their places, front to back: each run is one acceleration structure.
    [[nodiscard]] std::vector<uint32_t> getStillMeshRuns() const;

    uint32_t getTextureCount() const { return static_cast<uint32_t>(modelTextures.size()); };
    std::vector<Texture> &getTextures() { return modelTextures; }
    std::vector<vk::Sampler> &getTextureSamplers() { return modelTextureSamplers; }
    uint32_t getMeshCount() const { return static_cast<uint32_t>(meshes.size()); };
    // Cannot be const: meshes is std::vector<Mesh>, so a const overload of
    // operator[] returns const Mesh&, and &meshes[index] would not convert
    // to the non-const Mesh* this returns. Unlike the unique_ptr<T>::get()
    // /shared_ptr<T>::get()-backed accessors elsewhere, constness here would
    // propagate to the pointee because meshes stores Mesh by value, not
    // behind a smart pointer.
    Mesh *getMesh(size_t index) { return index < meshes.size() ? &meshes[index] : nullptr; };
    glm::mat4 getModel() const { return model; };

    void set_model(glm::mat4 new_model);

    /// The document's KHR_lights_punctual lights in model space; `model` places them like the meshes.
    const std::vector<PunctualLight> &getPunctualLights() const { return punctualLights; }
    void setPunctualLights(std::vector<PunctualLight> lights)
    {
        fileLights = std::move(lights);
        showLights();
    }
    /// The file's clips and the vertices they pose; none for a file without a clip.
    void setRig(std::unique_ptr<ModelRig> newRig) { rig = std::move(newRig); }
    [[nodiscard]] const ModelRig *getRig() const { return rig.get(); }
    /// How many of the meshes, its last ones, a clip moves.
    [[nodiscard]] uint32_t getPosedMeshCount() const
    { return rig != nullptr ? static_cast<uint32_t>(rig->getParts().size()) : 0; }
    /// Brings the lights and the posed meshes' boxes and windings to `clock`; the pose pass brings the vertices.
    PoseChange pose(const AnimationClock &clock);
    /// What a compute pass traces of the model; none on a device whose hardware does, nor without a triangle.
    void setTraceMeshes(std::unique_ptr<TraceMeshes> newMeshes) { traceMeshes = std::move(newMeshes); }
    [[nodiscard]] bool hasTraceMeshes() const { return traceMeshes != nullptr; }
    /// TraceMeshes::place at the model's pose; call only after `imageIndex`'s fence.
    [[nodiscard]] std::vector<TracePlacement> placeTraceMeshes(uint32_t imageIndex)
    {
        if (traceMeshes == nullptr) { return {}; }
        return traceMeshes->place(imageIndex, rig != nullptr ? &rig->getAnimator() : nullptr);
    }
    /// The document's first directional light, which the editor adopts as its Sun; none for an OBJ.
    const std::optional<PunctualLight> &getSun() const { return sun; }
    void setSun(const std::optional<PunctualLight> &newSun) { sun = newSun; }
    /// The file's cameras, credit and bounds, which frame the camera when the model becomes the scene's.
    const SceneMetadata &getMetadata() const { return metadata; }
    void setMetadata(SceneMetadata newMetadata) { metadata = std::move(newMetadata); }
    void setPicker(std::shared_ptr<const ModelPicker> newPicker) { picker = std::move(newPicker); }
    void setEditable(std::shared_ptr<const EditableScene> newEditable) { editable = std::move(newEditable); }
    /// What an editor may change of the model; null without a parse.
    [[nodiscard]] const std::shared_ptr<const EditableScene> &getEditable() const { return editable; }
    /// Takes the editor's values in place of the file's, at any pose; recordMaterialEdits brings them to the device.
    EditChange edit(const SceneEdits &wanted);
    [[nodiscard]] bool hasMaterialEdits() const { return !editedMaterials.empty(); }
    /// Overwrites the materials edited since materialEditsSubmitted, which the caller keeps from their readers.
    void recordMaterialEdits(vk::CommandBuffer commandBuffer) const;
    void materialEditsSubmitted() { editedMaterials.clear(); }
    void setEmitters(std::shared_ptr<const ModelEmitters> newEmitters) { emitters = std::move(newEmitters); }
    /// What the path tracer draws the glowing triangles by; null for a model without one.
    [[nodiscard]] const std::shared_ptr<const ModelEmitters> &getEmitters() const { return emitters; }
    /// What `ray` meets first in the model as it stands and is posed; none without a parse.
    [[nodiscard]] std::optional<PickedMesh> pick(const PickRay &ray) const
    { return picker != nullptr ? picker->pick(ray, model, poseForPicks()) : std::nullopt; }
    [[nodiscard]] std::optional<PickedPart> locate(const PickedMesh &picked) const
    { return picker != nullptr ? picker->locate(picked, model, poseForPicks()) : std::nullopt; }
    /// From the picked mesh's vertices to the world.
    [[nodiscard]] glm::mat4 placeOf(const PickedMesh &picked) const
    { return picker != nullptr ? model * picker->placeOf(picked) : model; }
    void setSkyOccluders(std::shared_ptr<const SkyOccluders> occluders) { skyOccluders = std::move(occluders); }
    /// The bake of how much sky each place in the model sees, which the first call starts; null without a parse.
    std::shared_ptr<SkyVisibilityBake> startSkyVisibilityBake()
    {
        if (skyOccluders != nullptr) {
            // The bake holds what it needs of them, and frees it at its end.
            skyVisibilityBake = std::make_shared<SkyVisibilityBake>(*std::exchange(skyOccluders, nullptr));
        }
        return skyVisibilityBake;
    }
    /// The bake if one was started, which outlives the model's device.
    [[nodiscard]] const std::shared_ptr<SkyVisibilityBake> &startedSkyVisibilityBake() const
    { return skyVisibilityBake; }
    /// Takes over the bake of the same file's model on another device, instead of baking the same grid again.
    void adoptSkyVisibilityBake(std::shared_ptr<SkyVisibilityBake> bake)
    {
        bake->handOverAgain();
        skyVisibilityBake = std::move(bake);
        skyOccluders.reset();
    }
    /// The file it was loaded from, as the load named it; empty for a model made by hand.
    void setSourcePath(std::string path) { sourcePath = std::move(path); }
    [[nodiscard]] const std::string &getSourcePath() const { return sourcePath; }
    /// cleanUp waits for this before it frees what the upload still writes.
    void setUploadTicket(UploadTicket ticket) { uploadTicket = std::move(ticket); }
    void addTexture(Texture &&newTexture, GltfSamplerDesc samplerDesc = {});
    /// One set of textures per mesh, once every texture and mesh is in; nothing where the shaders index an array.
    void createDrawTextureSets();

    ~Model();

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };

    /// The file's lights at their pose, with what an editor changed of them.
    void showLights();
    void addSampler(const Texture &newTexture, const GltfSamplerDesc &samplerDesc);
    [[nodiscard]] const kataglyphis::oxidant::gltf::SceneAnimator *poseForPicks() const
    { return rig != nullptr ? &rig->getAnimator().bridged() : nullptr; }

    // A Model holds one or more meshes: one per glTF primitive / OBJ group.
    // Mesh is move-only (noexcept move), so vector storage is fine.
    std::vector<Mesh> meshes;
    // As the device has them, less the edited ones on their way.
    std::vector<ObjMaterial> drawnMaterials;
    std::vector<std::size_t> editedMaterials;
    VulkanBuffer materialsBuffer;
    vk::DeviceAddress materialsStart = 0;
    // Viewed by the meshes placed at them, on both sides.
    std::vector<glm::mat4> instances;
    VulkanBuffer instanceRows;
    vk::DeviceAddress instanceRowsStart = 0;
    glm::mat4 model{};
    std::string sourcePath;
    std::vector<PunctualLight> fileLights;
    std::vector<PunctualLight> punctualLights;
    std::shared_ptr<const EditableScene> editable;
    SceneEdits edits;
    std::optional<PunctualLight> sun;
    SceneMetadata metadata;
    std::shared_ptr<const ModelPicker> picker;
    std::shared_ptr<const ModelEmitters> emitters;
    std::shared_ptr<const SkyOccluders> skyOccluders;
    std::shared_ptr<SkyVisibilityBake> skyVisibilityBake;
    std::unique_ptr<ModelRig> rig;
    std::unique_ptr<TraceMeshes> traceMeshes;
    UploadTicket uploadTicket;

    std::vector<Texture> modelTextures;
    std::vector<vk::Sampler> modelTextureSamplers;
    // Set i is mesh i's; see createDrawTextureSets.
    DescriptorSetGroup drawTextureSets;

    // Backing storage for the samplers this Model actually created (and
    // therefore owns and must destroy). Distinct from modelTextureSamplers,
    // which stays index-parallel with modelTextures and may repeat a handle
    // when two textures share a mip level AND sampler description.
    std::vector<SamplerKey> ownedSamplerKeys;
    std::vector<vk::Sampler> ownedSamplers;
};
}// namespace Kataglyphis
