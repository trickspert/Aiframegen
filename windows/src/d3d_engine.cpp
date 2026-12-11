#include "d3d_engine.hpp"

#include <d3dcompiler.h>
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace afgw {

namespace {
const char kIngestHlsl[] =
#include "ingest.hlsl.inc"
    ;
const char kDownHlsl[] =
#include "down.hlsl.inc"
    ;
const char kSearchHlsl[] =
#include "search.hlsl.inc"
    ;
const char kMedianHlsl[] =
#include "median.hlsl.inc"
    ;
const char kSynthHlsl[] =
#include "synth.hlsl.inc"
    ;
const char kTprojHlsl[] =
#include "tproj.hlsl.inc"
    ;

// Constant blocks: identical to the Vulkan push constants (vk/src/engine.cpp).
// All members are 4-byte scalars, so HLSL cbuffer packing equals C layout.
struct PcIngest {
    int W, H, l0w, l0h, l0off, slot;
};
struct PcDown {
    int iw, ih, ioff, ow, oh, ooff;
};
struct PcSearch {
    int mode, lw, lh, gw, gh, offA, offB, inOff, pgw, pgh, outOff, radius;
    float lambda, mu, lambdaCap, step;
    int prevOff, keyOff, g0w, g0h, level, temporal;
    float temporalCap;
};
struct PcTproj {
    int mode, g0w, g0h, prevOff, keyOff;
};
struct PcMedian {
    int lw, lh, gw, gh, offA, offB, inOff, outOff;
    float slack;
    int accumulate;
    int statsBase;
};
struct PcSynth {
    int W, H, gw, gh, flowOff, slotA, slotB;
    float t, kappa, kappaCap, occLo, occHi, occMinSep, occMargin, sceneCut, sceneFloor;
    int debugTint;
    int statsBase;
    int sharp;
    int synthRadius;
    int ai;
    float aiGate;
};
constexpr UINT kCbBytes = 128;
static_assert(sizeof(PcSynth) <= kCbBytes && sizeof(PcSearch) <= kCbBytes, "constants exceed buffer");

UINT groups(int n) { return UINT((n + 7) / 8); }

uint64_t fnv1a(const void* p, size_t n, uint64_t h = 1469598103934665603ull) {
    const auto* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

using PFN_Compile = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT,
                                     UINT, ID3DBlob**, ID3DBlob**);

bool make_raw_buffer(ID3D11Device* dev, UINT bytes, ComPtr<ID3D11Buffer>& buf, ComPtr<ID3D11UnorderedAccessView>& uav) {
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = (bytes + 15) & ~15u;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    if (FAILED(dev->CreateBuffer(&bd, nullptr, &buf))) return false;
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
    ud.Format = DXGI_FORMAT_R32_TYPELESS;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = bd.ByteWidth / 4;
    ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    return SUCCEEDED(dev->CreateUnorderedAccessView(buf.Get(), &ud, &uav));
}
}  // namespace

bool compile_hlsl(const char* name, const char* src, const char* entry, const char* target, const std::wstring& cache_dir,
                  std::vector<uint8_t>& bytecode, std::string* err) {
    const size_t len = std::strlen(src);
    // IEEE strictness keeps float results close to the CPU reference (no fused
    // multiply-add reassociation), which the duplicate/occlusion thresholds rely on.
    const UINT flags = D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_IEEE_STRICTNESS;
    uint64_t h = fnv1a(src, len);
    h = fnv1a(target, std::strlen(target), h);
    h = fnv1a(&flags, sizeof(flags), h);
    std::wstring cachePath;
    if (!cache_dir.empty()) {
        wchar_t file[64];
        swprintf(file, 64, L"\\%S-%016llx.cso", name, (unsigned long long)h);
        cachePath = cache_dir + file;
        if (FILE* f = _wfopen(cachePath.c_str(), L"rb")) {
            fseek(f, 0, SEEK_END);
            const long n = ftell(f);
            fseek(f, 0, SEEK_SET);
            bytecode.resize(n > 0 ? size_t(n) : 0);
            const bool ok = n > 0 && fread(bytecode.data(), 1, bytecode.size(), f) == bytecode.size();
            fclose(f);
            if (ok) return true;
        }
    }
    static PFN_Compile compile = [] {
        HMODULE m = LoadLibraryW(L"d3dcompiler_47.dll");
        return m ? reinterpret_cast<PFN_Compile>(reinterpret_cast<void*>(GetProcAddress(m, "D3DCompile"))) : nullptr;
    }();
    if (!compile) {
        if (err) *err = "d3dcompiler_47.dll not found (Windows 8.1+ ships it)";
        return false;
    }
    ID3DBlob *code = nullptr, *msgs = nullptr;
    const HRESULT hr = compile(src, len, name, nullptr, nullptr, entry, target, flags, 0, &code, &msgs);
    if (FAILED(hr)) {
        if (err) {
            *err = std::string("shader ") + name + ": ";
            *err += msgs ? static_cast<const char*>(msgs->GetBufferPointer()) : "compile failed";
        }
        if (msgs) msgs->Release();
        if (code) code->Release();
        return false;
    }
    if (msgs) msgs->Release();
    const auto* p = static_cast<const uint8_t*>(code->GetBufferPointer());
    bytecode.assign(p, p + code->GetBufferSize());
    code->Release();
    if (!cachePath.empty()) {
        CreateDirectoryW(cache_dir.c_str(), nullptr);
        if (FILE* f = _wfopen(cachePath.c_str(), L"wb")) {
            fwrite(bytecode.data(), 1, bytecode.size(), f);
            fclose(f);
        }
    }
    return true;
}

bool D3DEngine::make_shader(const char* name, const char* src, const std::wstring& cache_dir, Shader& out, std::string* err) {
    std::vector<uint8_t> bc;
    if (!compile_hlsl(name, src, "main", "cs_5_0", cache_dir, bc, err)) return false;
    if (FAILED(dev_->CreateComputeShader(bc.data(), bc.size(), nullptr, &out.cs))) {
        if (err) *err = std::string("CreateComputeShader failed: ") + name;
        return false;
    }
    return true;
}

bool D3DEngine::init(ID3D11Device* dev, ID3D11DeviceContext* ctx, int width, int height, const afg::Params& p,
                     const std::wstring& cache_dir, std::string* err) {
    destroy();
    auto fail = [&](const char* m) {
        if (err && err->empty()) *err = m;
        destroy();
        return false;
    };
    if (width < 16 || height < 16) return fail("frame too small");
    dev_ = dev;
    ctx_ = ctx;
    W_ = width;
    H_ = height;
    p_ = p;
    levels_ = p.levels > 0 ? std::min(p.levels, afg::kMaxLevels) : afg::auto_levels(W_, H_);
    ldims_.clear(), gdims_.clear(), pyrOff_.clear(), flowOff_.clear();
    int pyrTotal = 0, flowTotal = 0;
    for (int l = 0; l < levels_; ++l) {
        ldims_.push_back(afg::level_dims(W_, H_, l));
        gdims_.push_back(afg::grid_dims(ldims_.back()));
        pyrOff_.push_back(pyrTotal);
        pyrTotal += ldims_.back().w * ldims_.back().h;
    }
    pyrSlot_ = pyrTotal;
    for (int l = 0; l < levels_; ++l)
        for (int k = 0; k < 2; ++k) {
            flowOff_.push_back(flowTotal);
            flowTotal += gdims_[l].w * gdims_[l].h;
        }
    for (int k = 0; k < 3; ++k) {  // subpel + final + temporal projection (L0 grid)
        flowOff_.push_back(flowTotal);
        flowTotal += gdims_[0].w * gdims_[0].h;
    }
    flowTotal_ = flowTotal;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = UINT(W_);
    td.Height = UINT(H_);
    td.MipLevels = 1;
    td.ArraySize = kRing;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    if (FAILED(dev_->CreateTexture2D(&td, nullptr, &ring_))) return fail("ring texture");
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = td.Format;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    sd.Texture2DArray.MipLevels = 1;
    sd.Texture2DArray.ArraySize = kRing;
    if (FAILED(dev_->CreateShaderResourceView(ring_.Get(), &sd, &ringSrv_))) return fail("ring SRV");
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
    ud.Format = td.Format;
    ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
    ud.Texture2DArray.ArraySize = kRing;
    if (FAILED(dev_->CreateUnorderedAccessView(ring_.Get(), &ud, &ringUav_))) return fail("ring UAV");

    td.ArraySize = 1;
    if (FAILED(dev_->CreateTexture2D(&td, nullptr, &out_))) return fail("output texture");
    if (FAILED(dev_->CreateShaderResourceView(out_.Get(), nullptr, &outSrv_))) return fail("output SRV");
    if (FAILED(dev_->CreateUnorderedAccessView(out_.Get(), nullptr, &outUav_))) return fail("output UAV");

    if (!make_raw_buffer(dev_, UINT(pyrSlot_) * kRing * 4, pyr_, pyrUav_)) return fail("pyramid buffer");
    if (!make_raw_buffer(dev_, UINT(flowTotal_) * 16 * kPairs, flow_, flowUav_)) return fail("flow buffer");
    if (!make_raw_buffer(dev_, kStatsWords * 4 * kPairs, stats_, statsUav_)) return fail("stats buffer");
    for (auto& s : statsStaging_) {
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = kStatsWords * 4;
        bd.Usage = D3D11_USAGE_STAGING;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev_->CreateBuffer(&bd, nullptr, &s))) return fail("stats staging");
    }
    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = kCbBytes;
    cbd.Usage = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(dev_->CreateBuffer(&cbd, nullptr, &cb_))) return fail("constant buffer");

    if (!make_shader("ingest", kIngestHlsl, cache_dir, ingest_, err) || !make_shader("down", kDownHlsl, cache_dir, down_, err) ||
        !make_shader("search", kSearchHlsl, cache_dir, search_, err) ||
        !make_shader("median", kMedianHlsl, cache_dir, median_, err) || !make_shader("synth", kSynthHlsl, cache_dir, synth_, err) ||
        !make_shader("tproj", kTprojHlsl, cache_dir, tproj_, err))
        return fail("shader compile");
    const UINT zero[4] = {0, 0, 0, 0};
    ctx_->ClearUnorderedAccessViewUint(statsUav_.Get(), zero);
    return true;
}

