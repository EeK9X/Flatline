// Steady motion's shaders on a real Direct3D 11 device (Windows' software one on CI)
// against the same math on the processor (tests/advance_cpu.h): both have to draw the
// same pictures. Also times them. Windows only; run by CTest.
#include <windows.h>
#include <d3d11.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "advance_scenes.h"
#include "pacer/split_marks.h"
#include "pacer/steady_drawing.h"

using namespace advancescene;

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "[ PASS ]" : "[ FAIL ]", what);
    if (!ok) ++g_failures;
}

ID3D11Texture2D* Upload(ID3D11Device* device, const Picture& p) {
    std::vector<uint8_t> bytes(static_cast<size_t>(p.width) * p.height * 4);
    for (size_t i = 0; i < p.px.size(); ++i) {
        const float c[4]{p.px[i].x, p.px[i].y, p.px[i].z, 1};
        for (int k = 0; k < 4; ++k) bytes[i * 4 + k] = static_cast<uint8_t>(std::lround(c[k] * 255));
    }
    D3D11_TEXTURE2D_DESC d{};
    d.Width = static_cast<UINT>(p.width); d.Height = static_cast<UINT>(p.height); d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA data{bytes.data(), static_cast<UINT>(p.width) * 4, 0};
    ID3D11Texture2D* texture = nullptr;
    device->CreateTexture2D(&d, &data, &texture);
    return texture;
}

Picture Download(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11ShaderResourceView* view) {
    ID3D11Resource* resource = nullptr;
    view->GetResource(&resource);
    D3D11_TEXTURE2D_DESC d{};
    static_cast<ID3D11Texture2D*>(resource)->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* copy = nullptr;
    device->CreateTexture2D(&d, nullptr, &copy);
    context->CopyResource(copy, resource);
    Picture out(static_cast<int>(d.Width), static_cast<int>(d.Height));
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(context->Map(copy, 0, D3D11_MAP_READ, 0, &m))) {
        for (int y = 0; y < out.height; ++y) {
            const auto* row = static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch;
            for (int x = 0; x < out.width; ++x) out.At(x, y) = float3(row[x * 4] / 255.0f, row[x * 4 + 1] / 255.0f, row[x * 4 + 2] / 255.0f);
        }
        context->Unmap(copy, 0);
    }
    copy->Release();
    resource->Release();
    return out;
}

} // namespace

