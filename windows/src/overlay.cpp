#include "overlay.hpp"

#include <dcomp.h>

#include <vector>

#include "d3d_engine.hpp"
#include "platform.hpp"
#include "win_shaders.hpp"

namespace afgw {

namespace {
const wchar_t kOverlayClass[] = L"AeroFrameGenOverlay";
const wchar_t kHudClass[] = L"AeroFrameGenHud";

struct PresentCb {
    int useRing, slice;
    float sharpen, pad0;
    float texel[2], pad1[2];
};

void register_class(const wchar_t* name, WNDPROC proc) {
    WNDCLASSEXW wc{sizeof(wc)};
    if (GetClassInfoExW(GetModuleHandleW(nullptr), name, &wc)) return;
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = name;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
}
}  // namespace

bool Overlay::create(GpuDevice& g, const RECT& r, std::string* err) {
    destroy();
    g_ = &g;
    auto fail = [&](const char* m) {
        if (err) *err = m;
        destroy();
        return false;
    };
    register_class(kOverlayClass, DefWindowProcW);
    w_ = r.right - r.left;
    h_ = r.bottom - r.top;
    // NOREDIRECTIONBITMAP: content comes only from DirectComposition.
    // LAYERED + TRANSPARENT: mouse and keyboard go to the game underneath.
    hwnd_ = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW |
                                WS_EX_NOACTIVATE,
                            kOverlayClass, L"Aero FrameGen overlay", WS_POPUP, r.left, r.top, w_, h_, nullptr, nullptr,
                            GetModuleHandleW(nullptr), nullptr);
    if (!hwnd_) return fail("overlay window creation failed");
    // Windows 10 2004+: invisible to capture, visible on the monitor. Without it
    // Desktop Duplication would capture our own output (feedback loop).
    excluded_ = SetWindowDisplayAffinity(hwnd_, WDA_EXCLUDEFROMCAPTURE) != 0;
    if (!excluded_) return fail("Windows refused WDA_EXCLUDEFROMCAPTURE (needs Windows 10 version 2004 or newer)");

    ComPtr<IDXGIDevice> dxgiDev;
    ComPtr<IDXGIAdapter> ad;
    ComPtr<IDXGIFactory2> f2;
    if (FAILED(g.dev.As(&dxgiDev)) || FAILED(dxgiDev->GetAdapter(&ad)) ||
        FAILED(ad->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(f2.GetAddressOf()))))
        return fail("DXGI 1.2 factory unavailable");
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = UINT(w_);
    sd.Height = UINT(h_);
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.Scaling = DXGI_SCALING_STRETCH;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    sd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    ComPtr<IDXGISwapChain1> sc1;
    if (FAILED(f2->CreateSwapChainForComposition(g.dev.Get(), &sd, nullptr, &sc1)) || FAILED(sc1.As(&sc_)))
        return fail("composition swap chain creation failed");
    sc_->SetMaximumFrameLatency(1);
    waitable_ = sc_->GetFrameLatencyWaitableObject();

    ComPtr<IDCompositionDevice> dev;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual> visual;
    if (FAILED(DCompositionCreateDevice(dxgiDev.Get(), __uuidof(IDCompositionDevice), reinterpret_cast<void**>(dev.GetAddressOf()))) ||
        FAILED(dev->CreateTargetForHwnd(hwnd_, TRUE, &target)) || FAILED(dev->CreateVisual(&visual)) ||
        FAILED(visual->SetContent(sc_.Get())) || FAILED(target->SetRoot(visual.Get())) || FAILED(dev->Commit()))
        return fail("DirectComposition setup failed");
    dcompDev_ = dev;
    dcompTarget_ = target;
    dcompVisual_ = visual;

    std::vector<uint8_t> vsb, psb;
    std::string e;
    if (!compile_hlsl("present_vs", kPresentHlsl, "vs", "vs_5_0", app_data_dir() + L"\\shaders", vsb, &e) ||
        !compile_hlsl("present_ps", kPresentHlsl, "ps", "ps_5_0", app_data_dir() + L"\\shaders", psb, &e)) {
        if (err) *err = e;
        destroy();
        return false;
    }
    if (FAILED(g.dev->CreateVertexShader(vsb.data(), vsb.size(), nullptr, &vs_)) ||
        FAILED(g.dev->CreatePixelShader(psb.data(), psb.size(), nullptr, &ps_)))
        return fail("present shaders");
    D3D11_SAMPLER_DESC smp{};
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    smp.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(g.dev->CreateSamplerState(&smp, &lin_))) return fail("sampler");
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(PresentCb);
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(g.dev->CreateBuffer(&bd, nullptr, &cb_))) return fail("constant buffer");
    if (!make_rtv()) return fail("render target view");
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    return true;
}

bool Overlay::make_rtv() {
    rtv_.Reset();
    ComPtr<ID3D11Texture2D> bb;
    return SUCCEEDED(sc_->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(bb.GetAddressOf()))) &&
           SUCCEEDED(g_->dev->CreateRenderTargetView(bb.Get(), nullptr, &rtv_));
}

