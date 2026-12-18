#pragma once
#include <QQmlComponent>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickGraphicsDevice>
#include <QQuickWindow>
#include <QQuickItem>
#include <QVideoSink>
#include <windows.h>
#include <wrl/client.h>
#include <d3d11.h>

// The target is a newly allocated offscreen texture. No HWND, monitor, screen
// capture API, physical cursor or user-generated media participates.
class SyntheticScene {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
public:
    SyntheticScene() : m_window(&m_control) {}
    ~SyntheticScene() {
        m_window.setRenderTarget({});
        m_control.invalidate();
    }
    bool initialize(QQmlEngine &engine, QSize size) {
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &m_device, nullptr, &m_context)))
            return false;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = UINT(size.width()); desc.Height = UINT(size.height());
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(m_device->CreateTexture2D(&desc, nullptr, &m_target))) return false;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.Width = desc.Height = 16;
        desc.BindFlags = 0; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(m_device->CreateTexture2D(&desc, nullptr, &m_probe))) return false;
        m_window.setGeometry(0, 0, size.width(), size.height());
        m_window.contentItem()->setSize(size);
        m_window.setGraphicsDevice(QQuickGraphicsDevice::fromDeviceAndContext(m_device.Get(), m_context.Get()));
        if (!m_control.initialize()) return false;
        m_window.setRenderTarget(QQuickRenderTarget::fromD3D11Texture(m_target.Get(), DXGI_FORMAT_B8G8R8A8_UNORM, size));
        QQmlComponent item(&engine);
        item.setData("import QtQuick\nimport QtMultimedia\nVideoOutput { width: 2560; height: 1440 }", {});
        auto *output = qobject_cast<QQuickItem *>(item.create());
        if (!output) { qWarning() << item.errors(); return false; }
        output->setParent(m_window.contentItem()); output->setParentItem(m_window.contentItem());
        m_sink = qvariant_cast<QVideoSink *>(output->property("videoSink"));
        return m_sink != nullptr;
    }
    QVideoSink *sink() const { return m_sink; }
    bool draw(int phase = -1) {
        m_control.polishItems();
        m_control.beginFrame();
        m_control.sync();
        m_control.render();
        m_control.endFrame();
        if (phase < 0) return true;
        // Verify the changing synthetic color stamp, never a real display.
        D3D11_BOX area{0, 0, 0, 16, 16, 1};
        m_context->CopySubresourceRegion(m_probe.Get(), 0, 0, 0, 0, m_target.Get(), 0, &area);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(m_context->Map(m_probe.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
        const auto *pixel = static_cast<const BYTE *>(mapped.pData) + 8 * mapped.RowPitch + 8 * 4;
        const bool verified = pixel[phase] >= 115 && int(pixel[phase]) - int(pixel[(phase + 1) % 3]) >= 48 &&
                              pixel[3] > 200;
        m_context->Unmap(m_probe.Get(), 0);
        return verified;
    }
private:
    Ptr<ID3D11Device> m_device;
    Ptr<ID3D11DeviceContext> m_context;
    Ptr<ID3D11Texture2D> m_target, m_probe;
    QQuickRenderControl m_control;
    QQuickWindow m_window;
    QVideoSink *m_sink = nullptr;
};
