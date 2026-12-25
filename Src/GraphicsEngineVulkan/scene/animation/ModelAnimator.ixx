module;

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "ObjectDescription.hpp"
#include "scene/animation/BridgeTypes.hpp"
#include "scene/animation/RigTypes.hpp"

export module kataglyphis.vulkan.model_animator;

// Re-exported: a pose returns boxes and lights.
export import kataglyphis.vulkan.frustum;
export import kataglyphis.vulkan.punctual_light;

export namespace Kataglyphis {

/// The bridge's light as the engine's, for a parse and a pose alike.
[[nodiscard]] PunctualLight toPunctualLight(const kataglyphis::oxidant::gltf::GltfLight &source);

/// One mesh at a pose.
struct MeshPose
{
    AABB bounds;
    /// How the pose winds its front faces against its indices.
    MeshWinding winding = MeshWinding::Kept;
    /// Its run of the pose's morph weights.
    std::uint32_t firstWeight = 0;
    std::uint32_t weightCount = 0;
};

/// What a pose changed since the one before it.
struct PoseChange
{
    bool meshes = false;
    bool lights = false;
};

/// OxidANT's animator over the bridge: where one model's clips put its meshes and lights.
class ModelAnimator
{
  public:
    /// Starts at the file's pose, on its own copy of `parsed`, which every upload of that parse shares.
    explicit ModelAnimator(const kataglyphis::oxidant::gltf::SceneAnimator &parsed);
    ModelAnimator(const ModelAnimator &other);
    ModelAnimator &operator=(const ModelAnimator &other);
    ModelAnimator(ModelAnimator &&) noexcept;
    ModelAnimator &operator=(ModelAnimator &&) noexcept;
    ~ModelAnimator();

    /// Poses the model `timeS` seconds into `clip`; past the last clip, as the file has it.
    PoseChange pose(std::size_t clip, float timeS);

    /// How many matrices every pose has, and the most morph weights one can have.
    [[nodiscard]] std::size_t matrixCount() const;
    [[nodiscard]] std::size_t weightCapacity() const;

    /// Writes the pose's matrices; false, with `matrices` untouched, before the first pose or when it is too short.
    [[nodiscard]] bool writeMatrices(std::span<PoseMatrix> matrices) const;
    /// Writes the pose's morph weights, mesh by mesh; false, with `weights` untouched, when it is too short.
    [[nodiscard]] bool writeWeights(std::span<PoseWeight> weights) const;
    /// Moves the triangles a compute pass traces to the pose; nothing before the first one.
    void movePosed(kataglyphis::oxidant::gltf::TraceMesh &mesh) const;

    /// Every moved mesh at the pose, in the order the file's parse lists them; empty before the first pose.
    [[nodiscard]] std::vector<MeshPose> meshPoses() const;
    /// Every punctual light but the Sun at the pose, in the parse's order.
    [[nodiscard]] std::vector<PunctualLight> lights() const;

    /// The bridge's own, at the last pose, for the calls that take one.
    [[nodiscard]] const kataglyphis::oxidant::gltf::SceneAnimator &bridged() const;

  private:
    struct Animator;
    std::unique_ptr<Animator> animator;
};

}// namespace Kataglyphis
