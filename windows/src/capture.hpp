// Desktop Duplication capture (DXGI 1.2, Windows 8+): the compositor hands us
// each new desktop image plus the QPC time it was presented. Works with any
// windowed or borderless game without touching the game process. Exclusive
// fullscreen games must be switched to borderless/windowed (overlays cannot sit
// on top of exclusive fullscreen anyway).
#pragma once
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>

namespace afgw {
using Microsoft::WRL::ComPtr;

struct GpuDevice {
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIOutput1> output;  // monitor the target window is on
    RECT desktop{};               // that monitor's desktop coordinates
    std::wstring adapter_name;
    bool warp = false;
};

// Hardware device on the adapter that drives `monitor` (required by Desktop
// Duplication). warp=true creates a WARP (CPU) device without an output.
bool create_device(HMONITOR monitor, bool warp, GpuDevice& out, std::string* err);

class DdaCapture {
public:
    bool init(GpuDevice& g, std::string* err);
    void shutdown();
    // 1: new game frame in *tex (valid until release()); 0: nothing new;
    // -1: duplication lost (mode change, UAC prompt, exclusive fullscreen) -> init again.
    int acquire(UINT timeout_ms, ID3D11Texture2D** tex, int64_t* present_ns);
    void release();
    bool active() const { return dup_ != nullptr; }
    uint32_t missed() const { return missed_; }  // frames the compositor merged before we looked

private:
    ComPtr<IDXGIOutputDuplication> dup_;
    ComPtr<ID3D11Texture2D> frame_;
    bool held_ = false;
    uint32_t missed_ = 0;
};

}  // namespace afgw
