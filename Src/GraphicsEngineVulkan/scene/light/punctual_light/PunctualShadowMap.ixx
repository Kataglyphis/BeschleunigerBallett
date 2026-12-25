module;
#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <span>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.punctual_shadow_map;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.texture;
import kataglyphis.vulkan.scene;
import kataglyphis.vulkan.frustum;
import kataglyphis.vulkan.buffer;
import kataglyphis.vulkan.descriptor_set_group;
// Re-exported: setSlots takes the slots assignPunctualShadowSlots returns.
export import kataglyphis.vulkan.punctual_light;

export namespace Kataglyphis {

/// Texels per side of each cube face; fixed, as a light's cube costs six of the sun's cascade passes.
inline constexpr uint32_t PUNCTUAL_SHADOW_RESOLUTION = 512;

/// Bytes between two lights' face matrices in the per-image buffer: six mat4 padded to any dynamic-offset alignment.
inline constexpr vk::DeviceSize PUNCTUAL_SHADOW_SLOT_STRIDE = 512;

/// Whether a caster's world box reaches the sphere a light's cube covers; boxes of unknown extent always do.
bool castsIntoPunctualShadow(const AABB &casterBounds, const glm::vec3 &lightPosition, float farPlane);

/// The world bounds of every mesh of `scene`, placed by its model; inverted when the scene has none.
AABB sceneWorldBounds(Scene &scene);

/// The same of every model as its file gives it, so that a clip leaves it alone.
AABB sceneRestBounds(const Scene &scene);

/// Depth cube maps for the first point and spot lights: one multiview pass per light renders all six faces.
class PunctualShadowMaps
{
  public:
    /// Cube arrays setSlots replaced, held until no frame in flight samples them.
    class Retired
    {
      public:
        void add(std::shared_ptr<Texture> image, std::vector<vk::ImageView> &&views)
        {
            images.push_back(std::move(image));
            imageViews.insert(imageViews.end(), views.begin(), views.end());
            views.clear();
        }
        [[nodiscard]] bool empty() const { return images.empty(); }
        void release(vk::Device logical)
        {
            // The views go before the image they look at (VUID-vkDestroyImage-image-01000).
            for (vk::ImageView view : imageViews) { logical.destroyImageView(view); }
            imageViews.clear();
            for (std::shared_ptr<Texture> &image : images) { image->cleanUp(); }
            images.clear();
        }

      private:
        std::vector<std::shared_ptr<Texture>> images;
        std::vector<vk::ImageView> imageViews;
    };

    PunctualShadowMaps() = default;
    PunctualShadowMaps(const PunctualShadowMaps &) = delete;
    PunctualShadowMaps &operator=(const PunctualShadowMaps &) = delete;

    void init(const std::shared_ptr<VulkanDevice> &device,
      vk::DescriptorSetLayout sharedRenderDescriptorSetLayout,
      uint32_t swapChainImageCount,
      vk::DescriptorSetLayout drawTextureSetLayout = {});
    void createGraphicsPipeline();
    void shaderHotReload();

    /// Takes the scene's shadowed lights; a reallocation moves the old cube array to takeRetired(), and the caller
    /// rewrites the descriptor after. A device without cube arrays or six views keeps none.
    void setSlots(std::span<const PunctualShadowSlot> slots);
    /// The cube arrays setSlots replaced since the last call; the caller frees them once no frame samples them.
    [[nodiscard]] Retired takeRetired() { return std::exchange(retired, Retired{}); }
    /// Whether setSlots(slots) keeps the cube array, so no frame in flight loses the images it samples.
    [[nodiscard]] bool keepsCubeArray(std::span<const PunctualShadowSlot> slots) const;
    [[nodiscard]] uint32_t slotCount() const { return static_cast<uint32_t>(slots.size()); }
    [[nodiscard]] bool isSupported() const;

    /// Writes the face matrices into this swapchain image's buffer, before its pass reads them.
    void uploadFaceMatrices(uint32_t image_index);
    void recordCommands(vk::CommandBuffer commandBuffer,
      uint32_t image_index,
      Scene *scene,
      vk::DescriptorSet sharedRenderSet,
      bool cullingEnabled);
    /// Without a pass the lighting shaders still bind the array, so it must leave UNDEFINED.
    void recordSkippedPass(vk::CommandBuffer commandBuffer);

    Texture *getCubeArray() const { return cubeArray.get(); }
    /// Expires once the array is released, retired arrays included.
    [[nodiscard]] std::weak_ptr<const Texture> cubeArrayLifetime() const { return cubeArray; }
    unsigned int getCastersDrawn() const { return castersDrawn; }
    unsigned int getCastersConsidered() const { return castersConsidered; }
    /// Of the drawn casters, those the alpha-test pipeline drew (a MASK material); the rest drew depth only.
    unsigned int getCastersAlphaTested() const { return castersAlphaTested; }

    void cleanUp();
    ~PunctualShadowMaps() { cleanUp(); }

  private:
    std::shared_ptr<VulkanDevice> device{ nullptr };
    uint32_t swapChainImageCount{ 0 };
    vk::Format depthFormat{ vk::Format::eD32Sfloat };
    uint32_t resolution{ 1 };
    unsigned int castersDrawn{ 0 };
    unsigned int castersConsidered{ 0 };
    unsigned int castersAlphaTested{ 0 };

    std::vector<PunctualShadowSlot> slots;
    std::array<glm::mat4, MAX_SHADOWED_PUNCTUAL_LIGHTS * 6> faceMatrices{};

    // Sampled through a cube-array view; each light also has a 2D-array view of its six layers to render into.
    std::shared_ptr<Texture> cubeArray;
    std::vector<vk::ImageView> slotViews;
    uint32_t cubeCount{ 0 };
    Retired retired;

    // MASK casters only: its fragment stage fetches the material per fragment and discards, so llvmpipe tests depth late.
    vk::Pipeline graphicsPipeline{};
    // Every other caster: no fragment stage, the same layout and state, so the depth it writes is the same.
    vk::Pipeline depthOnlyPipeline{};
    vk::PipelineLayout pipelineLayout{};
    DescriptorSetGroup faceMatrixDescriptors;
    // Owned by VulkanRenderer's sharedRenderDescriptors; bound at set 0 for the alpha test, never destroyed here.
    vk::DescriptorSetLayout sharedRenderDescriptorSetLayout{};
    // VulkanRenderer's too: set 2 of the alpha test where each draw brings its own textures, else null.
    vk::DescriptorSetLayout drawTextureSetLayout{};
    std::vector<VulkanBuffer> faceMatrixBuffers;

    void createCubeArray(uint32_t cubes, uint32_t size);
    void releaseCubeArray();
    void buildGraphicsPipeline();
    void destroyDepthOnlyPipeline();
    void recordLight(vk::CommandBuffer commandBuffer,
      uint32_t slot,
      Scene *scene,
      std::span<const vk::DescriptorSet, 2> sets,
      bool cullingEnabled);
};

}// namespace Kataglyphis