void D3DEngine::destroy() {
    if (ctx_) {
        ID3D11UnorderedAccessView* nu[5] = {};
        ID3D11ShaderResourceView* ns[2] = {};
        ctx_->CSSetUnorderedAccessViews(1, 5, nu, nullptr);
        ctx_->CSSetShaderResources(0, 2, ns);
    }
    for (Shader* s : {&ingest_, &down_, &search_, &median_, &synth_, &tproj_}) s->cs.Reset();
    ring_.Reset(), out_.Reset(), upload_.Reset();
    ringSrv_.Reset(), outSrv_.Reset(), uploadSrv_.Reset(), ringUav_.Reset(), outUav_.Reset();
    pyr_.Reset(), flow_.Reset(), stats_.Reset(), cb_.Reset();
    pyrUav_.Reset(), flowUav_.Reset(), statsUav_.Reset();
    for (int i = 0; i < kPairs; ++i) statsStaging_[i].Reset(), statsPending_[i] = false;
    dev_ = nullptr;
    ctx_ = nullptr;
}

void D3DEngine::bind(bool ingest, ID3D11ShaderResourceView* src) {
    // UAVs first: binding a resource as UAV unbinds its SRVs, and an SRV bind is
    // refused while the resource is a bound UAV. The ring is a UAV only in ingest.
    ID3D11UnorderedAccessView* u[5] = {pyrUav_.Get(), flowUav_.Get(), statsUav_.Get(), outUav_.Get(),
                                       ingest ? ringUav_.Get() : nullptr};
    if (ingest) u[3] = nullptr;
    ctx_->CSSetUnorderedAccessViews(1, 5, u, nullptr);
    ID3D11ShaderResourceView* s[2] = {ingest ? nullptr : ringSrv_.Get(), src};
    ctx_->CSSetShaderResources(0, 2, s);
    ID3D11Buffer* cb = cb_.Get();
    ctx_->CSSetConstantBuffers(0, 1, &cb);
}

