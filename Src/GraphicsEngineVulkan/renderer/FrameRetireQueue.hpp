#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

namespace Kataglyphis {

/// Numbers every frame submit and remembers which one each in-flight fence guards. A signaled fence completes its
/// frame and, as a fence signal covers every earlier submit on its queue, every frame before it.
class FrameSerials
{
  public:
    /// After a drain or a new set of fences: every frame submitted so far is complete.
    void reset(std::size_t slotCount)
    {
        slotSerials.assign(slotCount, 0);
        completedSerial = submittedSerial;
    }

    /// The serial of the frame just submitted on `slot`.
    std::uint64_t markSubmitted(std::size_t slot)
    {
        ++submittedSerial;
        if (slot < slotSerials.size()) { slotSerials[slot] = submittedSerial; }
        return submittedSerial;
    }

    /// The serial of a submit between two frames, without a fence: the next frame's fence covers it.
    std::uint64_t markUnfenced() { return ++submittedSerial; }

    /// `slot`'s fence was seen signaled.
    void markSlotComplete(std::size_t slot)
    {
        if (slot < slotSerials.size()) { completedSerial = std::max(completedSerial, slotSerials[slot]); }
    }

    void markIdle() { completedSerial = submittedSerial; }

    [[nodiscard]] std::uint64_t submitted() const { return submittedSerial; }
    [[nodiscard]] std::uint64_t completed() const { return completedSerial; }

  private:
    std::vector<std::uint64_t> slotSerials;
    std::uint64_t submittedSerial = 0;
    std::uint64_t completedSerial = 0;
};

/// Resources a scene change replaced while frames in flight may still read them: each is released once the last frame
/// submitted before it was retired has completed, instead of draining the device first.
class FrameRetireQueue
{
  public:
    FrameRetireQueue() = default;
    FrameRetireQueue(const FrameRetireQueue &) = delete;
    FrameRetireQueue &operator=(const FrameRetireQueue &) = delete;
    FrameRetireQueue(FrameRetireQueue &&) = delete;
    FrameRetireQueue &operator=(FrameRetireQueue &&) = delete;
    ~FrameRetireQueue() { std::ignore = releaseAll(); }

    /// `release` runs once the frame `lastUsingSerial` has completed.
    void retire(std::uint64_t lastUsingSerial, std::function<void()> release)
    {
        if (release) { entries.push_back(Entry{ lastUsingSerial, std::move(release) }); }
    }

    /// Releases, oldest first, every entry whose last frame is complete; how many it released.
    std::size_t releaseCompleted(std::uint64_t completedSerial)
    {
        std::size_t released = 0;
        while (!entries.empty() && entries.front().lastUsingSerial <= completedSerial) {
            std::function<void()> release = std::move(entries.front().release);
            entries.pop_front();
            release();
            ++released;
        }
        return released;
    }

    /// For a device that is idle or going away.
    std::size_t releaseAll() { return releaseCompleted(UINT64_MAX); }

    [[nodiscard]] std::size_t size() const { return entries.size(); }

  private:
    struct Entry
    {
        std::uint64_t lastUsingSerial;
        std::function<void()> release;
    };
    // Serials only grow, so the front is always the oldest.
    std::deque<Entry> entries;
};

/// Takes the release of what a resize or a switch replaced, and runs it once no frame in flight reads that any more.
using RetireSink = std::function<void(std::function<void()>)>;

/// Hands `owner` to `sink`: its destructor is the release. Without a sink it goes at once.
template<typename Owner> void retireInto(const RetireSink &sink, Owner owner)
{
    if (!sink) { return; }
    sink([held = std::make_shared<Owner>(std::move(owner))]() mutable { held.reset(); });
}

}// namespace Kataglyphis
