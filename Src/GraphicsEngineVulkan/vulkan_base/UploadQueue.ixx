module;

#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <span>
#include <vector>
#include <vulkan/vulkan.hpp>

export module kataglyphis.vulkan.upload_queue;

import kataglyphis.vulkan.device;
import kataglyphis.vulkan.buffer;
// Re-exported: the route and ownership types are part of this module's interface.
export import kataglyphis.vulkan.upload_route;

export namespace Kataglyphis {

/// A host-visible buffer an UploadBatch fills front to back.
struct StagingRing
{
    VulkanBuffer buffer;
    vk::DeviceSize bytes = 0;
};

/// Where a fill stands on the two timelines: its copies, and the graphics queue's acquire of them (0 when the copies
/// ran on the graphics queue). Each queue signals its own timeline, so neither counter ever runs backwards.
struct UploadPoint
{
    std::uint64_t copied = 0;
    std::uint64_t acquired = 0;

    [[nodiscard]] bool empty() const { return copied == 0; }
};

/// Submits a model's upload fills on the device's upload queue without the CPU waiting for them: timeline semaphores
/// tell which fills are done, and the graphics queue waits on them before every command submitted after the fill.
/// Device-thread only, like the queues it submits to.
class UploadQueue : public std::enable_shared_from_this<UploadQueue>
{
  public:
    /// `upload_pool` is on the device's upload family, `acquire_pool` on its graphics family, or null when the two
    /// families are one; this destroys both.
    UploadQueue(std::shared_ptr<VulkanDevice> device,// DEVICE_SINK_OK: moved into member
      vk::CommandPool upload_pool,
      vk::CommandPool acquire_pool);
    UploadQueue(const UploadQueue &) = delete;
    UploadQueue &operator=(const UploadQueue &) = delete;
    UploadQueue(UploadQueue &&) = delete;
    UploadQueue &operator=(UploadQueue &&) = delete;
    ~UploadQueue();

    /// A command buffer on the upload family, begun for one submit; null when none could be allocated.
    [[nodiscard]] vk::CommandBuffer begin();
    /// A ring of at least `bytes`: an idle one, else a new one while fewer than kMaxRingsInFlight are in flight,
    /// else the oldest once its copies are done, or a new one if that wait ends without them. Its buffer is null when
    /// none could be made.
    [[nodiscard]] StagingRing takeRing(vk::DeviceSize bytes);
    /// Releases `images` and `buffers` to the graphics queue, submits without waiting and holds `ring` and the
    /// command buffers until the GPU is done. Returns the point whose reach makes the fill readable, empty when a
    /// submit failed, which leaves nothing pending. The acquire is recorded first, so only its submit fails after the copies.
    [[nodiscard]] UploadPoint submit(vk::CommandBuffer commands,
      StagingRing &&ring,
      std::span<const UploadedImage> images,
      std::span<const vk::Buffer> buffers);
    /// Frees what finished fills held, idle rings included, without waiting; once a frame.
    void collect();
    [[nodiscard]] bool reached(const UploadPoint &point) const;
    /// Blocks until `point` is reached: only a release of resources an unfinished fill still writes needs it.
    void waitFor(const UploadPoint &point);

    [[nodiscard]] bool usesUploadFamily() const { return ownership.transfers(); }
    [[nodiscard]] UploadRouteKind route() const { return upload_route; }
    [[nodiscard]] const UploadOwnership &families() const { return ownership; }
    [[nodiscard]] std::uint64_t submitCount() const { return submits; }
    /// Every time the CPU waited for a fill: a full ring set, or a release ahead of its upload.
    [[nodiscard]] std::uint64_t hostWaitCount() const { return host_waits; }
    /// The graphics side in a submit of its own even where uploads share its queue, as with an upload family.
    void splitSubmitsForTesting(bool split) { split_submits = split || upload_queue != graphics_queue; }
    /// Bounds every host wait, so a test can make one end before the copies do.
    void waitTimeoutForTesting(std::uint64_t nanoseconds) { wait_timeout_ns = nanoseconds; }
    /// Fills in flight that hold a staging ring.
    [[nodiscard]] std::size_t ringsInFlight() const;

    static constexpr std::size_t kMaxRingsInFlight = 2;

  private:
    struct InFlight
    {
        UploadPoint point;
        StagingRing ring;
        vk::CommandBuffer upload;
        vk::CommandBuffer acquire;
    };

    // Moves every reached fill's ring to the idle rings and frees its command buffers.
    void retireReached();
    [[nodiscard]] UploadPoint completedPoint() const;
    [[nodiscard]] bool submitOne(vk::Queue queue,
      vk::CommandBuffer commands,
      const vk::SemaphoreSubmitInfo *wait,
      const vk::SemaphoreSubmitInfo &signal);

    std::shared_ptr<VulkanDevice> device;
    UploadOwnership ownership;
    UploadRouteKind upload_route = UploadRouteKind::GraphicsQueue;
    vk::Queue upload_queue;
    vk::Queue graphics_queue;
    vk::CommandPool upload_pool;
    vk::CommandPool acquire_pool;
    vk::Semaphore copy_timeline;
    vk::Semaphore acquire_timeline;
    UploadPoint last_point;
    bool split_submits = false;
    std::uint64_t wait_timeout_ns = std::numeric_limits<std::uint64_t>::max();
    std::deque<InFlight> in_flight;
    std::vector<StagingRing> idle_rings;
    std::uint64_t submits = 0;
    std::uint64_t host_waits = 0;
};

/// What a resource's release waits for: the fill that writes it. Empty when the upload waited itself.
struct UploadTicket
{
    std::weak_ptr<UploadQueue> queue;
    UploadPoint point;

    void wait() const
    {
        if (point.empty()) { return; }
        if (const std::shared_ptr<UploadQueue> owner = queue.lock()) { owner->waitFor(point); }
    }
};

}// namespace Kataglyphis