void D3DEngine::dispatch(const Shader& s, const void* pc, size_t bytes, int nx, int ny) {
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ctx_->Map(cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        std::memset(m.pData, 0, kCbBytes);
        std::memcpy(m.pData, pc, bytes);
        ctx_->Unmap(cb_.Get(), 0);
    }
    ctx_->CSSetShader(s.cs.Get(), nullptr, 0);
    // D3D11 orders dependent UAV dispatches itself: no explicit barriers needed.
    ctx_->Dispatch(groups(nx), groups(ny), 1);
}

void D3DEngine::ingest(ID3D11ShaderResourceView* src, int slot) {
    bind(true, src);
    PcIngest pi{W_, H_, ldims_[0].w, ldims_[0].h, pyr(slot, 0), slot};
    dispatch(ingest_, &pi, sizeof(pi), (W_ + 1) / 2, (H_ + 1) / 2);
    bind(false, nullptr);
    for (int l = 1; l < levels_; ++l) {
        PcDown pd{ldims_[l - 1].w, ldims_[l - 1].h, pyr(slot, l - 1), ldims_[l].w, ldims_[l].h, pyr(slot, l)};
        dispatch(down_, &pd, sizeof(pd), ldims_[l].w, ldims_[l].h);
    }
}

void D3DEngine::estimate(int a, int b, int pair, int prevPair) {
    const int sb = pair * kStatsWords;
    // Clear this pair's stats words (UpdateSubresource with a box on a raw buffer).
    const uint32_t zeros[kStatsWords] = {};
    D3D11_BOX box{UINT(sb * 4), 0, 0, UINT((sb + kStatsWords) * 4), 1, 1};
    ctx_->UpdateSubresource(stats_.Get(), 0, &box, zeros, 0, 0);
    bind(false, nullptr);
    const int n = levels_, c = n - 1;
    auto median = [&](int l, int in, int out, int acc) {
        PcMedian pm{ldims_[l].w, ldims_[l].h, gdims_[l].w, gdims_[l].h, pyr(a, l), pyr(b, l), in, out, p_.median_slack, acc, sb};
        dispatch(median_, &pm, sizeof(pm), gdims_[l].w, gdims_[l].h);
    };
    PcSearch s{};
    s.lambda = p_.lambda;
    s.mu = p_.mu;
    s.radius = p_.coarse_radius;
    s.lambdaCap = p_.lambda_cap;
    s.step = 0.5f;
    s.g0w = gdims_[0].w, s.g0h = gdims_[0].h;
    s.temporalCap = p_.temporal_cap;
    if (p_.temporal && prevPair >= 0 && prevPair < kPairs && prevPair != pair && n > 1) {
        PcTproj t{0, s.g0w, s.g0h, fl(prevPair, 2 * n + 1), fl(pair, 2 * n + 2)};
        const int cnt = s.g0w * s.g0h;
        for (int m = 0; m < 3; ++m) {
            t.mode = m;
            D3D11_MAPPED_SUBRESOURCE mp;
            if (SUCCEEDED(ctx_->Map(cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mp))) {
                std::memset(mp.pData, 0, kCbBytes);
                std::memcpy(mp.pData, &t, sizeof t);
                ctx_->Unmap(cb_.Get(), 0);
            }
            ctx_->CSSetShader(tproj_.cs.Get(), nullptr, 0);
            ctx_->Dispatch(UINT((cnt + 63) / 64), 1, 1);
        }
        s.temporal = 1;
        s.prevOff = t.prevOff;
        s.keyOff = t.keyOff;
    }
    s.mode = 0;
    s.lw = ldims_[c].w, s.lh = ldims_[c].h, s.gw = gdims_[c].w, s.gh = gdims_[c].h;
    s.offA = pyr(a, c), s.offB = pyr(b, c), s.outOff = fl(pair, 2 * c);
    dispatch(search_, &s, sizeof(s), s.gw, s.gh);
    median(c, fl(pair, 2 * c), fl(pair, 2 * c + 1), 0);
    for (int l = c - 1; l >= 0; --l) {
        s.mode = 1;
        s.level = l;
        s.radius = std::max(1, p_.local_radius);
        s.lw = ldims_[l].w, s.lh = ldims_[l].h, s.gw = gdims_[l].w, s.gh = gdims_[l].h;
        s.offA = pyr(a, l), s.offB = pyr(b, l);
        s.inOff = fl(pair, 2 * (l + 1) + 1), s.pgw = gdims_[l + 1].w, s.pgh = gdims_[l + 1].h;
        s.outOff = fl(pair, 2 * l);
        dispatch(search_, &s, sizeof(s), s.gw, s.gh);
        median(l, fl(pair, 2 * l), fl(pair, 2 * l + 1), 0);
    }
    s.mode = 2;
    s.lw = ldims_[0].w, s.lh = ldims_[0].h, s.gw = gdims_[0].w, s.gh = gdims_[0].h;
    s.offA = pyr(a, 0), s.offB = pyr(b, 0), s.inOff = fl(pair, 1), s.outOff = fl(pair, 2 * n);
    s.temporal = 0;
    dispatch(search_, &s, sizeof(s), s.gw, s.gh);
    int last = fl(pair, 2 * n);
    if (p_.qpel) {
        s.step = 0.25f;
        s.inOff = last, s.outOff = fl(pair, 0);
        dispatch(search_, &s, sizeof(s), s.gw, s.gh);
        last = s.outOff;
    }
    median(0, last, fl(pair, 2 * n + 1), 1);

    D3D11_BOX sbox{UINT(sb * 4), 0, 0, UINT((sb + kStatsWords) * 4), 1, 1};
    ctx_->CopySubresourceRegion(statsStaging_[pair].Get(), 0, 0, 0, 0, stats_.Get(), 0, &sbox);
    statsPending_[pair] = true;
}

