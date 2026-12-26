module;

#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "renderer/CullUniforms.hpp"
#include "renderer/FrameRetireQueue.hpp"
#include "renderer/LevelOfDetail.hpp"
#include "renderer/pushConstants/PushConstantRasterizer.hpp"

export module kataglyphis.vulkan.occlusion_culler;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.descriptor_set_group;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.hi_z_pyramid;
import kataglyphis.vulkan.mesh_draw_recorder;
import kataglyphis.vulkan.scene;

export namespace Kataglyphis::VulkanRendererInternals {

/// What a raster pass draws a scene's meshes with: one they push constants to, and its twin for indirect calls.
struct CulledPass
{
    vk::PipelineLayout layout;
    vk::ShaderStageFlags pushConstantStages;
    vk::Pipeline direct;
    vk::Pipeline indirect;
};

/// Draws a scene without what nearer surfaces hide. A raster pass draws firstList(), hands its depth to cullAgainst,
/// and draws the list that returns over it. BLEND meshes and those a clip moves stay with the CPU.
class OcclusionCuller
{
  public:
    OcclusionCuller();

    OcclusionCuller(const OcclusionCuller &) = delete;
    OcclusionCuller &operator=(const OcclusionCuller &) = delete;

    void init(const std::shared_ptr<VulkanDevice> &in_device, uint32_t swapchainImages);
    // The pyramid at the new extent if there is one; a new image count, which needs an idle device, remakes the rest.
    void recreateFrameResources(const RetireSink &retire, vk::Extent2D depthExtent, uint32_t swapchainImages);
    void shaderHotReload();

    /// False on a device that cannot draw what a shader wrote, or whose depth is too coarse for the pyramid's margin.
    [[nodiscard]] bool supported() const { return isSupported; }

    /// Brings the draws to `scene` and the pyramid to `depthExtent`. Returns what that replaced, or null, which the
    /// caller keeps until the frames in flight are done. `sceneChanges` goes up with every change of its meshes.
    [[nodiscard]] std::shared_ptr<void> prepare(Scene &scene, vk::Extent2D depthExtent, std::uint64_t sceneChanges);
    [[nodiscard]] std::shared_ptr<void> release();
    /// The scene's meshes were replaced, so equal handles no longer mean equal meshes.
    void sceneChanged() { planStale = true; }

    /// Something for the GPU to draw, since the last prepare().
    [[nodiscard]] bool active() const { return draws && !draws->records.empty() && pyramid.depthExtent().width > 0; }

    /// Before the passes, outside rendering: lists what the last frame showed. No `frustum` culls by none, and no `lod`
    /// draws every mesh whole; the passes get the same. False when
    /// nothing was recorded and the passes must draw without the culler. The image's last frame must be done.
    [[nodiscard]] bool beginFrame(vk::CommandBuffer commandBuffer,
      uint32_t imageIndex,
      Scene &scene,
      const glm::mat4 &viewProjection,
      const std::optional<FrustumPlanes> &frustum,
      const std::optional<LodView> &lod);

    /// What the next pass draws first: Early, or All after another pass of this frame, which has drawn just that.
    [[nodiscard]] DrawList firstList() const { return passCulled ? DrawList::All : DrawList::Early; }

    /// Between a pass's two halves, outside rendering: the list of the second one, from the depth the first one left,
    /// which is an attachment before and after. Two passes at most cull in a frame, by one sample and then by several.
    [[nodiscard]] DrawList cullAgainst(vk::CommandBuffer commandBuffer,
      vk::Image depth,
      vk::ImageView depthView,
      vk::ImageAspectFlags depthAspect,
      vk::SampleCountFlagBits samples = vk::SampleCountFlagBits::e1);

    /// Inside rendering, the pass's sets bound. The CPU's own meshes go with firstList(), in the scene's order, and
    /// only they count as drawn here: the GPU's are in readCounts(). `withGlass` draws the glass among them.
    MeshDrawStats recordDraws(vk::CommandBuffer commandBuffer,
      DrawList list,
      const CulledPass &pass,
      Scene &scene,
      const std::optional<FrustumPlanes> &frustum,
      const std::optional<LodView> &lod,
      PushConstantRasterizer &pushConstant,
      bool withGlass) const;

    /// The last recording reached the queue, or never will: only then has the GPU what it filled.
    void frameSubmitted();
    void frameDropped();

    /// The counts of the image's last frame, which must be done; none before it culled anything.
    [[nodiscard]] std::optional<CullCounts> readCounts(uint32_t imageIndex) const;
    /// A shot's counts are not the screen's.
    void forgetCounts(uint32_t imageIndex);

    [[nodiscard]] vk::DeviceSize targetBytes() const;

    /// Test instrumentation: what the GPU was told to draw, kDrawLists of drawCount() records, and the pyramid.
    [[nodiscard]] vk::Buffer drawArguments() const { return draws ? draws->arguments.getBuffer() : vk::Buffer{}; }
    [[nodiscard]] uint32_t drawCount() const { return draws ? static_cast<uint32_t>(draws->records.size()) : 0; }
    [[nodiscard]] uint32_t callCount() const { return draws ? draws->runs : 0; }
    [[nodiscard]] const HiZPyramid &depthPyramid() const { return pyramid; }

