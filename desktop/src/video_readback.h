#pragma once
#include <QImage>
#ifdef Q_OS_WIN
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

namespace PaDesk::Screen {
// One staging texture per active session. A snapshot is detached from both
// DXGI and the staging surface before being passed to another worker.
class FrameReadback final {
public:
    QImage copy(ID3D11Device *device, ID3D11DeviceContext *context, ID3D11Texture2D *texture) {
        if (!device || !context || !texture) return {};
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        if (!desc.Width || !desc.Height || quint64(desc.Width) * desc.Height > 33554432 ||
            desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM || desc.MipLevels != 1 ||
            desc.SampleDesc.Count != 1 || desc.ArraySize != 1) return {};
        const QSize size(int(desc.Width), int(desc.Height));
        if (!m_staging) {
            desc.Usage = D3D11_USAGE_STAGING;
            desc.BindFlags = 0;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            desc.MiscFlags = 0;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, m_staging.GetAddressOf()))) return {};
            m_size = size;
        } else if (size != m_size) return {};
        context->CopyResource(m_staging.Get(), texture);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(m_staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return {};
        const auto image = QImage(static_cast<const uchar *>(mapped.pData), size.width(), size.height(),
                                  qsizetype(mapped.RowPitch), QImage::Format_RGB32).copy();
        context->Unmap(m_staging.Get(), 0);
        return image;
    }
private:
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_staging;
    QSize m_size;
};
} // namespace PaDesk::Screen
#endif
