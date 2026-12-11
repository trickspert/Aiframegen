// Frame generation engine on Direct3D 11 compute (cs_5_0): the Windows twin of
// vkx::FrameGenEngine. Same shaders (GLSL -> SPIR-V -> HLSL via SPIRV-Cross),
// same buffer layout, same dispatch sequence, so the CPU reference in core/ is
// the ground truth for both. Runs on any D3D11 GPU, including Intel/AMD
// integrated graphics, and on WARP (CPU rasterizer) when there is no GPU.
//
// Register layout (see cmake/gen_hlsl.py):
//   t0 ring (Texture2DArray)  t1 src (Texture2D)  b0 constants
//   u1 pyramid  u2 flow  u3 stats  u4 out  u5 ring (UAV, ingest only)
#pragma once
#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <vector>

#include "afg/framegen.hpp"
#include "afg/neural_look.hpp"
#include "afg/params.hpp"
#include "afg/post.hpp"

namespace afgw {

using Microsoft::WRL::ComPtr;

class D3DEngine {
public:
    static constexpr int kRing = 4;   // must match afg::FrameStore::kSlots
    static constexpr int kPairs = 3;  // must match afg::FrameStore::kPairs
    static constexpr int kStatsWords = 16;

    struct Stats {
        float mean_cost = 0, scene_score = 0, mean_zcost = 0, max_zcost = 0;
        uint32_t blocks = 0;
        bool valid = false;
    };

    // `cache_dir` (optional) stores compiled shader bytecode between runs.
    bool init(ID3D11Device* dev, ID3D11DeviceContext* ctx, int width, int height, const afg::Params& p,
              const std::wstring& cache_dir, std::string* err);
    void destroy();

    // Copy a W x H RGBA/BGRA source (SRV) into ring slot + luma pyramid.
    void ingest(ID3D11ShaderResourceView* src, int slot);
    // Motion between slots a (earlier) and b (later) into `pair`; queues a
    // stats copy that read_stats() returns once the GPU is done.
    // prevPair: pair whose motion ends at slot a (temporal predictors), or -1.
    void estimate(int a, int b, int pair, int prevPair = -1);
    void synth(int a, int b, float t, bool tint, int pair);
    // wait=false returns valid=false while the GPU has not finished.
    Stats read_stats(int pair, bool wait);

    ID3D11ShaderResourceView* out_srv() const { return outSrv_.Get(); }
    ID3D11ShaderResourceView* ring_srv() const { return ringSrv_.Get(); }
    ID3D11Texture2D* out_tex() const { return out_.Get(); }
    int width() const { return W_; }
    int height() const { return H_; }
    const afg::Params& params() const { return p_; }
    void set_occlusion(float lo, float hi) { p_.occ_lo = lo, p_.occ_hi = hi; }
    void set_params(const afg::Params& p) { p_ = p; }

    // ---- Post passes (Aero SR, looks, AI realism), same as vkx::FrameGenEngine ----
    // Output size of the post passes (screen size with Aero SR, engine size otherwise).
    bool ensure_final(int w, int h);
    // Swap the AI realism network (phone or XL size). The model must outlive the engine.
    bool load_neural(const afg::nl::Model& m);
    // From ring layer srcLayer, or from the generated frame when srcLayer < 0, into final.
    // history > 0 blends the look / neural grids with the previous frame's (steady look).
    void post(int srcLayer, const afg::PostParams& p, float history);
    ID3D11ShaderResourceView* final_srv() const { return finalSrv_.Get(); }
    int final_width() const { return finalW_; }
    int final_height() const { return finalH_; }
    bool download_final(afg::ImageRGBA8& out);

    // Synchronous helpers (self-test).
    bool upload(int slot, const afg::ImageRGBA8& img);
    bool download_output(afg::ImageRGBA8& out);
    bool download_flow(afg::FlowField& f);

private:
    struct Shader {
        ComPtr<ID3D11ComputeShader> cs;
    };
    ID3D11Device* dev_ = nullptr;
    ID3D11DeviceContext* ctx_ = nullptr;
    int W_ = 0, H_ = 0, levels_ = 0;
    afg::Params p_;
    std::vector<afg::Dims> ldims_, gdims_;
    std::vector<int> pyrOff_, flowOff_;
    int pyrSlot_ = 0, flowTotal_ = 0;

    ComPtr<ID3D11Texture2D> ring_, out_, upload_;
    ComPtr<ID3D11ShaderResourceView> ringSrv_, outSrv_, uploadSrv_;
    ComPtr<ID3D11UnorderedAccessView> ringUav_, outUav_;
    ComPtr<ID3D11Buffer> pyr_, flow_, stats_, cb_;
    ComPtr<ID3D11UnorderedAccessView> pyrUav_, flowUav_, statsUav_;
    ComPtr<ID3D11Buffer> statsStaging_[kPairs];
    bool statsPending_[kPairs] = {};
    Shader ingest_, down_, search_, median_, synth_, tproj_;
    Shader postReduce_, post_, nlInput_, nlConv_, nlFc_;
    ComPtr<ID3D11Texture2D> final_;
    ComPtr<ID3D11ShaderResourceView> finalSrv_;
    ComPtr<ID3D11UnorderedAccessView> finalUav_;
    ComPtr<ID3D11Buffer> postBuf_, nl_;
    ComPtr<ID3D11UnorderedAccessView> postUav_, nlUav_;
    int finalW_ = 0, finalH_ = 0, postGw_ = 0, postGh_ = 0;
    const afg::nl::Model* nlModel_ = nullptr;
    int nlScratch_ = 0, nlTotal_ = 0, nlGridOff_ = 0, nlGw_ = 1, nlGh_ = 1;
    void bind_post();
    void dispatch3(const Shader& s, const void* pc, size_t bytes, UINT gx, UINT gy, UINT gz);
    void neural(int srcLayer, float history);

    bool make_shader(const char* name, const char* src, const std::wstring& cache_dir, Shader& out, std::string* err);
    void bind(bool ingest, ID3D11ShaderResourceView* src);
    void dispatch(const Shader& s, const void* pc, size_t bytes, int nx, int ny);
    int pyr(int slot, int level) const { return slot * pyrSlot_ + pyrOff_[level]; }
    int fl(int pair, int region) const { return pair * flowTotal_ + flowOff_[region]; }
};

// Compile HLSL with d3dcompiler_47.dll (loaded at runtime; ships with Windows
// 8.1+). Cached by source hash under cache_dir when given.
bool compile_hlsl(const char* name, const char* src, const char* entry, const char* target, const std::wstring& cache_dir,
                  std::vector<uint8_t>& bytecode, std::string* err);

}  // namespace afgw
