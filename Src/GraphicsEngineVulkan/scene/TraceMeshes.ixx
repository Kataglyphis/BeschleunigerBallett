module;

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan.hpp>

#include "scene/animation/BridgeTypes.hpp"

export module kataglyphis.vulkan.trace_meshes;

import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.model_animator;
import kataglyphis.vulkan.texture;

export namespace Kataglyphis {

/// OxidANT's hierarchies over a parsed model's still meshes and its moving ones, shared by every upload of the parse.
class ParsedTraceMeshes
{
  public:
    /// Takes them out of the parse, so they outlive its arrays; empty unless the parse was asked for them.
    explicit ParsedTraceMeshes(kataglyphis::oxidant::gltf::GltfModel &parsed);
    ~ParsedTraceMeshes();
    ParsedTraceMeshes(const ParsedTraceMeshes &) = delete;
    ParsedTraceMeshes &operator=(const ParsedTraceMeshes &) = delete;

    /// What TraceMeshes::upload stages, for the ring that holds it.
    [[nodiscard]] std::size_t uploadBytes() const;

  private:
    friend class TraceMeshes;
    struct Held;
    std::unique_ptr<Held> held;
};

/// One hierarchy as an instance places it: its box in the model's space and where its arrays lie on the device.
struct TracePlacement
{
    glm::vec3 min{ 0.0F };
    glm::vec3 max{ 0.0F };
    vk::DeviceAddress nodes = 0;
    vk::DeviceAddress triangles = 0;
    /// The model's mesh that the triangles' range 0 is.
    std::uint32_t firstMesh = 0;

    /// False for arrays that never reached the device, whose nodes a ray would walk without an end.
    [[nodiscard]] bool traceable() const { return nodes != 0 && triangles != 0; }
};

/// One uploaded model as bvh_rays.slang walks it: the still meshes once, and per swapchain image those a clip moves.
class TraceMeshes
{
  public:
    /// Records the still meshes' upload into `batch`; null for a parse without a triangle to trace.
    [[nodiscard]] static std::unique_ptr<TraceMeshes>
      upload(const std::shared_ptr<VulkanDevice> &device, const ParsedTraceMeshes &parsed, UploadBatch &batch);
    static constexpr std::size_t kUploads = 2;

    ~TraceMeshes();
    TraceMeshes(const TraceMeshes &) = delete;
    TraceMeshes &operator=(const TraceMeshes &) = delete;

    /// The model's pose changed; the next place() brings the moving meshes to it, so raster frames pay nothing.
    void poseChanged() { poseStale = true; }
    /// What the frame drawing `imageIndex` traces; call only after that image's fence. `animator` may be null.
    [[nodiscard]] std::vector<TracePlacement> place(std::uint32_t imageIndex, const ModelAnimator *animator);

  private:
    struct Moving;
    /// One image's copy of the moving meshes, mapped.
    struct FrameCopy
    {
        VulkanBuffer nodes;
        VulkanBuffer triangles;
        TracePlacement placement;
        /// The pose it holds; 0 is none.
        std::uint64_t pose = 0;
    };

    explicit TraceMeshes(std::shared_ptr<VulkanDevice> device);// DEVICE_SINK_OK: moved into member
    [[nodiscard]] vk::DeviceAddress
      writeMapped(VulkanBuffer &target, const char *name, std::span<const std::uint8_t> bytes);

    std::shared_ptr<VulkanDevice> device;
    VulkanBuffer stillNodes;
    VulkanBuffer stillTriangles;
    /// Not traceable when no mesh stands still.
    TracePlacement still;
    /// Null when no clip moves a mesh.
    std::unique_ptr<Moving> moving;
    std::vector<FrameCopy> frames;
    std::uint64_t pose = 1;
    bool poseStale = false;
};

}// namespace Kataglyphis
