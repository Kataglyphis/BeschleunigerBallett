module;
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "renderer/FrameRetireQueue.hpp"
#include "renderer/accelerationStructures/BlasParts.hpp"

export module kataglyphis.vulkan.as_manager;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.mesh;
import kataglyphis.vulkan.model;
import kataglyphis.vulkan.buffer;

export namespace Kataglyphis::VulkanRendererInternals {
struct BottomLevelAccelerationStructure
{
    vk::AccelerationStructureKHR vulkanAS;
    VulkanBuffer vulkanBuffer;
    // Only for the meshes a clip moves, whose BLAS each traced pose updates in place.
    VulkanBuffer updateScratchBuffer;
};

struct TopLevelAccelerationStructure
{
    vk::AccelerationStructureKHR vulkanAS;
    VulkanBuffer vulkanBuffer;
    // Kept for an update, which rewrites the instances in place and needs its own scratch.
    VulkanBuffer instanceBuffer;
    VulkanBuffer updateScratchBuffer;
};

struct BuildAccelerationStructure
{
    vk::AccelerationStructureBuildGeometryInfoKHR build_info;
    vk::AccelerationStructureBuildSizesInfoKHR size_info;
    const vk::AccelerationStructureBuildRangeInfoKHR *range_info;
    BottomLevelAccelerationStructure single_blas;
};

struct BlasInput
{
    std::vector<vk::AccelerationStructureGeometryKHR> as_geometry;
    std::vector<vk::AccelerationStructureBuildRangeInfoKHR> as_build_offset_info;
};

class ASManager
{
  public:
    /// Structures a rebuild replaced; the caller releases them once no frame in flight traces them.
    class Retired
    {
      public:
        void add(vk::AccelerationStructureKHR handle, VulkanBuffer &&buffer)
        {
            if (handle) { handles.push_back(handle); }
            addBuffer(std::move(buffer));
        }
        void addBuffer(VulkanBuffer &&buffer)
        {
            if (buffer.getBuffer()) { buffers.push_back(std::move(buffer)); }
        }
        [[nodiscard]] bool empty() const { return handles.empty() && buffers.empty(); }
        void release(vk::Device device)
        {
            for (vk::AccelerationStructureKHR handle : handles) { device.destroyAccelerationStructureKHR(handle); }
            handles.clear();
            buffers.clear();
        }

      private:
        std::vector<vk::AccelerationStructureKHR> handles;
        std::vector<VulkanBuffer> buffers;
    };

    ASManager();

    vk::AccelerationStructureKHR &getTLAS() { return tlas.vulkanAS; };
    [[nodiscard]] bool hasTLAS() const { return static_cast<bool>(tlas.vulkanAS); }

    // Keeps the leading models' BLAS and builds the rest and the TLAS in one submit the CPU does not wait for.
    void createASForScene(const std::shared_ptr<VulkanDevice> &device,
      vk::CommandPool commandPool,
      Kataglyphis::Scene *scene);

    // Builds the TLAS again in a submit of its own, without a wait, as createASForScene does.
    void
      createTLAS(const std::shared_ptr<VulkanDevice> &device, vk::CommandPool commandPool, Kataglyphis::Scene *scene);

    // Frees what finished builds held and compacts the BLAS whose build is done, in a submit of its own; once a frame.
    void collect(Kataglyphis::Scene *scene);

    // True when the TLAS holds the scene's models with their current BLAS, so new transforms are an update, not a build.
    [[nodiscard]] bool canUpdateTLAS(const Kataglyphis::Scene *scene) const;
    // Records the instances' new transforms and an in-place TLAS update into a frame's command buffer; false, recording
    // nothing, when canUpdateTLAS is not.
    bool recordTLASUpdate(vk::CommandBuffer commandBuffer, Kataglyphis::Scene *scene);
    // Updates the posed meshes' BLAS, then the TLAS around them, in place; false when canUpdateTLAS is not.
    bool recordPoseUpdate(vk::CommandBuffer commandBuffer, Kataglyphis::Scene *scene);

    // The TLAS instance that is each mesh's first place, by the mesh's flat index; empty when canUpdateTLAS is not.
    [[nodiscard]] std::vector<uint32_t> firstInstances(const Kataglyphis::Scene *scene) const;

