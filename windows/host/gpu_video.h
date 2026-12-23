// gpu_video.h -- the PC's video decoder (the graphics card's) for Media Foundation's decoders: one Direct3D 11
// device for the process, given to a decoder that takes one, which then decodes on the card what the card can
// and in software the rest, and the pictures it leaves in the card's memory read back for the converter
// (video_decode.cpp). Without such a card or driver nothing is given and the decoders are software.
//
// d3d11.dll and the device manager are loaded at run time: a Windows without them only has no decoding here.

#pragma once

#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>

#include <windows.h>
#include <d3d10.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>

namespace winapk::video::gpu {

using CreateManager = HRESULT(WINAPI*)(UINT* token, IMFDXGIDeviceManager** manager);

struct Device {
    ID3D11Device* device = nullptr;
    IMFDXGIDeviceManager* manager = nullptr;
};

// The graphics card's device, made at the first call and again once Windows has taken it away (a driver
// update, a reset); empty without one. Never released: decoders of every thread hold it.
inline Device device() {
    static std::mutex lock;
    static Device d;
    static bool tried = false;
    std::lock_guard<std::mutex> l(lock);
    if (d.device && SUCCEEDED(d.device->GetDeviceRemovedReason())) return d;
    if (!d.device && tried) return d;
    tried = true;
    d = Device{};
    const HMODULE d3d11 = LoadLibraryW(L"d3d11.dll"), mfplat = LoadLibraryW(L"mfplat.dll");
    const auto create = d3d11 ? reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(
                                    reinterpret_cast<void*>(GetProcAddress(d3d11, "D3D11CreateDevice")))
                              : nullptr;
    const auto create_manager = mfplat ? reinterpret_cast<CreateManager>(reinterpret_cast<void*>(
                                             GetProcAddress(mfplat, "MFCreateDXGIDeviceManager")))
                                       : nullptr;
    if (!create || !create_manager) return d;
    ID3D11Device* made = nullptr;
    if (FAILED(create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT, nullptr, 0,
                      D3D11_SDK_VERSION, &made, nullptr, nullptr)))
        return d;
    // The decoder's threads and ours use the one immediate context.
    ID3D10Multithread* threads = nullptr;
    UINT token = 0;
    IMFDXGIDeviceManager* manager = nullptr;
    if (SUCCEEDED(made->QueryInterface(__uuidof(ID3D10Multithread), reinterpret_cast<void**>(&threads)))) {
        threads->SetMultithreadProtected(TRUE);
        threads->Release();
        if (SUCCEEDED(create_manager(&token, &manager)) && SUCCEEDED(manager->ResetDevice(made, token))) {
            d.device = made;
            d.manager = manager;
            return d;
        }
    }
    if (manager) manager->Release();
    made->Release();
    return d;
}

// Whether the card decodes `mime` (8-bit 4:2:0, 1080p), as its driver says.
inline bool decodes(const std::string& mime) {
    struct Profile {
        const char* mime;
        GUID id;
    };
    static const Profile kProfiles[] = {
        // D3D11_DECODER_PROFILE_H264_VLD_NOFGT, _HEVC_VLD_MAIN, _VP9_VLD_PROFILE0, _AV1_VLD_PROFILE0.
        {"video/avc", {0x1b81be68, 0xa0c7, 0x11d3, {0xb9, 0x84, 0x00, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}}},
        {"video/hevc", {0x5b11d51b, 0x2f4c, 0x4452, {0xbc, 0xc3, 0x09, 0xf2, 0xa1, 0x16, 0x0c, 0xc0}}},
        {"video/x-vnd.on2.vp9", {0x463707f8, 0xa1d0, 0x4585, {0x87, 0x6d, 0x83, 0xaa, 0x6d, 0x60, 0xb8, 0x9e}}},
        {"video/av01", {0xb8be4ccb, 0xcf53, 0x46ba, {0x8d, 0x59, 0xd6, 0xb8, 0xa6, 0xda, 0x5d, 0x2a}}},
    };
    const Device d = device();
    ID3D11VideoDevice* video = nullptr;
    if (!d.device ||
        FAILED(d.device->QueryInterface(__uuidof(ID3D11VideoDevice), reinterpret_cast<void**>(&video))))
        return false;
    bool yes = false;
    for (const Profile& p : kProfiles) {
        if (mime != p.mime) continue;
        BOOL takes = FALSE;
        UINT configs = 0;
        D3D11_VIDEO_DECODER_DESC desc{};
        desc.Guid = p.id;
        desc.SampleWidth = 1920;
        desc.SampleHeight = 1088;
        desc.OutputFormat = DXGI_FORMAT_NV12;
        yes = SUCCEEDED(video->CheckVideoDecoderFormat(&p.id, DXGI_FORMAT_NV12, &takes)) && takes &&
              SUCCEEDED(video->GetVideoDecoderConfigCount(&desc, &configs)) && configs > 0;
    }
    video->Release();
    return yes;
}

// Pictures in the card's memory, read by the CPU: copied to a texture it can map, kept for the next picture.
class Reader {
public:
    Reader() = default;
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    ~Reader() { reset(); }

    // Calls take(luma, chroma, bytes per row) with the NV12 or P010 picture `index` of `texture`.
    template <typename F>
    bool read(ID3D11Texture2D* texture, UINT index, F take) {
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        ID3D11Device* device = nullptr;
        texture->GetDevice(&device);
        if (device != device_ || !staging_ || desc.Width != width_ || desc.Height != height_ ||
            desc.Format != format_) {
            reset();
            device_ = device;  // the reference GetDevice gave
            width_ = desc.Width;
            height_ = desc.Height;
            format_ = desc.Format;
            D3D11_TEXTURE2D_DESC cpu{};
            cpu.Width = desc.Width;
            cpu.Height = desc.Height;
            cpu.MipLevels = cpu.ArraySize = 1;
            cpu.Format = desc.Format;
            cpu.SampleDesc.Count = 1;
            cpu.Usage = D3D11_USAGE_STAGING;
            cpu.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device_->CreateTexture2D(&cpu, nullptr, &staging_))) staging_ = nullptr;
        } else {
            device->Release();
        }
        if (!staging_) return false;
        ID3D11DeviceContext* context = nullptr;
        device_->GetImmediateContext(&context);
        context->CopySubresourceRegion(staging_, 0, 0, 0, 0, texture, index, nullptr);
        D3D11_MAPPED_SUBRESOURCE map{};
        const bool ok = SUCCEEDED(context->Map(staging_, 0, D3D11_MAP_READ, 0, &map));
        if (ok) {
            const auto* luma = static_cast<const uint8_t*>(map.pData);
            take(luma, luma + static_cast<size_t>(map.RowPitch) * height_, static_cast<int>(map.RowPitch));
            context->Unmap(staging_, 0);
        }
        context->Release();
        return ok;
    }

private:
    void reset() {
        if (staging_) staging_->Release();
        if (device_) device_->Release();
        staging_ = nullptr;
        device_ = nullptr;
    }

    ID3D11Device* device_ = nullptr;
    ID3D11Texture2D* staging_ = nullptr;
    UINT width_ = 0, height_ = 0;
    DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
};

}  // namespace winapk::video::gpu
