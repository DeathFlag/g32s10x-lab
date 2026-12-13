#pragma once
#include <mutex>
#include <d3d11.h>
#include <wrl/client.h>
#include "panel.hpp"
namespace panel {
class Readback {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    D3D11_TEXTURE2D_DESC desc{};

  public:
    HRESULT queue(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* texture) {
        D3D11_TEXTURE2D_DESC d{};
        texture->GetDesc(&d);
        if (!size(d.Width, d.Height) || d.Format != DXGI_FORMAT_B8G8R8A8_UNORM || d.ArraySize != 1 ||
            d.SampleDesc.Count != 1 || d.MipLevels != 1)
            return E_INVALIDARG;
        if (!staging || desc.Width != d.Width || desc.Height != d.Height) {
            staging.Reset();
            desc = d;
            desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            desc.BindFlags = 0;
            desc.MiscFlags = 0;
            HRESULT hr = dev->CreateTexture2D(&desc, nullptr, &staging);
            if (FAILED(hr))
                return hr;
        }
        ctx->CopyResource(staging.Get(), texture);
        return S_OK;
    }
    template <class Mutex> HRESULT publish(ID3D11DeviceContext* ctx, Mutex& lock, Frame& dst, bool& unread) {
        if (!staging)
            return E_UNEXPECTED;
        D3D11_MAPPED_SUBRESOURCE map{};
        HRESULT hr = ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map);
        if (FAILED(hr))
            return hr;
        {
            std::lock_guard guard(lock);
            dst.width = desc.Width;
            dst.height = desc.Height;
            for (UINT y = 0; y < desc.Height; y++)
                memcpy(dst.pixels + y * desc.Width, (BYTE*)map.pData + y * map.RowPitch, desc.Width * 4);
            if (unread)
                ++dst.dropped;
            unread = true;
            if (!++dst.sequence)
                ++dst.sequence;
        }
        ctx->Unmap(staging.Get(), 0);
        return S_OK;
    }
};
} // namespace panel
