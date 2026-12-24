#include "vulkan_base/DisplayHdr.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// clang-format off: the SDK's headers need windows.h first.
#include <windows.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
// clang-format on

#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

namespace {

// DXGI's answer, not the driver's: DWM shows scRGB above 1 only on an output that it drives as HDR10.
bool monitorIsHdr(HMONITOR monitor)
{
    using Microsoft::WRL::ComPtr;
    // A new factory each time: one made before the display changed keeps the old answer.
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) { return true; }
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; SUCCEEDED(factory->EnumAdapters1(a, adapter.ReleaseAndGetAddressOf())); ++a) {
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; SUCCEEDED(adapter->EnumOutputs(o, output.ReleaseAndGetAddressOf())); ++o) {
            ComPtr<IDXGIOutput6> described;
            DXGI_OUTPUT_DESC1 desc{};
            if (FAILED(output.As(&described)) || FAILED(described->GetDesc1(&desc))) { continue; }
            if (desc.Monitor == monitor) { return desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020; }
        }
    }
    return true;
}

}// namespace

bool Kataglyphis::DisplayHdr::shows(GLFWwindow *window)
{
    const HWND handle = window == nullptr ? nullptr : glfwGetWin32Window(window);
    if (handle == nullptr) { return hdr; }
    const HMONITOR now = MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST);
    const bool has_focus = GetForegroundWindow() == handle;
    if (now != monitor || (has_focus && !focused)) { hdr = monitorIsHdr(now); }
    monitor = now;
    focused = has_focus;
    return hdr;
}
#else
bool Kataglyphis::DisplayHdr::shows(GLFWwindow * /*window*/) { return hdr; }
#endif
