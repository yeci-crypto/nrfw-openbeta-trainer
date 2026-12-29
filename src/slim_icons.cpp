// ============================================================================
// Embedded PNG atlas loader for slim minimap icons. Uses Win32 WIC to decode
// RCDATA resource 202 into a 32bpp PBGRA top-down DIB, then AlphaBlend per cell.
// No external files, no new DLL dependencies beyond the existing WIC/msimg32.
// ============================================================================
#include "slim_icons.hpp"

#include <objbase.h>
#include <wincodec.h>
#include <algorithm>

namespace nrfw::slim {
namespace {

constexpr int kCell = 32;
constexpr int kCols = 8;
constexpr WORD kAtlasResId = 202;

struct Atlas {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ old = nullptr;
    int width = 0, height = 0;
    bool loaded = false;
};

Atlas& State() {
    static Atlas atlas;
    return atlas;
}

bool DecodePngToDib(const uint8_t* data, DWORD size, HBITMAP& outBmp, int& outW, int& outH) {
    outBmp = nullptr;
    outW = outH = 0;
    if (!data || size == 0) return false;

    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool comOwned = SUCCEEDED(hrCom);
    IWICImagingFactory* factory = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;
    bool ok = false;

    do {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                    CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) || !factory) break;
        if (FAILED(factory->CreateStream(&stream)) || !stream) break;
        if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data), size))) break;
        if (FAILED(factory->CreateDecoderFromStream(stream, nullptr,
                                                    WICDecodeMetadataCacheOnDemand, &decoder)) || !decoder) break;
        if (FAILED(decoder->GetFrame(0, &frame)) || !frame) break;
        if (FAILED(factory->CreateFormatConverter(&converter)) || !converter) break;
        if (FAILED(converter->Initialize(frame, GUID_WICPixelFormat32bppPBGRA,
                                         WICBitmapDitherTypeNone, nullptr, 0.0,
                                         WICBitmapPaletteTypeCustom))) break;

        UINT w = 0, h = 0;
        if (FAILED(converter->GetSize(&w, &h)) || w == 0 || h == 0 || w > 4096 || h > 4096) break;

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = static_cast<LONG>(w);
        bmi.bmiHeader.biHeight = -static_cast<LONG>(h); // top-down, matching WIC scanlines
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* pixels = nullptr;
        HBITMAP bmp = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (!bmp || !pixels) { if (bmp) DeleteObject(bmp); break; }
        const UINT stride = w * 4;
        if (FAILED(converter->CopyPixels(nullptr, stride, stride * h, static_cast<BYTE*>(pixels)))) {
            DeleteObject(bmp);
            break;
        }
        outBmp = bmp;
        outW = static_cast<int>(w);
        outH = static_cast<int>(h);
        ok = true;
    } while (false);

    if (converter) converter->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (stream) stream->Release();
    if (factory) factory->Release();
    if (comOwned) CoUninitialize();
    return ok;
}

} // namespace

bool EnsureSlimIconsLoaded() {
    Atlas& a = State();
    if (a.loaded) return true;

    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(kAtlasResId), RT_RCDATA);
    HGLOBAL mem = res ? LoadResource(nullptr, res) : nullptr;
    const uint8_t* data = mem ? static_cast<const uint8_t*>(LockResource(mem)) : nullptr;
    const DWORD size = res ? SizeofResource(nullptr, res) : 0;
    if (!data || size == 0) return false;

    HBITMAP bmp = nullptr;
    int w = 0, h = 0;
    if (!DecodePngToDib(data, size, bmp, w, h)) return false;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) { DeleteObject(bmp); return false; }
    a.old = SelectObject(dc, bmp);
    a.dc = dc;
    a.bmp = bmp;
    a.width = w;
    a.height = h;
    a.loaded = true;
    return true;
}

void DrawSlimIcon(HDC dc, int cx, int cy, int size, SlimIconId id) {
    if (!dc || size <= 0 || static_cast<uint8_t>(id) >= static_cast<uint8_t>(SlimIconId::Count)) return;
    if (!EnsureSlimIconsLoaded()) return;
    const Atlas& a = State();
    const int idx = static_cast<int>(id);
    const int sx = (idx % kCols) * kCell;
    const int sy = (idx / kCols) * kCell;
    if (sx + kCell > a.width || sy + kCell > a.height) return;

    const int half = size / 2;
    const int dstW = size, dstH = size;
    const int dstX = cx - half, dstY = cy - half;
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;
    AlphaBlend(dc, dstX, dstY, dstW, dstH, a.dc, sx, sy, kCell, kCell, bf);
}

} // namespace nrfw::slim
