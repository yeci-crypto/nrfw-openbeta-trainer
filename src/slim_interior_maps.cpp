#include "slim_interior_maps.hpp"
#include "slim_diag.hpp"

#include <objbase.h>
#include <wincodec.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace nrfw::slim {
namespace {

constexpr int kResInteriorMaps = 205;
constexpr int kMaxMaps = 64;

struct PakRecord {
    char name[48];
    float cx, cz, sizeX, sizeZ;
    uint32_t width, height, offset, length;
};

// Explicit WIC GUIDs (same pattern as asset_loader.cpp, no uuid.lib symbols).
const CLSID kClsidWicImagingFactory = {
    0xcacaf262, 0x9370, 0x4615, { 0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a }
};
const IID kIidWicImagingFactory = {
    0xec5ec8a9, 0xc395, 0x4314, { 0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70 }
};
const GUID kGuidWicPixelFormat32bppPBGRA = {
    0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x10 }
};

struct LoadedMap {
    InteriorMapInfo info{};
    const uint8_t* data = nullptr;
    uint32_t length = 0;
    bool decodeTried = false;
    InteriorMapImage image{};
};

bool g_packLoaded = false;
bool g_packValid = false;
const uint8_t* g_packBase = nullptr;
uint32_t g_packSize = 0;
std::vector<LoadedMap> g_maps;
std::vector<std::string> g_names;
IWICImagingFactory* g_wic = nullptr;
bool g_comOwned = false;

void LoadPack() {
    if (g_packLoaded) return;
    g_packLoaded = true;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    const HRSRC res = inst ? FindResourceW(inst, MAKEINTRESOURCEW(kResInteriorMaps), RT_RCDATA) : nullptr;
    if (!res) return;
    const DWORD size = SizeofResource(inst, res);
    const HGLOBAL mem = LoadResource(inst, res);
    const void* raw = mem ? LockResource(mem) : nullptr;
    if (!raw || size < 12) return;
    const auto* base = static_cast<const uint8_t*>(raw);
    if (std::memcmp(base, "NRFSMAP1", 8) != 0) return;
    uint32_t count = 0;
    std::memcpy(&count, base + 8, 4);
    if (count == 0 || count > kMaxMaps) return;
    const uint64_t headerBytes = 12ull + static_cast<uint64_t>(count) * 80ull;
    if (headerBytes > size) return;
    g_packBase = base;
    g_packSize = size;
    g_names.reserve(count);
    g_maps.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        PakRecord rec{};
        std::memcpy(&rec, base + 12 + static_cast<size_t>(i) * 80, sizeof(rec));
        if (rec.width == 0 || rec.height == 0 || rec.width > 4096 || rec.height > 4096) continue;
        if (static_cast<uint64_t>(rec.offset) + rec.length > size || rec.length == 0) continue;
        LoadedMap m{};
        char nameBuf[48] = {};
        std::memcpy(nameBuf, rec.name, 47);
        g_names.emplace_back(nameBuf);
        m.info.name = g_names.back().c_str();
        m.info.cx = rec.cx;
        m.info.cz = rec.cz;
        m.info.sizeX = rec.sizeX > 0.0f ? rec.sizeX : 1.0f;
        m.info.sizeZ = rec.sizeZ > 0.0f ? rec.sizeZ : 1.0f;
        m.info.index = static_cast<int>(g_maps.size());
        m.data = base + rec.offset;
        m.length = rec.length;
        g_maps.push_back(m);
    }
    g_packValid = !g_maps.empty();
    diag::Log(L"MAP", L"interior map pack: %zu maps from %lu bytes", g_maps.size(),
              static_cast<unsigned long>(size));
}

