module;

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "scene/animation/RigTypes.hpp"

export module kataglyphis.vulkan.model_rig;

// Re-exported: ParsedRig holds the clips and the animator.
export import kataglyphis.vulkan.animation_clock;
export import kataglyphis.vulkan.model_animator;
import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis {

/// One mesh a clip moves, and where its vertices, morph deltas and matrices start among its model's.
struct RigPart
{
    /// Of the model's meshes, whose last ones the parts are, in this order.
    std::uint32_t mesh = 0;
    std::uint32_t firstVertex = 0;
    /// Target `t` moves vertex `v` by the delta at `firstDelta + t * vertex count + v`.
    std::uint32_t firstDelta = 0;
    /// The matrix of a vertex no joint moves; joint `j`'s is the one `1 + j` after it.
    std::uint32_t firstMatrix = 0;
};

/// What a file's clips move, as its parse left it; the arrays view the bridge's, which the loader keeps alive.
struct ParsedRig
{
    ModelAnimator animator;
    std::vector<AnimationClip> clips;
    std::vector<RigPart> parts;
    std::span<const RigVertex> vertices;
    std::span<const RigDelta> deltas;
};

/// One uploaded model's clips: its animator, and on the device the unposed vertices and deltas the pose pass reads.
class ModelRig
{
  public:
    /// Records the uploads into `batch`; null when the device has no buffer addresses, which leaves the file's pose.
    [[nodiscard]] static std::unique_ptr<ModelRig>
      upload(const std::shared_ptr<VulkanDevice> &device, const ParsedRig &parsed, UploadBatch &batch);

    /// What `upload` stages, for the ring that holds it.
    [[nodiscard]] static std::size_t uploadBytes(const ParsedRig &parsed);
    static constexpr std::size_t kUploads = 2;

    ModelRig(const ModelRig &) = delete;
    ModelRig &operator=(const ModelRig &) = delete;
    ~ModelRig();
    void cleanUp();

    /// Poses the model by `clock`; getMeshPoses() and the animator hold the result.
    PoseChange pose(const AnimationClock &clock);

    [[nodiscard]] const ModelAnimator &getAnimator() const { return animator; }
    [[nodiscard]] const std::vector<AnimationClip> &getClips() const { return clips; }
    [[nodiscard]] const std::vector<RigPart> &getParts() const { return parts; }
    /// Index-parallel with getParts(); empty before the first pose.
    [[nodiscard]] const std::vector<MeshPose> &getMeshPoses() const { return poses; }

    /// Where `part`'s vertices and deltas start on the device.
    [[nodiscard]] vk::DeviceAddress vertexAddress(const RigPart &part) const;
    [[nodiscard]] vk::DeviceAddress deltaAddress(const RigPart &part) const;
    /// Where the pose pass leaves `part`'s positions of the pose before, three floats a vertex.
    [[nodiscard]] vk::DeviceAddress lastPositionAddress(const RigPart &part) const;
    [[nodiscard]] vk::Buffer lastPositionBuffer() const { return lastPositions.getBuffer(); }
    [[nodiscard]] static vk::DeviceSize lastPositionOffset(const RigPart &part)
    { return part.firstVertex * kLastPositionStride; }
    static constexpr vk::DeviceSize kLastPositionStride = 3 * sizeof(float);

  private:
    explicit ModelRig(const ParsedRig &parsed);

    ModelAnimator animator;
    std::vector<AnimationClip> clips;
    std::vector<RigPart> parts;
    std::vector<MeshPose> poses;
    VulkanBuffer vertices;
    VulkanBuffer deltas;
    VulkanBuffer lastPositions;
    vk::DeviceAddress verticesStart = 0;
    vk::DeviceAddress deltasStart = 0;
    vk::DeviceAddress lastPositionsStart = 0;
};

}// namespace Kataglyphis
