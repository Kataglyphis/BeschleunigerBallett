module;

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>
#include <vulkan/vulkan.hpp>

#include "scene/TextureFit.hpp"

export module kataglyphis.vulkan.texture;

// The creation calls take a debug::ObjectName.
export import kataglyphis.vulkan.debug;
import kataglyphis.vulkan.device;
import kataglyphis.vulkan.image;
import kataglyphis.vulkan.image_view;
import kataglyphis.vulkan.buffer;
// Re-exported: UploadBatch takes an UploadQueue and hands out its UploadTicket.
export import kataglyphis.vulkan.upload_queue;

export namespace Kataglyphis {
class Texture;

/// Records many textures' and buffers' uploads into one command buffer through one staging ring, a host-visible buffer
/// filled front to back. Through an UploadQueue each fill is submitted without a wait and the next takes another
/// ring; without one, on `command_pool`'s graphics queue, the ring is reused after a fence wait per fill. A staged
/// Texture must stay where it is until finish(), which writes or, on a failed submit, empties it.
class UploadBatch
{
  public:
    UploadBatch(std::shared_ptr<VulkanDevice> device,// DEVICE_SINK_OK: moved into member
      vk::CommandPool command_pool,
      vk::DeviceSize expected_bytes,
      UploadQueue *queue = nullptr);
    UploadBatch(const UploadBatch &) = delete;
    UploadBatch &operator=(const UploadBatch &) = delete;
    UploadBatch(UploadBatch &&) = delete;
    UploadBatch &operator=(UploadBatch &&) = delete;
    ~UploadBatch();

    /// Submits what is recorded, waiting for it only without an UploadQueue; false when that submit failed.
    bool finish();
    /// What a release of the staged resources waits for, the batch's last fill; empty without an UploadQueue.
    [[nodiscard]] UploadTicket ticket() const;

    /// Records a copy of `byteCount` bytes into `target`, which the caller created; the ring bytes to fill before the
    /// next stage, or empty when there is no room or command buffer. A failed submit leaves the buffer unwritten.
    [[nodiscard]] std::span<std::byte> stageBuffer(vk::Buffer target, vk::DeviceSize byteCount);
    struct StagedStorage
    {
        /// 0 on a device without buffer addresses; valid, over undefined contents, after a failed copy.
        vk::DeviceAddress address = 0;
        bool written = false;
    };
    /// Creates `target` as a device-local storage buffer of `data` and records its copy.
    StagedStorage stageStorage(VulkanBuffer &target, const char *name, std::span<const std::byte> data);

    [[nodiscard]] std::size_t stagedCount() const { return staged_count; }
    [[nodiscard]] std::size_t submitCount() const { return submit_count; }
    [[nodiscard]] vk::DeviceSize ringBytes() const { return capacity; }

    /// The ring never holds more than this unless one texture needs more.
    static constexpr vk::DeviceSize kMaxRingBytes = vk::DeviceSize{ 64 } << 20U;
    /// Each staged upload starts at a multiple of this, so a ring sized for a set of uploads counts it once per upload.
    static constexpr vk::DeviceSize kOffsetAlignment = 16;

  private:
    friend class Texture;

    static constexpr vk::DeviceSize kMinRingBytes = 256;

    bool stage(Texture &texture,
      vk::Format texture_format,
      uint32_t level_count,
      std::span<const unsigned char> texels,
      std::span<const ChainLevel> stored);
    // Room for `bytes` in the ring and an open command buffer, submitting the fill first when it is full.
    bool reserve(vk::DeviceSize bytes);

    std::shared_ptr<VulkanDevice> device;
    vk::CommandPool command_pool;
    UploadQueue *queue = nullptr;
    vk::DeviceSize ring_bytes = 0;
    VulkanBuffer staging;
    vk::DeviceSize capacity = 0;
    vk::DeviceSize used = 0;
    vk::CommandBuffer command_buffer;
    std::vector<Texture *> pending;
    // The open fill's resources, which its submit hands to the graphics queue.
    std::vector<UploadedImage> fill_images;
    std::vector<vk::Buffer> fill_buffers;
    UploadPoint last_fill;
    std::size_t staged_count = 0;
    std::size_t submit_count = 0;
};

class Texture
{
  public:
    Texture();
    Texture(const Texture &) = delete;
    Texture &operator=(const Texture &) = delete;
    Texture(Texture &&other) noexcept;
    Texture &operator=(Texture &&other) noexcept;

    // Every creation call names the image; its view and sampler take the same name.
    bool createFromFile(const std::shared_ptr<VulkanDevice> &device,
      vk::CommandPool commandPool,
      const debug::ObjectName &name,
      const std::string &fileName,
      bool srgb = true);
    /// Uploads a ready mip chain as OxidANT's loader delivers every texture (level 0 first, packed back to back, each
    /// level halving): RGBA8 texels down to 1x1, or blocks of a family the device samples; no blit. Levels past
    /// maxImageDimension2D are skipped, a block chain starting at whole blocks; false when the chain is shorter than
    /// its levels or the device samples no such blocks. With a `batch` the upload is only recorded: the texture is
    /// written once the batch is finished, and holds no image if that submit failed.
    bool createFromLevels(const std::shared_ptr<VulkanDevice> &device,
      vk::CommandPool commandPool,
      const debug::ObjectName &name,
      const ChainShape &shape,
      std::span<const unsigned char> data,
      bool srgb,
      UploadBatch *batch = nullptr);
    /// Returns false if the white-default upload itself failed (e.g. a failed
    /// submit), in which case the texture is left empty/unwritten.
    bool createDefaultTexture(const std::shared_ptr<VulkanDevice> &device,
      vk::CommandPool commandPool,
      const debug::ObjectName &name);

