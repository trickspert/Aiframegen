// Click-through, always-on-top window covering the game's client area. Frames
// go through a DirectComposition swap chain (flip model, premultiplied alpha):
// a cleared (transparent) frame shows the game underneath, which is how
// pass-through and pause work without hiding the window. The window is
// excluded from screen capture so Desktop Duplication still sees the game.
#pragma once
#include <d3d11.h>
#include <dxgi1_3.h>
#include <wrl/client.h>

#include <string>

#include "capture.hpp"

namespace afgw {

class Overlay {
public:
    bool create(GpuDevice& g, const RECT& screen, std::string* err);
    void destroy();
    // Follow the game window. Resizes the swap chain when the size changes.
    bool place(const RECT& screen);
    HANDLE waitable() const { return waitable_; }
    HWND hwnd() const { return hwnd_; }
    int width() const { return w_; }
    int height() const { return h_; }
    bool excluded() const { return excluded_; }

    void clear(float r, float g, float b, float a);
    // Draws the engine output (or ring slice) scaled to the window.
    void draw(ID3D11ShaderResourceView* out, ID3D11ShaderResourceView* ring, bool use_ring, int slice, int srcW, int srcH,
              float sharpen);
    HRESULT present();

private:
    GpuDevice* g_ = nullptr;
    HWND hwnd_ = nullptr;
    int w_ = 0, h_ = 0;
    bool excluded_ = false;
    ComPtr<IDXGISwapChain2> sc_;
    ComPtr<ID3D11RenderTargetView> rtv_;
    HANDLE waitable_ = nullptr;
    ComPtr<IUnknown> dcompDev_, dcompTarget_, dcompVisual_;
    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11PixelShader> ps_;
    ComPtr<ID3D11SamplerState> lin_;
    ComPtr<ID3D11Buffer> cb_;
    bool make_rtv();
};

// Small always-on-top text panel for live stats (GDI, click-through).
class Hud {
public:
    void create(HWND owner);  // owned by the overlay => always above it
    void destroy();
    void set(const RECT& game, const std::wstring& text, bool visible);

private:
    HWND hwnd_ = nullptr;
    std::wstring text_;
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
};

}  // namespace afgw