void Overlay::destroy() {
    if (g_ && g_->ctx) {
        g_->ctx->OMSetRenderTargets(0, nullptr, nullptr);
        g_->ctx->ClearState();
        g_->ctx->Flush();
    }
    rtv_.Reset();
    dcompVisual_.Reset();
    dcompTarget_.Reset();
    dcompDev_.Reset();
    if (waitable_) CloseHandle(waitable_), waitable_ = nullptr;
    sc_.Reset();
    vs_.Reset(), ps_.Reset(), lin_.Reset(), cb_.Reset();
    if (hwnd_) DestroyWindow(hwnd_), hwnd_ = nullptr;
    g_ = nullptr;
}

bool Overlay::place(const RECT& r) {
    const int w = r.right - r.left, h = r.bottom - r.top;
    RECT cur;
    GetWindowRect(hwnd_, &cur);
    // Re-assert topmost every call: a borderless game that is itself topmost
    // can otherwise end up above us after an alt-tab.
    SetWindowPos(hwnd_, HWND_TOPMOST, r.left, r.top, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (w == w_ && h == h_) return true;
    g_->ctx->OMSetRenderTargets(0, nullptr, nullptr);
    rtv_.Reset();
    if (FAILED(sc_->ResizeBuffers(0, UINT(w), UINT(h), DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT)))
        return false;
    w_ = w, h_ = h;
    return make_rtv();
}

void Overlay::clear(float r, float g, float b, float a) {
    const float c[4] = {r * a, g * a, b * a, a};  // premultiplied
    g_->ctx->ClearRenderTargetView(rtv_.Get(), c);
}

void Overlay::draw(ID3D11ShaderResourceView* out, ID3D11ShaderResourceView* ring, bool use_ring, int slice, int srcW, int srcH,
                   float sharpen) {
    ID3D11DeviceContext* c = g_->ctx.Get();
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(c->Map(cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        PresentCb pc{use_ring ? 1 : 0, slice, sharpen, 0, {1.f / float(srcW), 1.f / float(srcH)}, {0, 0}};
        memcpy(m.pData, &pc, sizeof(pc));
        c->Unmap(cb_.Get(), 0);
    }
    ID3D11RenderTargetView* rtv = rtv_.Get();
    c->OMSetRenderTargets(1, &rtv, nullptr);
    D3D11_VIEWPORT vp{0, 0, float(w_), float(h_), 0, 1};
    c->RSSetViewports(1, &vp);
    c->IASetInputLayout(nullptr);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vs_.Get(), nullptr, 0);
    c->PSSetShader(ps_.Get(), nullptr, 0);
    ID3D11ShaderResourceView* srvs[2] = {out, ring};
    c->PSSetShaderResources(0, 2, srvs);
    ID3D11SamplerState* s = lin_.Get();
    c->PSSetSamplers(0, 1, &s);
    ID3D11Buffer* cb = cb_.Get();
    c->PSSetConstantBuffers(0, 1, &cb);
    c->Draw(3, 0);
    ID3D11ShaderResourceView* none[2] = {};
    c->PSSetShaderResources(0, 2, none);  // free them for the next compute pass
}

HRESULT Overlay::present() { return sc_->Present(1, 0); }

// -------------------------------------------------------------------- HUD ---

LRESULT CALLBACK Hud::proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(1, 1, 1));  // colour key: transparent
        FillRect(dc, &rc, bg);
        DeleteObject(bg);
        auto* self = reinterpret_cast<Hud*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (self) {
            HFONT f = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Consolas");
            HGDIOBJ old = SelectObject(dc, f);
            SetBkMode(dc, TRANSPARENT);
            RECT t = rc;
            t.left += 9, t.top += 7;
            SetTextColor(dc, RGB(0, 0, 0));  // 1 px shadow keeps text readable on bright scenes
            DrawTextW(dc, self->text_.c_str(), -1, &t, DT_LEFT | DT_TOP | DT_NOPREFIX);
            OffsetRect(&t, -1, -1);
            SetTextColor(dc, RGB(61, 214, 245));
            DrawTextW(dc, self->text_.c_str(), -1, &t, DT_LEFT | DT_TOP | DT_NOPREFIX);
            SelectObject(dc, old);
            DeleteObject(f);
        }
        EndPaint(h, &ps);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void Hud::create(HWND owner) {
    register_class(kHudClass, proc);
    hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kHudClass,
                            L"Aero FrameGen stats", WS_POPUP, 0, 0, 560, 70, owner, nullptr, GetModuleHandleW(nullptr),
                            nullptr);
    if (!hwnd_) return;
    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, LONG_PTR(this));
    SetLayeredWindowAttributes(hwnd_, RGB(1, 1, 1), 0, LWA_COLORKEY);
    SetWindowDisplayAffinity(hwnd_, WDA_EXCLUDEFROMCAPTURE);
}

void Hud::destroy() {
    if (hwnd_) DestroyWindow(hwnd_), hwnd_ = nullptr;
}

void Hud::set(const RECT& game, const std::wstring& text, bool visible) {
    if (!hwnd_) return;
    if (!visible) {
        ShowWindow(hwnd_, SW_HIDE);
        return;
    }
    text_ = text;
    SetWindowPos(hwnd_, nullptr, game.left + 8, game.top + 8, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

}  // namespace afgw