void D3DEngine::synth(int a, int b, float t, bool tint, int pair) {
    bind(false, nullptr);
    PcSynth ps{W_, H_, gdims_[0].w, gdims_[0].h, fl(pair, 2 * levels_ + 1), a, b, t,
               p_.kappa, p_.kappa_cap, p_.occ_lo, p_.occ_hi, p_.occ_min_sep, p_.occ_margin, p_.scene_cut, p_.scene_floor,
               tint ? 1 : 0, pair * kStatsWords, p_.sharp, p_.synth_radius, p_.ai, p_.ai_gate};
    dispatch(synth_, &ps, sizeof(ps), W_, H_);
    // Release the UAV so the presenter can sample `out`.
    ID3D11UnorderedAccessView* nu[5] = {};
    ctx_->CSSetUnorderedAccessViews(1, 5, nu, nullptr);
}

D3DEngine::Stats D3DEngine::read_stats(int pair, bool wait) {
    Stats s;
    if (!statsPending_[pair] && !wait) return s;
    D3D11_MAPPED_SUBRESOURCE m;
    HRESULT hr;
    while ((hr = ctx_->Map(statsStaging_[pair].Get(), 0, D3D11_MAP_READ, wait ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &m)) ==
           DXGI_ERROR_WAS_STILL_DRAWING) {
        if (!wait) return s;
    }
    if (FAILED(hr)) return s;
    const auto* w = static_cast<const uint32_t*>(m.pData);
    s.blocks = w[2];
    const float nb = float(w[2] ? w[2] : 1);
    s.mean_cost = float(w[0]) * 1e-5f / nb;
    s.scene_score = float(w[1]) * 1e-4f / nb;
    s.mean_zcost = float(w[3]) * 1e-5f / nb;
    s.max_zcost = float(w[4]) * 1e-5f;
    s.valid = true;
    ctx_->Unmap(statsStaging_[pair].Get(), 0);
    statsPending_[pair] = false;
    return s;
}

