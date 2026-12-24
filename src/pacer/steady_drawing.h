// FlatlinePacer.dll: steady motion's work on the graphics card (1.97).
//
// Compare() finds how everything moved from the game's frame before to a new one; the
// graphics card does it while the frame before is still the one shown. Finish() says
// when it is done (it never waits), and Show() draws the newest compared frame moved on
// to the moment a refresh shows it. All on the presenter's thread; the shaders are
// compiled once per game, on one of their own.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>

#include <cstdint>

namespace flatline::motion {

struct SteadyConstants;

class SteadyDrawing {
public:
    ~SteadyDrawing() { Stop(); }
    // Called for every picture: starts making the shaders, and puts them to use once they are
    // ready. False: this graphics card can't (Direct3D feature level 11.0), or that failed.
    bool Start(ID3D11Device* device, ID3D11DeviceContext* context);
    void Stop();
    bool Ready() const { return m_made; }
    bool Failed() const { return m_failed; }
    int32_t Error() const { return m_error; }

    // The game's frames have this size and format from now on; forgets every frame when that is new.
    // The small copy that is compared has about this many rows. Fewer in the self-test, which has no graphics card.
    double smallHeight = 540;
    // `encoding`: 0 SDR, 1 scRGB, 2 HDR10; `peakNits`: the display's.
    bool Fit(UINT width, UINT height, DXGI_FORMAT format, int encoding, double peakNits);
    void Forget();           // The next frame follows no other.

    // A new frame: it is copied, so the texture is free again once the graphics card has done that.
    void Compare(ID3D11Texture2D* frame);
    bool Comparing() const { return m_comparing; }
    struct Result {
        bool done = false;   // The compared frame can be used now: Keep(true or false) is next.
        bool same = false;   // It is the frame before again.
        float follow = 0;    // 1: it continues the frame before; 0: a cut.
        bool torn = false;   // How it does is unclear (core::kTornMost).
    };
    Result Finish();
    // `keep`: it is the newest frame from now on. False: as if it never came. `asIs`: Show doesn't move it on.
    void Keep(bool keep, bool asIs = false);
    bool HasFrame() const { return m_frames > 0; }

    // The newest frame moved on by `advance` frame intervals; `split`: the left half as it is. Null: there is none.
    ID3D11ShaderResourceView* Show(float advance, bool split = false);

    // What the graphics card needs, in seconds (smoothed; 0: not measured yet).
    double compareSeconds = 0;
    double showSeconds = 0;

private:
    static constexpr int kLevels = 5;
    struct Image {
        ID3D11Texture2D* texture = nullptr;
        ID3D11ShaderResourceView* view = nullptr;
        ID3D11UnorderedAccessView* write = nullptr;
        ID3D11RenderTargetView* target = nullptr;
        void Release();
    };
    struct GrayImage {   // With its halves as mips.
        Image all;       // `view`: every mip.
        ID3D11ShaderResourceView* mip[kLevels]{};
        ID3D11UnorderedAccessView* write[kLevels]{};
        void Release();
    };
    // Times a span of work on the graphics card; read back later, without waiting.
    struct Stopwatch {
        ID3D11Query* disjoint = nullptr;
        ID3D11Query* start = nullptr;
        ID3D11Query* end = nullptr;
        bool running = false, waiting = false;
        void Make(ID3D11Device* device);
        void Release();
        void Begin(ID3D11DeviceContext* context);
        void End(ID3D11DeviceContext* context);
        void Read(ID3D11DeviceContext* context, double& seconds);
    };
    bool MakeShaders();
    bool Make(Image& image, UINT width, UINT height, DXGI_FORMAT format, UINT bind);
    bool MakeGray(GrayImage& image, UINT width, UINT height);
    void ReleaseImages();
    SteadyConstants Constants() const;   // What every pass needs: the sizes.
    void Set(ID3D11Buffer* buffer, const SteadyConstants& constants);
    // Runs a compute pass over `width` x `height` with 8 x 8 groups.
    void Run(ID3D11ComputeShader* shader, UINT width, UINT height, ID3D11UnorderedAccessView* const* out, UINT outs);
    bool Broken(HRESULT hr) { m_error = static_cast<int32_t>(hr); m_failed = true; return false; }

    ID3D11Device* m_dev = nullptr;
    ID3D11DeviceContext* m_ctx = nullptr;
    int32_t m_error = 0;
    bool m_failed = false;
    bool m_made = false;

    ID3D11ComputeShader* m_gray = nullptr;
    ID3D11ComputeShader* m_half = nullptr;
    ID3D11ComputeShader* m_match = nullptr;
    ID3D11ComputeShader* m_follow = nullptr;
    ID3D11ComputeShader* m_changed = nullptr;
    ID3D11ComputeShader* m_gather = nullptr;
    ID3D11ComputeShader* m_refine = nullptr;
    ID3D11ComputeShader* m_settle = nullptr;
    ID3D11ComputeShader* m_torn = nullptr;
    ID3D11ComputeShader* m_still = nullptr;
    ID3D11ComputeShader* m_land = nullptr;
    ID3D11VertexShader* m_vs = nullptr;
    ID3D11PixelShader* m_show = nullptr;
    ID3D11Buffer* m_constants = nullptr;       // Of the compute passes, and
    ID3D11Buffer* m_showConstants = nullptr;   // of the drawing: Wine misses a change to one buffer that both use.
    ID3D11SamplerState* m_smooth = nullptr;

    UINT m_width = 0, m_height = 0;
    DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;
    int m_encoding = 0;
    float m_linearScale = 0;
    UINT m_grayWidth = 0, m_grayHeight = 0, m_cellsWide = 0, m_cellsHigh = 0;
    float m_scale = 1;

    // The newest two frames (0 the newest) and the one being compared (2). The other
    // pairs: 0 belongs to the newest frame, 1 to the one being compared.
    Image m_frame[3];
    GrayImage m_grays[2];
    Image m_flow[2];
    Image m_stay[2];
    Image m_raw[kLevels];
    Image m_exact;
    Image m_blocks[2], m_followShare, m_tornShare, m_landing[3], m_out;
    ID3D11Texture2D* m_answer = nullptr;   // m_followShare and m_tornShare side by side, for the processor.
    bool m_asIs = false;                   // The newest frame isn't moved on.
    int m_frames = 0;
    bool m_comparing = false;
    bool m_alone = false;    // The frame being compared had none before it.
    Stopwatch m_compareWatch, m_showWatch;
};

} // namespace flatline::motion
