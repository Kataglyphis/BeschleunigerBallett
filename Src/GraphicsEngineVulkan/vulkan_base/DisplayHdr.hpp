#pragma once

#include <memory>

struct GLFWwindow;

namespace Kataglyphis {

// Whether the window's display shows colours above white. Windows' drivers list HDR formats on SDR displays too.
class DisplayHdr
{
  public:
    // Cheap enough for every frame: it asks the system again only when the displays, the window's one or its focus change.
    [[nodiscard]] bool shows(GLFWwindow *window);

  private:
    // The IDXGIFactory1 that answered last; without windows.h here it has no type.
    std::shared_ptr<void> factory;
    [[maybe_unused]] const void *monitor{ nullptr };
    [[maybe_unused]] bool focused{ false };
    // Where the system does not say, the formats that the surface lists decide alone.
    bool hdr{ true };
};

}// namespace Kataglyphis
