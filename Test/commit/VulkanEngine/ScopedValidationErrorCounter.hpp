#pragma once

#include <algorithm>
#include <atomic>
#include <memory>
#include <spdlog/sinks/callback_sink.h>
#include <spdlog/spdlog.h>

namespace Kataglyphis::TestSupport {

// Validation errors reach spdlog::error, the only way to see one a driver tolerates without changing pixels.
class ScopedValidationErrorCounter
{
  public:
    ScopedValidationErrorCounter()
      : sink_(std::make_shared<spdlog::sinks::callback_sink_mt>([this](const spdlog::details::log_msg &msg) {
            if (msg.level >= spdlog::level::err) { ++error_count_; }
        }))
    { spdlog::default_logger()->sinks().push_back(sink_); }
    ScopedValidationErrorCounter(const ScopedValidationErrorCounter &) = delete;
    ScopedValidationErrorCounter &operator=(const ScopedValidationErrorCounter &) = delete;
    ~ScopedValidationErrorCounter()
    {
        auto &sinks = spdlog::default_logger()->sinks();
        sinks.erase(std::remove(sinks.begin(), sinks.end(), sink_), sinks.end());
    }

    [[nodiscard]] int errorCount() const { return error_count_.load(); }

  private:
    std::shared_ptr<spdlog::sinks::callback_sink_mt> sink_;
    std::atomic<int> error_count_{ 0 };
};

}// namespace Kataglyphis::TestSupport