    // Wraps an image another owner made, such as a swapchain's, under the name its view takes.
    void setImage(vk::Image image, const debug::ObjectName &name);
    void setImageView(vk::ImageView imageView);

    uint32_t getMipLevel() const { return mip_levels; };
    /// True once an upload created the sampled view, false after a failed one.
    [[nodiscard]] bool hasImageView() { return static_cast<bool>(vulkanImageView.getImageView()); }
    /// The format of the last upload's image and view, eUndefined before one.
    vk::Format getFormat() const { return image_format; }
    VulkanImage &getVulkanImage() { return vulkanImage; };
    vk::Image &getImage() { return vulkanImage.getImage(); };
    vk::ImageView &getImageView() { return vulkanImageView.getImageView(); };
    vk::Sampler &getSampler() { return textureSampler; }

    void createImage(const std::shared_ptr<VulkanDevice> &device,
      const debug::ObjectName &name,
      uint32_t width,
      uint32_t height,
      uint32_t in_mip_levels,
      vk::Format format,
      vk::ImageTiling tiling,
      vk::ImageUsageFlags use_flags,
      vk::MemoryPropertyFlags prop_flags,
      uint32_t array_layers = 1,
      vk::ImageCreateFlags create_flags = {},
      vk::ImageType image_type = vk::ImageType::e2D,
      uint32_t depth = 1,
      vk::SampleCountFlagBits samples = vk::SampleCountFlagBits::e1);

    void createImageView(const std::shared_ptr<VulkanDevice> &device,
      vk::Format format,
      vk::ImageAspectFlags aspect_flags,
      uint32_t in_mip_levels,
      vk::ImageViewType view_type = vk::ImageViewType::e2D,
      uint32_t array_layers = 1);

    void createTextureSampler(const std::shared_ptr<VulkanDevice> &device,
      vk::Filter filter = vk::Filter::eLinear,
      vk::SamplerAddressMode addressMode = vk::SamplerAddressMode::eRepeat,
      vk::Bool32 compareEnable = VK_FALSE,
      vk::CompareOp compareOp = vk::CompareOp::eAlways);

    /// Releases the current view only, leaving the sampler and image alone.
    /// Call before a createImage() that will replace the image the view looks
    /// at, so the view is destroyed before its image (VUID-vkDestroyImage-image-01000).
    void releaseImageView();

    /// Releases the current sampler only, leaving the view and image alone.
    /// Called first by createTextureSampler() so a second call on an
    /// already-created instance releases the previous sampler instead of
    /// leaking it.
    void releaseSampler();

    void cleanUp();

    // Decodes an image file to tightly packed RGBA8. Returns nullptr on
    // failure; on success `*image_size` is exactly width * height * 4 and the
    // caller owns the buffer (free with stbi_image_free).
    //
    // Public because it is a stateless utility that needs no Vulkan device,
    // and because it is the surface texture_loading_fuzz_test exercises: the
    // byte count it reports sizes a staging buffer that is then memcpy'd into,
    // so a mismatch between the count and the returned allocation is a heap
    // overflow rather than a bad picture.
    static unsigned char *
      loadTextureData(const std::string &file_name, int *width, int *height, vk::DeviceSize *image_size);

    ~Texture();

  private:
    friend class UploadBatch;

    // Shared tail of createFromFile and createDefaultTexture: fits tightly packed
    // RGBA8 to the device and hands it to uploadLevels, which blits its mip
    // chain. Returns false on an empty image.
    bool uploadRgba(const std::shared_ptr<VulkanDevice> &device,
      vk::CommandPool commandPool,
      int width,
      int height,
      vk::DeviceSize size,
      const unsigned char *rgba,
      bool srgb = true);

    // Shared tail of uploadRgba and createFromLevels: stages `texels`, creates a `level_count`-level image, copies each
    // stored level, blits the rest of the chain when only level 0 is stored, and creates the view; through `batch`
    // when one is given, else in a submit of its own.
    bool uploadLevels(const std::shared_ptr<VulkanDevice> &device,
      vk::CommandPool commandPool,
      vk::Format texture_format,
      uint32_t level_count,
      std::span<const unsigned char> texels,
      std::span<const ChainLevel> stored,
      UploadBatch *batch);

    void createChainImage(const std::shared_ptr<VulkanDevice> &device,
      vk::Format texture_format,
      uint32_t level_count,
      const ChainLevel &base);
    // Transitions and copies the stored levels from `staging` at `staging_offset`; a batch's chain stays in
    // TRANSFER_DST for the fill's hand-over, any other leaves shader-readable.
    void recordChainUpload(vk::CommandBuffer command_buffer,
      vk::Buffer staging,
      vk::DeviceSize staging_offset,
      std::span<const ChainLevel> stored,
      bool leave_for_hand_over = false);
    void createChainView(const std::shared_ptr<VulkanDevice> &device, vk::Format texture_format);

    uint32_t mip_levels = 0;
    vk::Format image_format = vk::Format::eUndefined;

    void generateMipMaps(vk::CommandBuffer command_buffer, vk::Image image, int32_t width, int32_t height);

    // The last creation call's, which the view and the sampler take too.
    debug::ObjectName debug_name;
    VulkanImage vulkanImage;
    VulkanImageView vulkanImageView;
    vk::Sampler textureSampler = nullptr;
    std::shared_ptr<VulkanDevice> device = nullptr;
};
}// namespace Kataglyphis
