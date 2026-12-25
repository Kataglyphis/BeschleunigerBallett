#pragma once

#include <algorithm>
#include <atomic>
#include <memory>
#include <spdlog/sinks/callback_sink.h>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>
#include <utility>

namespace Kataglyphis::TestSupport {

// Validation errors reach spdlog::error, the only way to see one a driver tolerates without changing pixels.
class ScopedValidationErrorCounter
{
  public:
    // With a prefix only the errors that start with it count, for a test whose engine logs its own.
    explicit ScopedValidationErrorCounter(std::string prefix = {})
      : prefix_(std::move(prefix)),
        sink_(std::make_shared<spdlog::sinks::callback_sink_mt>([this](const spdlog::details::log_msg &msg) {
            const std::string_view text(msg.payload.data(), msg.payload.size());
            if (msg.level >= spdlog::level::err && text.starts_with(prefix_)) { ++error_count_; }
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
    std::string prefix_;
    std::shared_ptr<spdlog::sinks::callback_sink_mt> sink_;
    std::atomic<int> error_count_{ 0 };
};

}// namespace Kataglyphis::TestSupport
