#include "capture.hpp"

#include <d3d11_4.h>

#include "platform.hpp"

namespace afgw {

bool create_device(HMONITOR monitor, bool warp, GpuDevice& g, std::string* err) {
    g = GpuDevice{};
    ComPtr<IDXGIFactory1> f;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(f.GetAddressOf())))) {
        if (err) *err = "CreateDXGIFactory1 failed";
        return false;
    }
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    if (warp) {
        g.warp = true;
        g.adapter_name = L"WARP (CPU)";
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, 2, D3D11_SDK_VERSION, &g.dev,
                                       nullptr, &g.ctx);
        if (FAILED(hr)) {
            if (err) *err = "WARP device creation failed";
            return false;
        }
        return true;
    }
    ComPtr<IDXGIAdapter1> a;
    for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i, a.Reset()) {
        ComPtr<IDXGIOutput> o;
        for (UINT j = 0; a->EnumOutputs(j, &o) != DXGI_ERROR_NOT_FOUND; ++j, o.Reset()) {
            DXGI_OUTPUT_DESC od;
            if (FAILED(o->GetDesc(&od)) || (monitor && od.Monitor != monitor)) continue;
            if (FAILED(o.As(&g.output))) continue;
            g.adapter = a;
            g.desktop = od.DesktopCoordinates;
            DXGI_ADAPTER_DESC1 ad;
            a->GetDesc1(&ad);
            g.adapter_name = ad.Description;
            HRESULT hr = D3D11CreateDevice(a.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels, 2, D3D11_SDK_VERSION,
                                           &g.dev, nullptr, &g.ctx);
            if (FAILED(hr)) {
                if (err) *err = "D3D11 device creation failed on " + narrow(g.adapter_name);
                return false;
            }
            // Capture and present run on one thread; still, protect the context.
            ComPtr<ID3D11Multithread> mt;
            if (SUCCEEDED(g.ctx.As(&mt))) mt->SetMultithreadProtected(TRUE);
            return true;
        }
    }
    if (err) *err = "no display adapter drives the game's monitor";
    return false;
}

bool DdaCapture::init(GpuDevice& g, std::string* err) {
    shutdown();
    HRESULT hr = g.output->DuplicateOutput(g.dev.Get(), &dup_);
    if (FAILED(hr)) {
        if (err) {
            char b[160];
            snprintf(b, sizeof b, "Desktop Duplication failed (0x%08lx)%s", (unsigned long)hr,
                     hr == E_ACCESSDENIED ? ": secure desktop/UAC active" :
                     hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE ? ": too many capture apps running" : "");
            *err = b;
        }
        dup_.Reset();
        return false;
    }
    DXGI_OUTDUPL_DESC d;
    dup_->GetDesc(&d);
    if (d.Rotation != DXGI_MODE_ROTATION_IDENTITY && d.Rotation != DXGI_MODE_ROTATION_UNSPECIFIED) {
        if (err) *err = "rotated displays are not supported yet";
        dup_.Reset();
        return false;
    }
    return true;
}

void DdaCapture::shutdown() {
    release();
    dup_.Reset();
}

int DdaCapture::acquire(UINT timeout_ms, ID3D11Texture2D** tex, int64_t* present_ns) {
    if (!dup_) return -1;
    release();
    DXGI_OUTDUPL_FRAME_INFO fi{};
    ComPtr<IDXGIResource> res;
    const HRESULT hr = dup_->AcquireNextFrame(timeout_ms, &fi, &res);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) return 0;
    if (FAILED(hr)) {
        dup_.Reset();
        return -1;
    }
    held_ = true;
    // LastPresentTime == 0: only the mouse pointer moved; no new image.
    if (fi.LastPresentTime.QuadPart == 0 || FAILED(res.As(&frame_))) {
        release();
        return 0;
    }
    if (fi.AccumulatedFrames > 1) missed_ += fi.AccumulatedFrames - 1;
    *tex = frame_.Get();
    *present_ns = qpc_to_ns(fi.LastPresentTime.QuadPart);
    return 1;
}

void DdaCapture::release() {
    frame_.Reset();
    if (held_ && dup_) dup_->ReleaseFrame();
    held_ = false;
}

}  // namespace afgw