    // What the builds since the last call replaced, for the caller to release once no frame in flight reads it.
    [[nodiscard]] Retired takeRetired() { return std::exchange(retired, {}); }

    // Test instrumentation: a transform change must update the TLAS, not build it again.
    [[nodiscard]] std::uint64_t getTlasBuildCount() const { return tlasBuildCount; }
    [[nodiscard]] std::uint64_t getTlasUpdateCount() const { return tlasUpdateCount; }
    // The places the last TLAS build held; a mesh of many is one BLAS that many of them name.
    [[nodiscard]] std::size_t getTlasInstanceCount() const { return tlasInstanceCount; }
    // Every BLAS a pose updated in place, so a test sees that raster frames update none and that still parts never are.
    [[nodiscard]] std::uint64_t getBlasUpdateCount() const { return blasUpdateCount; }
    // Test seam, called only by the renderer's: drops the TLAS the way a failed createTLAS leaves it.
    void simulateMissingTlasForTesting()
    {
        if (vulkanDevice) { releaseTLAS(); }
    }

    // Every BLAS built so far, compaction copies not counted; the incremental-append golden reads it.
    [[nodiscard]] std::uint64_t getBlasBuildCount() const { return blasBuildCount; }
    [[nodiscard]] std::vector<vk::AccelerationStructureKHR> getBlasHandles() const;
    // Test instrumentation: the build submits, the BLAS compactions they led to, and the builds still holding scratch.
    [[nodiscard]] std::uint64_t getBuildSubmitCount() const { return buildSubmits; }
    [[nodiscard]] std::uint64_t getBlasCompactionCount() const { return blasCompactionCount; }
    [[nodiscard]] std::size_t buildsInFlight() const { return buildRetireQueue.size(); }
    // Every write of the TLAS's instances, for a move or a compaction, so a test sees that a pose causes none.
    [[nodiscard]] std::uint64_t getInstanceRewriteCount() const { return instanceRewrites; }
    // Every time the CPU waited for a build; only the teardown of an unfinished one does.
    [[nodiscard]] std::uint64_t hostWaitCount() const { return hostWaits; }
    // True while a submitted build or compaction has not reached the timeline, read without a wait.
    [[nodiscard]] bool buildsUnfinished() const;
    // Test seam: every later submit waits until `semaphore` reaches `value`; a null semaphore lifts the gate.
    void gateSubmitsForTesting(vk::Semaphore semaphore, std::uint64_t value)
    {
        testGate = semaphore;
        testGateValue = value;
    }

    void cleanUp();

    ~ASManager();

  private:
    // One submit's commands and what they read that nothing else keeps alive until the GPU is done.
    struct BuildBatch
    {
        vk::CommandBuffer commands;
        std::vector<VulkanBuffer> transient;
        // The geometry the BLAS builds read: a replace may retire a model behind frames submitted before this build.
        std::vector<std::shared_ptr<Model>> models;
        // The compacted sizes of the still BLAS this batch builds, readable once its submit is done.
        vk::QueryPool compactionSizes;
        std::vector<std::size_t> compactionSlots;
        std::vector<vk::AccelerationStructureKHR> compactionHandles;
    };
    struct PendingCompaction
    {
        std::uint64_t built = 0;
        vk::QueryPool sizes;
        // Ascending places in `blas`, one per handle.
        std::vector<std::size_t> slots;
        std::vector<vk::AccelerationStructureKHR> handles;
    };

    std::shared_ptr<VulkanDevice> vulkanDevice{ nullptr };
    vk::CommandPool buildPool;
    // Signalled by every build submit, so the CPU sees which are done without waiting.
    vk::Semaphore buildTimeline;
    std::uint64_t lastBuildValue = 0;
    // Keyed by timeline value: a build's scratch, staging and command buffer, and the BLAS a compaction replaced.
    FrameRetireQueue buildRetireQueue;
    std::deque<PendingCompaction> pendingCompactions;
    std::uint64_t buildSubmits = 0;
    std::uint64_t blasCompactionCount = 0;
    std::uint64_t instanceRewrites = 0;
    std::uint64_t hostWaits = 0;
    vk::Semaphore testGate;
    std::uint64_t testGateValue = 0;

