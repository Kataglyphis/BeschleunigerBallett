#pragma once

#include <functional>
#include <utility>

namespace Kataglyphis {

// The last thing a failed vkCheck runs before it ends the process; a renderer's build on another adapter sets one.
class ScopedFatalHandler
{
  public:
    explicit ScopedFatalHandler(std::function<void()> handler)
      : previous(std::exchange(installed(), std::move(handler)))
    {}
    ScopedFatalHandler(const ScopedFatalHandler &) = delete;
    ScopedFatalHandler &operator=(const ScopedFatalHandler &) = delete;
    ScopedFatalHandler(ScopedFatalHandler &&) = delete;
    ScopedFatalHandler &operator=(ScopedFatalHandler &&) = delete;
    ~ScopedFatalHandler() { installed() = std::move(previous); }

    // Once: a failure inside the handler ends the process without running it again.
    static void run()
    {
        if (const std::function<void()> handler = std::exchange(installed(), nullptr); handler) { handler(); }
    }

  private:
    static std::function<void()> &installed()
    {
        static std::function<void()> handler;
        return handler;
    }

    std::function<void()> previous;
};

}// namespace Kataglyphis