// ------------------------------------------------------------ sync helpers ---

bool D3DEngine::upload(int slot, const afg::ImageRGBA8& img) {
    if (img.w != W_ || img.h != H_ || slot < 0 || slot >= kRing) return false;
    if (!upload_) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = UINT(W_);
        td.Height = UINT(H_);
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev_->CreateTexture2D(&td, nullptr, &upload_))) return false;
        if (FAILED(dev_->CreateShaderResourceView(upload_.Get(), nullptr, &uploadSrv_))) return false;
    }
    ctx_->UpdateSubresource(upload_.Get(), 0, nullptr, img.px.data(), UINT(W_) * 4, 0);
    ingest(uploadSrv_.Get(), slot);
    return true;
}

static bool read_texture(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* src, int W, int H,
                         afg::ImageRGBA8& out) {
    D3D11_TEXTURE2D_DESC td;
    src->GetDesc(&td);
    td.ArraySize = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    td.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> st;
    if (FAILED(dev->CreateTexture2D(&td, nullptr, &st))) return false;
    ctx->CopyResource(st.Get(), src);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ctx->Map(st.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    out = afg::ImageRGBA8(W, H);
    for (int y = 0; y < H; ++y)
        std::memcpy(&out.px[size_t(y) * W * 4], static_cast<const uint8_t*>(m.pData) + size_t(y) * m.RowPitch, size_t(W) * 4);
    ctx->Unmap(st.Get(), 0);
    return true;
}

bool D3DEngine::download_output(afg::ImageRGBA8& out) { return read_texture(dev_, ctx_, out_.Get(), W_, H_, out); }

bool D3DEngine::download_flow(afg::FlowField& f) {
    const int gw = gdims_[0].w, gh = gdims_[0].h;
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = UINT(gw * gh * 16);
    bd.Usage = D3D11_USAGE_STAGING;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Buffer> st;
    if (FAILED(dev_->CreateBuffer(&bd, nullptr, &st))) return false;
    const UINT off = UINT(fl(0, 2 * levels_ + 1)) * 16;
    D3D11_BOX box{off, 0, 0, off + bd.ByteWidth, 1, 1};
    ctx_->CopySubresourceRegion(st.Get(), 0, 0, 0, 0, flow_.Get(), 0, &box);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ctx_->Map(st.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    f = afg::FlowField(gw, gh);
    const float* v = static_cast<const float*>(m.pData);
    for (int i = 0; i < gw * gh; ++i) {
        f.u[i] = {v[4 * i], v[4 * i + 1]};
        f.cost[i] = v[4 * i + 2];
        f.zcost[i] = v[4 * i + 3];
    }
    ctx_->Unmap(st.Get(), 0);
    return true;
}

}  // namespace afgw