    std::vector<BottomLevelAccelerationStructure> blas;
    // blas[i] holds blasParts[i]'s meshes of blasModels[i]; a model gone from its index invalidates it and later parts.
    std::vector<BlasPart> blasParts;
    std::vector<std::weak_ptr<Model>> blasModels;
    std::uint64_t blasBuildCount = 0;
    std::uint64_t blasUpdateCount = 0;
    TopLevelAccelerationStructure tlas;
    // The models and BLAS the TLAS's instances name; a BLAS stands once, however many instances name it.
    std::vector<std::weak_ptr<Model>> tlasModels;
    std::vector<vk::AccelerationStructureKHR> tlasBlas;
    std::size_t tlasInstanceCount = 0;
    std::uint64_t tlasBuildCount = 0;
    std::uint64_t tlasUpdateCount = 0;
    // Replaced BLAS and TLAS, kept until takeRetired; cleanUp releases them on an idle device.
    Retired retired;

    // Each of the scene's parts' first mesh, by its flat index.
    [[nodiscard]] std::vector<uint32_t> partMeshBases(const Kataglyphis::Scene &scene) const;
    // One instance per place of each BLAS's meshes: its transform and its first mesh's flat index.
    [[nodiscard]] std::vector<vk::AccelerationStructureInstanceKHR> tlasInstances(const VulkanDevice &device,
      const Kataglyphis::Scene &scene,
      const std::vector<uint32_t> &partMeshBases) const;
    void releaseTLAS();
    // Records the instances' current transforms and BLAS addresses and an in-place TLAS update; canUpdateTLAS holds.
    void recordInstanceUpdate(vk::CommandBuffer commandBuffer, Kataglyphis::Scene *scene);
    // Records the in-place TLAS update alone, over the instances as they are; the caller's barrier goes before it.
    void recordTLASRefit(vk::CommandBuffer commandBuffer);

    // Records a BLAS per part of the models from blasModels.size() on, and the still ones' compacted-size query.
    bool createBLAS(const std::shared_ptr<VulkanDevice> &device, BuildBatch &batch, Kataglyphis::Scene *scene);
    // Records the TLAS build into `batch`; false, keeping the previous TLAS, when the scene cannot be built.
    bool createTLAS(const std::shared_ptr<VulkanDevice> &device, BuildBatch &batch, Kataglyphis::Scene *scene);

    // Retires the BLAS of every model from `firstModel` on.
    void destroyBLASFrom(std::size_t firstModel);

    // Copies the BLAS `pending` queried compacted and points the TLAS at the copies, once their sizes are readable.
    void compactBLAS(Kataglyphis::Scene *scene, PendingCompaction &&pending);

    [[nodiscard]] bool ensureBuildTimeline();
    [[nodiscard]] bool beginBatch(BuildBatch &batch) const;
    // Frees a batch nothing was submitted from.
    void discardBatch(BuildBatch &batch) const;
    // Submits without a wait, holding the batch until its timeline value is reached; 0, leaving it, on a failure.
    [[nodiscard]] std::uint64_t submitBatch(BuildBatch &batch);
    [[nodiscard]] std::uint64_t completedBuildValue() const;
    // The one host wait for the build timeline, so hostWaitCount sees every wait.
    void waitForBuild(std::uint64_t value);

    static void createSingleBlas(const std::shared_ptr<VulkanDevice> &device,
      vk::CommandBuffer command_buffer,
      BuildAccelerationStructure &build_as_structure,
      vk::DeviceAddress scratch_device_or_host_address,
      std::size_t index);

    static void createAccelerationStructureInfosBLAS(const std::shared_ptr<VulkanDevice> &device,
      bool posed,
      BuildAccelerationStructure &build_as_structure,
      BlasInput &blas_input,
      vk::DeviceSize &current_scratch_size,
      vk::DeviceSize &current_size);

    // The geometry of one part's meshes, which a build and every later update must describe alike.
    [[nodiscard]] static BlasInput
      blasInputOf(const std::shared_ptr<VulkanDevice> &device, Model &model, const BlasPart &part);

    static void objectToVkGeometryKHR(const std::shared_ptr<VulkanDevice> &device,
      Kataglyphis::Mesh *mesh,
      vk::AccelerationStructureGeometryKHR &acceleration_structure_geometry,
      vk::AccelerationStructureBuildRangeInfoKHR &acceleration_structure_build_range_info);
};
}// namespace Kataglyphis::VulkanRendererInternals