    void cleanUp();

    ~OcclusionCuller();

  private:
    /// One mesh of the scene, in its order; what differs from the last frame's makes new draws.
    struct SceneMesh
    {
        uint32_t model = 0;
        uint32_t mesh = 0;
        MeshCulling culling;
        bool gpuDriven = false;
        /// Glass, which a pass that draws it later leaves out.
        bool glass = false;
        /// How often it is drawn, and how many of these places turn its winding over, the last ones.
        uint32_t places = 1;
        uint32_t mirrored = 0;
        /// Its places' rows on the device; 0 for a mesh drawn once.
        vk::DeviceAddress placeRows = 0;
        /// With its levels of detail, as its buffers hold them.
        uint32_t vertexCount = 0;
        uint32_t indexCount = 0;
        vk::Buffer vertices;
        vk::Buffer indices;
    };
    /// One call: an indirect one over `count` records, or the CPU's draws of the mesh `first`.
    struct Step
    {
        bool gpuDriven = false;
        MeshCulling culling;
        uint32_t first = 0;
        uint32_t count = 0;
        uint32_t run = 0;
    };
    /// Which of its mesh's places a record draws, and where that mesh's indices start in the merged buffer.
    struct RecordSource
    {
        uint32_t place = 0;
        uint32_t firstIndex = 0;
    };
    /// One scene's draws. The geometry is every GPU-driven mesh's, copied, as one call has one vertex buffer.
    struct SceneDraws
    {
        std::vector<SceneMesh> meshes;
        std::vector<Step> steps;
        uint32_t runs = 0;
        /// Their object index is the mesh's place in `meshes`.
        std::vector<CulledDraw> records;
        std::vector<RecordSource> sources;
        /// Goes up when a moved model, or another level of detail, changed a record.
        std::uint64_t revision = 0;

        VulkanBuffer vertices;
        VulkanBuffer indices;
        vk::DeviceSize geometryBytes = 0;
        VulkanBuffer shown;
        VulkanBuffer arguments;
        VulkanBuffer counts;
        VulkanBuffer tally;
        /// The records for each swapchain image, and the revision it has.
        std::vector<VulkanBuffer> recordBuffers;
        std::vector<std::uint64_t> recordRevisions;
        /// The free device memory these draws wait for while the CPU draws the scene; 0 when they have it.
        vk::DeviceSize roomNeeded = 0;
        /// Whether a submitted frame copied the geometry and cleared what was shown.
        bool filled = false;
    };

    std::shared_ptr<VulkanDevice> device{ nullptr };
    bool isSupported{ false };
    bool planStale{ false };
    /// prepare()'s `sceneChanges` when it last looked at the scene.
    std::uint64_t plannedChanges{ 0 };

    HiZPyramid pyramid;
    std::unique_ptr<SceneDraws> draws;

    /// For each swapchain image: its set, its view and its counts for the CPU.
    DescriptorSetGroup descriptors;
    std::vector<VulkanBuffer> frames;
    std::vector<VulkanBuffer> readbacks;
    std::vector<bool> countsWritten;

    /// Between beginFrame and the submit.
    uint32_t frameImage{ 0 };
    bool passCulled{ false };
    bool fillRecorded{ false };
    bool countsRecorded{ false };

    vk::PipelineLayout earlyLayout{};
    vk::Pipeline earlyPipeline{};
    vk::PipelineLayout lateLayout{};
    vk::Pipeline latePipeline{};
    vk::PipelineLayout restLayout{};
    vk::Pipeline restPipeline{};

    [[nodiscard]] uint32_t imageCount() const { return static_cast<uint32_t>(frames.size()); }
    void createFrameResources(uint32_t swapchainImages);
    void createPipelines();
    void destroyPipelines();
    [[nodiscard]] static std::vector<SceneMesh> meshesOf(Scene &scene);
    /// For geometry that is in memory a second time.
    [[nodiscard]] vk::DeviceSize freeGeometryMemory() const;
    /// The merged buffers, or false and `made.roomNeeded` where the device has no memory for them now.
    [[nodiscard]] bool createGeometry(SceneDraws &made, vk::DeviceSize vertexBytes, vk::DeviceSize indexBytes) const;
    [[nodiscard]] std::unique_ptr<SceneDraws> planDraws(std::vector<SceneMesh> &&meshes) const;
    void createRecordBuffers(SceneDraws &made) const;
    void updateRecords(Scene &scene, const std::optional<LodView> &lod) const;
    void writeSet(uint32_t imageIndex);
    void recordFill(vk::CommandBuffer commandBuffer) const;
    void recordDispatch(vk::CommandBuffer commandBuffer, vk::Pipeline pipeline, vk::PipelineLayout layout) const;
    void recordIndirectCall(vk::CommandBuffer commandBuffer, DrawList list, const Step &step) const;
};

}// namespace Kataglyphis::VulkanRendererInternals