int main(int argc, char** argv) {
    // "hardware [height]": times it on this PC's graphics card.
    const bool hardware = argc > 1 && strcmp(argv[1], "hardware") == 0;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    const D3D_FEATURE_LEVEL want = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(nullptr, hardware ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP, nullptr, 0, &want, 1, D3D11_SDK_VERSION, &device, nullptr, &context);
    if (FAILED(hr)) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &want, 1, D3D11_SDK_VERSION, &device, nullptr, &context);
    if (FAILED(hr)) { printf("No Direct3D 11 device: 0x%08lx\n", static_cast<unsigned long>(hr)); return 1; }

    flatline::motion::SteadyDrawing drawing;
    const ULONGLONG began = GetTickCount64();
    while (drawing.Start(device, context) && !drawing.Ready()) Sleep(5);
    printf("  shaders made in %llu ms\n", GetTickCount64() - began);
    Check(drawing.Ready(), "the shaders compile");
    if (!drawing.Ready()) { printf("  0x%08x\n", static_cast<unsigned>(drawing.Error())); return 1; }

    Street scene;
    if (argc > 2) { scene.height = atoi(argv[2]); scene.width = scene.height * 16 / 9; }
    drawing.smallHeight = hardware ? 540 : 90;   // Half the size, as at 1080p: every pass runs.
    Check(drawing.Fit(static_cast<UINT>(scene.width), static_cast<UINT>(scene.height), DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0), "the images are made");
    advancecpu::Advance processor;
    processor.smallHeight = drawing.smallHeight;
    using Result = flatline::motion::SteadyDrawing::Result;
    const auto play = [&](const Picture& p) {
        ID3D11Texture2D* texture = Upload(device, p);
        drawing.Compare(texture);
        texture->Release();
        Result r;
        while (!(r = drawing.Finish()).done && !drawing.Failed()) Sleep(0);
        return r;
    };
    Picture now;
    for (int f = 0; f <= 9; ++f) {
        now = scene.Draw(1 + f / 60.0);
        const Result r = play(now);
        drawing.Keep(true);
        processor.Frame(now);
        if (f == 9) {
            Check(!r.same, "a new frame is not taken for a repeat");
            Check(r.follow > 0.99f, "it follows the one before");
        }
    }
    for (float advance : {0.0f, 0.4f, 0.8f, -0.3f}) {
        const Picture ours = Download(device, context, drawing.Show(advance)), theirs = processor.Show(advance);
        const Picture truth = scene.Draw(1 + (9 + advance) / 60.0);
        const double same = Closeness(ours, theirs, Whole(ours)), good = Closeness(ours, truth, Whole(ours)), wanted = Closeness(theirs, truth, Whole(ours));
        printf("  %.1f of a frame on: %.1f dB from the processor's picture; from the true one %.1f dB (processor %.1f)\n", static_cast<double>(advance), same, good, wanted);
        Check(good > wanted - 1, "the graphics card's picture is as good as the processor's");
        if (advance == 0) Check(Same(ours, now, Whole(now)), "on its own refresh a frame is shown bit for bit");
    }
    {
        const Result r = play(now);
        Check(r.same, "a repeated frame is seen");
        drawing.Keep(false);
        const Picture shown = Download(device, context, drawing.Show(0.4f)), kept = processor.Show(0.4f);
        Check(Closeness(shown, kept, Whole(kept)) > 38, "and left out");
    }
    {
        Street other = scene;
        other.look = 100;
        now = other.Draw(3);
        const Result r = play(now);
        Check(r.follow < 0.01f, "a cut is seen");
        drawing.Keep(true);
        Check(Same(Download(device, context, drawing.Show(0.6f)), now, Whole(now)), "and shown as it is");
    }
    {
        const Bars bars{192, 128, 6, 48};
        drawing.smallHeight = 540;
        Check(drawing.Fit(192, 128, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0), "images of another size are made");
        double x = 0;
        Result r;
        for (int f = 0; f < 8; ++f) {
            r = play(bars.Draw(x += 4));
            drawing.Keep(true);
        }
        Check(!r.torn, "bars that move evenly are moved on");
        now = bars.Draw(x += 16);
        for (float3& c : now.px) c = float3(std::round(c.x * 255) / 255, std::round(c.y * 255) / 255, std::round(c.z * 255) / 255);   // 8 bits a color.
        r = play(now);
        Check(r.torn, "a picture torn by a hitch is seen");
        drawing.Keep(true, r.torn);
        Check(Same(Download(device, context, drawing.Show(0.6f)), now, Whole(now)), "and shown as it is");
        for (int f = 0; f < 3; ++f) {
            r = play(bars.Draw(x += 4));
            drawing.Keep(true);
        }
        Check(!r.torn, "and it goes on from there");
        Check(!Same(Download(device, context, drawing.Show(0.6f)), Download(device, context, drawing.Show(0)), Box{0, 0, 192, 128}), "moved on again");
        drawing.smallHeight = hardware ? 540 : 90;
        Check(drawing.Fit(static_cast<UINT>(scene.width), static_cast<UINT>(scene.height), DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0), "and back");
    }
    for (const auto kind : {PixelMenu::Highlight, PixelMenu::Text, PixelMenu::Fighter}) {
        // Steps of pixel art: nothing is known after a new size, then how much of a motion to carry on is kept from frame to frame.
        PixelMenu menu;
        menu.kind = kind;
        menu.glides = kind == PixelMenu::Text;
        constexpr int kWidth = PixelMenu::kWide * PixelMenu::kPixel, kHeight = PixelMenu::kHigh * PixelMenu::kPixel;
        drawing.Fit(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0);
        drawing.smallHeight = 540;
        Check(drawing.Fit(kWidth, kHeight, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0), "images for a pixel art menu are made");
        advancecpu::Advance steps;
        double least = 120;
        for (int f = 0; f <= 41; ++f) {
            now = menu.Draw(f);
            play(now);
            drawing.Keep(true);
            steps.Frame(now);
            if (f == 9 || f == 17 || f == 20 || f == 21 || f == 41) {
                const Picture ours = Download(device, context, drawing.Show(0.6f));
                least = std::min(least, Closeness(ours, steps.Show(0.6f), Whole(ours)));
            }
        }
        printf("  menu %d: %.1f dB from the processor's picture\n", static_cast<int>(kind), least);
        Check(least > 38, "its steps come out as on the processor");
    }
    drawing.smallHeight = hardware ? 540 : 90;
    Check(drawing.Fit(static_cast<UINT>(scene.width), static_cast<UINT>(scene.height), DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0), "and back to the street");
    for (const int height : {720, 2160}) {
        // Split screen's marks: a white line, and text inside a darker box on each side of it.
        const auto line = flatline::motion::SplitLine(height);
        Check(line.height == height && line.pixels[static_cast<size_t>(line.width / 2)] == 0xFFFFFFFFu, "split screen's line is white");
        const auto labels = flatline::motion::SplitLabels(height, L"Off", L"Display check: 12 s left");
        int ink[2]{}, box[2]{};
        for (size_t i = 0; i < labels.pixels.size(); ++i) {
            const int side = static_cast<int>(i) % labels.width < labels.width / 2 ? 0 : 1;
            const uint32_t c = labels.pixels[i];
            if ((c & 0xFF) > 200) ++ink[side];
            else if (c >> 24 > 200 && (c & 0xFF) < 40) ++box[side];
        }
        printf("  labels at %d: %d x %d, text %d and %d\n", height, labels.width, labels.height, ink[0], ink[1]);
        Check(ink[0] > 20 && ink[1] > 3 * ink[0] && box[0] > 2 * ink[0] && box[1] > ink[1], "and has a label on each side");
    }
    if (hardware) {
        std::vector<ID3D11Texture2D*> frames;
        for (int f = 0; f < 8; ++f) frames.push_back(Upload(device, scene.Draw(1 + f / 60.0)));
        drawing.compareSeconds = drawing.showSeconds = 0;
        for (int f = 0; f < 60; ++f) {
            drawing.Compare(frames[static_cast<size_t>(f) % frames.size()]);
            while (!drawing.Finish().done) Sleep(0);
            drawing.Keep(true);
            for (int i = 0; i < 2; ++i) { drawing.Show(0.5f); context->Flush(); Sleep(2); }
        }
        printf("  %d x %d: comparing %.2f ms, drawing %.2f ms\n", scene.width, scene.height, drawing.compareSeconds * 1000, drawing.showSeconds * 1000);
        for (auto* t : frames) t->Release();
    }
    drawing.Stop();
    context->Release();
    device->Release();
    printf("%s\n", g_failures ? "FAILED" : "passed");
    return g_failures ? 1 : 0;
}
