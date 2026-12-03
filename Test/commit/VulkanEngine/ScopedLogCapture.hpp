#pragma once

#include <algorithm>
#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <spdlog/sinks/callback_sink.h>
#include <spdlog/spdlog.h>

namespace Kataglyphis::TestSupport {

struct CapturedRecord
{
    spdlog::level::level_enum level;
    std::string text;
};

// What the default logger receives while it lives, from any thread.
class ScopedLogCapture
{
  public:
    ScopedLogCapture()
      : sink_(std::make_shared<spdlog::sinks::callback_sink_mt>([this](const spdlog::details::log_msg &msg) {
            const std::lock_guard<std::mutex> lock(mutex_);
            records_.push_back({ msg.level, std::string(msg.payload.data(), msg.payload.size()) });
        }))
    { spdlog::default_logger()->sinks().push_back(sink_); }
    ScopedLogCapture(const ScopedLogCapture &) = delete;
    ScopedLogCapture &operator=(const ScopedLogCapture &) = delete;
    ScopedLogCapture(ScopedLogCapture &&) = delete;
    ScopedLogCapture &operator=(ScopedLogCapture &&) = delete;
    ~ScopedLogCapture()
    {
        auto &sinks = spdlog::default_logger()->sinks();
        sinks.erase(std::remove(sinks.begin(), sinks.end(), sink_), sinks.end());
    }

    std::vector<CapturedRecord> records() const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return records_;
    }

    // The error records that name `text`, so a test sees its failure path log once.
    [[nodiscard]] std::size_t errorCount(std::string_view text) const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return static_cast<std::size_t>(
          std::count_if(records_.begin(), records_.end(), [text](const CapturedRecord &record) {
              return record.level >= spdlog::level::err && record.text.find(text) != std::string::npos;
          }));
    }

  private:
    std::shared_ptr<spdlog::sinks::callback_sink_mt> sink_;
    mutable std::mutex mutex_;
    std::vector<CapturedRecord> records_;
};

}// namespace Kataglyphis::TestSupport