bool DecodeJpeg(const uint8_t* data, uint32_t size, InteriorMapImage& out) {
    if (!data || size == 0) return false;
    if (!g_wic) {
        const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (hrCom == S_OK || hrCom == S_FALSE) g_comOwned = true;
        const HRESULT hr = CoCreateInstance(kClsidWicImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                            kIidWicImagingFactory, reinterpret_cast<void**>(&g_wic));
        if (FAILED(hr) || !g_wic) {
            g_wic = nullptr;
            return false;
        }
    }
    IWICStream* stream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;
    bool ok = false;
    do {
        if (FAILED(g_wic->CreateStream(&stream)) || !stream) break;
        if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data), size))) break;
        if (FAILED(g_wic->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) || !decoder) break;
        if (FAILED(decoder->GetFrame(0, &frame)) || !frame) break;
        if (FAILED(g_wic->CreateFormatConverter(&converter)) || !converter) break;
        if (FAILED(converter->Initialize(frame, kGuidWicPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                         nullptr, 0.0, WICBitmapPaletteTypeCustom))) break;
        UINT w = 0, h = 0;
        if (FAILED(converter->GetSize(&w, &h)) || w == 0 || h == 0 || w > 4096 || h > 4096) break;
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = static_cast<LONG>(w);
        bmi.bmiHeader.biHeight = -static_cast<LONG>(h);
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* pixels = nullptr;
        HBITMAP bmp = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (!bmp || !pixels) {
            if (bmp) DeleteObject(bmp);
            break;
        }
        const UINT stride = w * 4;
        if (FAILED(converter->CopyPixels(nullptr, stride, stride * h, static_cast<BYTE*>(pixels)))) {
            DeleteObject(bmp);
            break;
        }
        out.bitmap = bmp;
        out.width = static_cast<int>(w);
        out.height = static_cast<int>(h);
        ok = true;
    } while (false);
    if (converter) converter->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (stream) stream->Release();
    return ok;
}

} // namespace

const InteriorMapInfo* FindInteriorMap(float x, float z) {
    if (!std::isfinite(x) || !std::isfinite(z)) return nullptr;
    LoadPack();
    if (!g_packValid) return nullptr;
    for (const auto& m : g_maps) {
        const InteriorMapInfo& info = m.info;
        // Small margin so a player stepping across the edge does not flash the
        // surface map before the scene transition completes.
        const float marginX = info.sizeX * 0.03f;
        const float marginZ = info.sizeZ * 0.03f;
        const float halfX = info.sizeX * 0.5f + marginX;
        const float halfZ = info.sizeZ * 0.5f + marginZ;
        if (std::fabs(x - info.cx) <= halfX && std::fabs(z - info.cz) <= halfZ) return &info;
    }
    return nullptr;
}

void ProjectInteriorUv(const InteriorMapInfo& map, float x, float z, float& u, float& v) {
    const float minX = map.cx - map.sizeX * 0.5f;
    const float maxZ = map.cz + map.sizeZ * 0.5f;
    u = (x - minX) / map.sizeX;
    v = (maxZ - z) / map.sizeZ;
}

const InteriorMapImage* GetInteriorMapImage(int index) {
    LoadPack();
    if (index < 0 || static_cast<size_t>(index) >= g_maps.size()) return nullptr;
    LoadedMap& m = g_maps[static_cast<size_t>(index)];
    if (!m.decodeTried) {
        m.decodeTried = true;
        const bool ok = DecodeJpeg(m.data, m.length, m.image);
        diag::Log(L"MAP", L"decode %hs ok=%d %dx%d", m.info.name ? m.info.name : "?", ok ? 1 : 0,
                  m.image.width, m.image.height);
    }
    return m.image.bitmap ? &m.image : nullptr;
}

void ShutdownInteriorMaps() {
    for (auto& m : g_maps) {
        if (m.image.bitmap) {
            DeleteObject(m.image.bitmap);
            m.image.bitmap = nullptr;
        }
    }
    g_maps.clear();
    g_names.clear();
    if (g_wic) {
        g_wic->Release();
        g_wic = nullptr;
    }
    if (g_comOwned) {
        CoUninitialize();
        g_comOwned = false;
    }
    g_packLoaded = false;
    g_packValid = false;
    g_packBase = nullptr;
    g_packSize = 0;
}

} // namespace nrfw::slim
