#pragma once

struct GLFWwindow;

namespace Kataglyphis {

// Whether the window's display shows colours above white. Windows' drivers list HDR formats on SDR displays too.
class DisplayHdr
{
  public:
    // Cheap enough for every frame: it asks the system again only on another display or when the window gets the focus.
    [[nodiscard]] bool shows(GLFWwindow *window);

  private:
    [[maybe_unused]] const void *monitor{ nullptr };
    [[maybe_unused]] bool focused{ false };
    // Where the system does not say, the formats that the surface lists decide alone.
    bool hdr{ true };
};

}// namespace Kataglyphis
