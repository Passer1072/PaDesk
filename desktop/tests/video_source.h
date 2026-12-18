#pragma once
#include "video.h"
#include <QPainter>
#include <array>
#include <chrono>
#include <thread>
#include <windows.h>
#include <wrl/client.h>
#include <d3d11.h>
namespace Synthetic {
using namespace PaDesk;
using Microsoft::WRL::ComPtr;
// Local high-resolution waits keep 60 Hz pacing without changing global timer policy.
struct FrameClock {
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                           TIMER_MODIFY_STATE | SYNCHRONIZE);
    ~FrameClock() { if (timer) CloseHandle(timer); }
    void wait(std::chrono::steady_clock::time_point next) {
        const auto delay = std::chrono::duration_cast<std::chrono::nanoseconds>(next - std::chrono::steady_clock::now()).count();
        if (delay <= 0) return;
        LARGE_INTEGER due{};
        due.QuadPart = -qMax<qint64>(1, delay / 100);
        if (!timer || !SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0) ||
            WaitForSingleObject(timer, 50) != WAIT_OBJECT_0) std::this_thread::sleep_until(next);
    }
};
struct Source {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> texture;
    QImage base{2560, 1440, QImage::Format_RGB32};
    QImage tile{864, 288, QImage::Format_RGB32};
    bool initialize() {
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, nullptr, 0,
            D3D11_SDK_VERSION, &device, nullptr, &context))) return false;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = 2560; desc.Height = 1440;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture))) return false;
        background(0);
        return true;
    }
    void background(int variation) {
        base.fill(QColor(19 + variation * 25, 35, 64));
        QPainter painter(&base);
        for (int y = 20; y < 1440; y += 32)
            for (int x = 0; x < 2560; x += 74)
                painter.fillRect(x + 2, y, 53, 18, QColor((y + x) % 256, 154, (x + variation * 30) % 256));
        painter.end();
        context->UpdateSubresource(texture.Get(), 0, nullptr, base.constBits(), UINT(base.bytesPerLine()), 0);
    }
    void update(int frame, qint64 time) {
        if (frame != 0 && frame % 600 == 0) background((frame / 600) % 4);
        tile.fill(QColor(18, 35, 57));
        QPainter painter(&tile);
        QFont font; font.setPixelSize(26); painter.setFont(font); painter.setPen(Qt::white);
        painter.drawText(18, 36, QString("Frame %1    %2 ms").arg(frame).arg(time));
        for (int row = -1; row < 9; ++row) {
            const int y = 75 + row * 32 - (frame * 2 % 32);
            if (y > 50) painter.drawText(16, y, QString("PaDesk   2560 x 1440    line %1").arg(row + frame / 16));
        }
        painter.fillRect(500 + (frame * 7) % 260, 46, 92, 222, QColor(frame % 255, 137, 207));
        painter.end();
        const D3D11_BOX area{80, 320, 0, 944, 608, 1};
        context->UpdateSubresource(texture.Get(), 0, &area, tile.constBits(), UINT(tile.bytesPerLine()), 0);
        std::array<QRgb, 32*32> marker{};
        static const std::array<QRgb, 3> colors{qRgb(20, 33, 230), qRgb(35, 225, 42), qRgb(220, 20, 46)};
        marker.fill(colors[size_t(frame % 3)]);
        const D3D11_BOX first{0, 0, 0, 32, 32, 1};
        context->UpdateSubresource(texture.Get(), 0, &first, marker.data(), 32 * 4, 0);
    }
};
} // namespace Synthetic
