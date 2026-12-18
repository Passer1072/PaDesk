#include "remotehost.h"
#include "video_readback.h"
#ifdef Q_OS_WIN
#include <QApplication>
#include <QCloseEvent>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QWidget>
#include <atomic>
#include <windows.h>
#include <wtsapi32.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

namespace PaDesk::Screen {
namespace {
using Microsoft::WRL::ComPtr;
constexpr int emergencyId = 8101;
bool interactiveDesktop() {
    DWORD current = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &current) ||
        current == 0 || WTSGetActiveConsoleSessionId() != current) return false;
    HDESK desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!desktop) return false;
    wchar_t name[256]{};
    DWORD required = 0;
    const bool standard = GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), &required) &&
                          _wcsicmp(name, L"Default") == 0;
    CloseDesktop(desktop);
    return standard;
}
bool standardProcess() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation{};
    DWORD length = 0;
    const bool permitted = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &length) &&
                           !elevation.TokenIsElevated;
    CloseHandle(token);
    return permitted;
}

// This window belongs to the host. A user must always have an independent way
// to stop sharing even when the main application window loses focus.
class SafetyBar final : public QWidget {
public:
    explicit SafetyBar(const QString &name, bool control, std::function<void()> interrupt)
        : QWidget(nullptr, Qt::Tool | Qt::WindowStaysOnTopHint | Qt::FramelessWindowHint),
          m_interrupt(std::move(interrupt)) {
        setAttribute(Qt::WA_QuitOnClose, false);
        setWindowTitle(QStringLiteral("PaDesk · 正在共享主屏幕"));
        setStyleSheet("QWidget{background:#18283e;color:#e4f3ff;} QLabel{font-size:13px;}"
                      "QPushButton{background:#b62f47;color:white;border-radius:5px;padding:7px 12px;}"
                      "QPushButton:hover{background:#dc4359;}");
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(14, 7, 7, 7);
        auto *label = new QLabel(this);
        m_label = label;
        label->setTextFormat(Qt::PlainText);
        label->setText((control ? QStringLiteral("正在允许操作") : QStringLiteral("正在共享主屏幕")) +
                       "  ·  " + name.simplified().left(28) + "  ·  Ctrl+Alt+Shift+F9  ");
        auto *stop = new QPushButton(QStringLiteral("立即停止"), this);
        connect(stop, &QPushButton::clicked, this, [this] { interruptNow(); });
        layout->addWidget(label); layout->addWidget(stop);
        adjustSize();
        const auto area = QGuiApplication::primaryScreen()->availableGeometry();
        move(area.center().x() - width() / 2, area.top() + 8);
    }
    bool start() {
        show(); raise();
        m_hwnd = reinterpret_cast<HWND>(winId());
        m_hotkey = RegisterHotKey(m_hwnd, emergencyId, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_F9);
        m_wts = WTSRegisterSessionNotification(m_hwnd, NOTIFY_FOR_THIS_SESSION);
        return m_hotkey && m_wts && isVisible();
    }
    bool active() const { return !m_interrupted && m_hotkey && m_wts && isVisible() && !isMinimized(); }
    void showHomeRelay() {
        m_label->setText(QStringLiteral("PaCore 中转 · ") + m_label->text());
        adjustSize();
        const auto *screen = QGuiApplication::primaryScreen();
        if (!screen) return interruptNow();
        const auto area = screen->availableGeometry();
        move(area.center().x() - width() / 2, area.top() + 8);
    }
    void retire() {
        m_interrupt = {};
        if (m_hotkey) UnregisterHotKey(m_hwnd, emergencyId);
        if (m_wts) WTSUnRegisterSessionNotification(m_hwnd);
        m_hotkey = m_wts = false;
        hide();
    }
protected:
    bool nativeEvent(const QByteArray &type, void *native, qintptr *result) override {
        auto *msg = static_cast<MSG *>(native);
        if ((msg->message == WM_HOTKEY && msg->wParam == emergencyId) ||
            (msg->message == WM_WTSSESSION_CHANGE &&
             (msg->wParam == WTS_SESSION_LOCK || msg->wParam == WTS_SESSION_LOGOFF ||
              msg->wParam == WTS_CONSOLE_DISCONNECT || msg->wParam == WTS_REMOTE_CONNECT)) ||
            msg->message == WM_DISPLAYCHANGE ||
            (msg->message == WM_POWERBROADCAST && msg->wParam == PBT_APMSUSPEND)) {
            interruptNow();
        }
        return QWidget::nativeEvent(type, native, result);
    }
    void closeEvent(QCloseEvent *e) override { interruptNow(); e->accept(); }
private:
    void interruptNow() {
        if (m_interrupted || !m_interrupt) return;
        m_interrupted = true;
        m_interrupt();
    }
    std::function<void()> m_interrupt;
    HWND m_hwnd = nullptr;
    QLabel *m_label = nullptr;
    bool m_interrupted = false, m_hotkey = false, m_wts = false;
};

class DxgiSource final : public Source {
public:
    void stop() override { m_stopped.store(true); }
    Result<QImage> next() override { return grab(nullptr, {}, false, nullptr); }
    Result<AccessUnit> nextVideo(VideoEncoder &encoder, VideoProfile profile, bool keyframe) override {
        Result<AccessUnit> output;
        const auto frame = grab(&encoder, profile, keyframe, &output);
        if (!frame) return Result<AccessUnit>::fail(frame.error);
        if (!frame.value.isNull()) return encoder.push(frame.value, profile, keyframe);
        return output;
    }
private:
    Result<QImage> grab(VideoEncoder *encoder, VideoProfile profile, bool keyframe, Result<AccessUnit> *encoded) {
        const auto unavailable = Result<QImage>::fail(QStringLiteral("屏幕不可用或已进入受保护的桌面。"));
        if (m_stopped.load() || !interactiveDesktop()) return unavailable;
        if (!m_duplicate && !initialize()) return unavailable;
        DXGI_OUTDUPL_FRAME_INFO info{};
        ComPtr<IDXGIResource> resource;
        const HRESULT code = m_duplicate->AcquireNextFrame(encoder ? 2 : 12, &info, resource.GetAddressOf());
        if (code == DXGI_ERROR_WAIT_TIMEOUT) {
            // Switching to JPEG must also work on a motionless desktop. After
            // the encoder fence the private GPU texture is the newest frame,
            // and DXGI may not issue another one until something moves.
            if (!encoder && !m_gpuDeclined && m_live && m_previous.isNull()) {
                auto current = m_readback.copy(m_device.Get(), m_context.Get(), m_live.Get());
                if (current.isNull() || m_stopped.load() || !interactiveDesktop()) return unavailable;
                m_previous = std::move(current);
                m_refresh.start();
                return {m_previous, {}};
            }
            if (encoder && !m_gpuDeclined && m_live && (keyframe || m_refresh.elapsed() >= 900)) {
                m_refresh.restart();
                *encoded = encoder->pushTexture(m_live.Get(), profile, keyframe);
                return {};
            }
            if (!m_previous.isNull() && m_refresh.isValid() && (keyframe || m_refresh.elapsed() >= 900)) {
                m_refresh.restart();
                return {m_previous, {}};
            }
            return {};
        }
        if (FAILED(code)) return unavailable;
        struct ReleaseFrame {
            IDXGIOutputDuplication *duplicate;
            void releaseNow() { if (duplicate) { duplicate->ReleaseFrame(); duplicate = nullptr; } }
            ~ReleaseFrame() { releaseNow(); }
        } release{m_duplicate.Get()};
        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(resource.As(&texture))) return unavailable;
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        if (!desc.Width || !desc.Height || quint64(desc.Width) * desc.Height > 33554432 ||
            desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) return unavailable;
        if (info.LastMouseUpdateTime.QuadPart) m_separatePointer = info.PointerPosition.Visible;
        const auto rotation = m_output.Rotation;
        const bool rotate = rotation >= DXGI_MODE_ROTATION_ROTATE90 && rotation <= DXGI_MODE_ROTATION_ROTATE270;
        if (encoder && !rotate && !m_gpuDeclined && !m_stopped.load()) {
            if (!m_live) {
                auto writable = desc;
                writable.Usage = D3D11_USAGE_DEFAULT;
                writable.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
                writable.CPUAccessFlags = 0;
                writable.MiscFlags = D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
                if (FAILED(m_device->CreateTexture2D(&writable, nullptr, &m_live))) m_gpuDeclined = true;
                m_dimensions = QSize(int(desc.Width), int(desc.Height));
            }
            if (m_live) {
                if (m_dimensions != QSize(int(desc.Width), int(desc.Height))) return unavailable;
                m_context->CopyResource(m_live.Get(), texture.Get());
                if (!m_separatePointer || composeCursor()) {
                    // Release the DXGI frame immediately after the private GPU copy.
                    // No capture resource is lent to Media Foundation.
                    release.releaseNow();
                    if (m_stopped.load() || !interactiveDesktop()) return unavailable;
                    *encoded = encoder->pushTexture(m_live.Get(), profile, keyframe);
                    if (*encoded) {
                        m_refresh.start();
                        return {};
                    }
                    // A driver may be unable to share the direct texture with its MFT.
                    // Preserve video capability via a CPU readback of the private copy.
                    m_gpuDeclined = true;
                    texture = m_live;
                } else m_gpuDeclined = true;
            }
        }
        if (m_stopped.load()) return unavailable;
        auto image = m_readback.copy(m_device.Get(), m_context.Get(), texture.Get());
        if (image.isNull() || m_stopped.load() || !interactiveDesktop()) return unavailable;
        if (rotate) {
            const int degrees = 90 * (int(rotation) - int(DXGI_MODE_ROTATION_ROTATE90) + 1);
            image = image.transformed(QTransform().rotate(degrees));
        }
        // Some graphics adapters already compose the pointer in the texture.
        if (m_separatePointer && texture.Get() != m_live.Get()) {
            CURSORINFO cursor{sizeof(CURSORINFO)};
            if (GetCursorInfo(&cursor) && cursor.flags == CURSOR_SHOWING && cursor.hCursor) {
                ICONINFO icon{};
                if (GetIconInfo(cursor.hCursor, &icon)) {
                    const int x = int(cursor.ptScreenPos.x - m_output.DesktopCoordinates.left) - int(icon.xHotspot);
                    const int y = int(cursor.ptScreenPos.y - m_output.DesktopCoordinates.top) - int(icon.yHotspot);
                    const auto cursorImage = QImage::fromHICON(cursor.hCursor);
                    if (!cursorImage.isNull()) {
                        QPainter painter(&image);
                        painter.drawImage(x, y, cursorImage);
                    }
                    if (icon.hbmMask) DeleteObject(icon.hbmMask);
                    if (icon.hbmColor) DeleteObject(icon.hbmColor);
                }
            }
        }
        m_previous = image;
        m_refresh.start();
        return {std::move(image), {}};
    }
private:
    bool composeCursor() {
        CURSORINFO cursor{sizeof(CURSORINFO)};
        if (!GetCursorInfo(&cursor) || cursor.flags != CURSOR_SHOWING || !cursor.hCursor) return true;
        ComPtr<IDXGISurface1> surface;
        if (FAILED(m_live.As(&surface))) return false;
        ICONINFO icon{};
        if (!GetIconInfo(cursor.hCursor, &icon)) return false;
        HDC dc = nullptr;
        bool result = false;
        if (SUCCEEDED(surface->GetDC(FALSE, &dc))) {
            const int x = int(cursor.ptScreenPos.x - m_output.DesktopCoordinates.left) - int(icon.xHotspot);
            const int y = int(cursor.ptScreenPos.y - m_output.DesktopCoordinates.top) - int(icon.yHotspot);
            result = DrawIconEx(dc, x, y, cursor.hCursor, 0, 0, 0, nullptr, DI_NORMAL) != FALSE;
            if (FAILED(surface->ReleaseDC(nullptr))) result = false;
        }
        if (icon.hbmMask) DeleteObject(icon.hbmMask);
        if (icon.hbmColor) DeleteObject(icon.hbmColor);
        return result;
    }
    bool initialize() {
        ComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
        for (UINT adapterIndex = 0; adapterIndex < 32; ++adapterIndex) {
            ComPtr<IDXGIAdapter1> adapter;
            if (FAILED(factory->EnumAdapters1(adapterIndex, adapter.GetAddressOf()))) break;
            for (UINT monitorIndex = 0; monitorIndex < 32; ++monitorIndex) {
                ComPtr<IDXGIOutput> output;
                if (FAILED(adapter->EnumOutputs(monitorIndex, output.GetAddressOf()))) break;
                if (FAILED(output->GetDesc(&m_output)) || !m_output.AttachedToDesktop ||
                    m_output.DesktopCoordinates.left != 0 || m_output.DesktopCoordinates.top != 0) continue;
                ComPtr<IDXGIOutput1> output1;
                if (FAILED(output.As(&output1))) return false;
                const auto createDevice = [&](UINT flags) {
                    return SUCCEEDED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                        flags, nullptr, 0, D3D11_SDK_VERSION, m_device.ReleaseAndGetAddressOf(), nullptr,
                        m_context.ReleaseAndGetAddressOf()));
                };
                if (!createDevice(D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT) &&
                    !createDevice(D3D11_CREATE_DEVICE_BGRA_SUPPORT)) return false;
                return SUCCEEDED(output1->DuplicateOutput(m_device.Get(), m_duplicate.GetAddressOf()));
            }
        }
        return false;
    }
    std::atomic_bool m_stopped = false;
    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_context;
    ComPtr<IDXGIOutputDuplication> m_duplicate;
    ComPtr<ID3D11Texture2D> m_live;
    FrameReadback m_readback;
    bool m_gpuDeclined = false;
    DXGI_OUTPUT_DESC m_output{};
    QSize m_dimensions;
    QImage m_previous;
    QElapsedTimer m_refresh;
    bool m_separatePointer = false;
};

WORD virtualKey(const QString &code) {
    if (!validCode(code)) return 0;
    if (code.startsWith("Key") || code.startsWith("Digit")) return code.back().unicode();
    if (code.startsWith('F')) return WORD(VK_F1 + code.mid(1).toInt() - 1);
    static const QHash<QString, WORD> values{
        {"Space", VK_SPACE}, {"Enter", VK_RETURN}, {"Tab", VK_TAB}, {"Backspace", VK_BACK},
        {"Escape", VK_ESCAPE}, {"ArrowUp", VK_UP}, {"ArrowDown", VK_DOWN},
        {"ArrowLeft", VK_LEFT}, {"ArrowRight", VK_RIGHT}, {"Home", VK_HOME},
        {"End", VK_END}, {"PageUp", VK_PRIOR}, {"PageDown", VK_NEXT}, {"Insert", VK_INSERT},
        {"Delete", VK_DELETE}, {"ControlLeft", VK_LCONTROL}, {"ControlRight", VK_RCONTROL},
        {"AltLeft", VK_LMENU}, {"AltRight", VK_RMENU}, {"ShiftLeft", VK_LSHIFT}, {"ShiftRight", VK_RSHIFT},
        {"Comma", VK_OEM_COMMA}, {"Period", VK_OEM_PERIOD}, {"Minus", VK_OEM_MINUS},
        {"Equal", VK_OEM_PLUS}, {"BracketLeft", VK_OEM_4}, {"BracketRight", VK_OEM_6},
        {"Slash", VK_OEM_2}, {"Backslash", VK_OEM_5}, {"Backquote", VK_OEM_3},
        {"Quote", VK_OEM_7}, {"Semicolon", VK_OEM_1}};
    return values.value(code);
}
class WindowsHost final : public Host {
public:
    ~WindowsHost() override { close(); }
    bool begin(const QString &peer, bool control, std::function<void()> interrupt) override {
        if (m_bar || !interactiveDesktop() || !standardProcess() || !QGuiApplication::primaryScreen()) return false;
        m_bar = std::make_unique<SafetyBar>(peer, control, std::move(interrupt));
        if (!m_bar->start()) { close(); return false; }
        m_control = control;
        m_source = std::make_shared<DxgiSource>();
        return true;
    }
    bool healthy() const override { return m_bar && m_bar->active() && interactiveDesktop(); }
    void showHomeRelay() override { if (m_bar) m_bar->showHomeRelay(); }
    std::shared_ptr<Source> source() const override { return m_source; }
    void close() override {
        m_control = false;
        if (m_source) m_source->stop();
        m_source.reset();
        if (m_bar) { m_bar->retire(); m_bar.reset(); }
    }
    bool apply(const Input &event) override {
        const bool release = event.type == Input::Up || event.type == Input::KeyUp;
        if (!m_control || !m_bar || (!release && !healthy()) || (release && !interactiveDesktop())) return false;
        // SendInput honors UIPI. Never retry at increased privilege or forward to another desktop.
        INPUT input{};
        if (event.type == Input::Text) {
            if (event.code.isEmpty() || event.code.size() > 8) return false;
            INPUT units[16]{};
            UINT n = 0;
            for (const auto ch : event.code) {
                auto &press = units[n++];
                press.type = INPUT_KEYBOARD;
                press.ki.wScan = ch.unicode();
                press.ki.dwFlags = KEYEVENTF_UNICODE;
                auto &up = units[n++];
                up = press; up.ki.dwFlags |= KEYEVENTF_KEYUP;
            }
            return SendInput(n, units, sizeof(INPUT)) == n;
        }
        if (event.type == Input::KeyDown || event.type == Input::KeyUp) {
            input.type = INPUT_KEYBOARD;
            const auto vk = virtualKey(event.code);
            if (!vk) return false;
            input.ki.wVk = vk;
            if ((vk >= VK_PRIOR && vk <= VK_DOWN) || vk == VK_INSERT || vk == VK_DELETE ||
                vk == VK_RCONTROL || vk == VK_RMENU) input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
            if (event.type == Input::KeyUp) input.ki.dwFlags |= KEYEVENTF_KEYUP;
        } else {
            input.type = INPUT_MOUSE;
            input.mi.dx = qRound(qBound(0.0, event.x, 1.0) * 65535.0);
            input.mi.dy = qRound(qBound(0.0, event.y, 1.0) * 65535.0);
            input.mi.dwFlags = MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_MOVE;
            if (event.type == Input::Wheel) {
                input.mi.dwFlags |= MOUSEEVENTF_WHEEL;
                input.mi.mouseData = DWORD(event.steps * WHEEL_DELTA);
            } else if (event.type == Input::Down || event.type == Input::Up) {
                const bool down = event.type == Input::Down;
                if (event.button == 1) input.mi.dwFlags |= down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
                else if (event.button == 2) input.mi.dwFlags |= down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
                else if (event.button == 4) input.mi.dwFlags |= down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
                else return false;
            }
        }
        return SendInput(1, &input, sizeof(INPUT)) == 1;
    }
private:
    std::shared_ptr<DxgiSource> m_source;
    std::unique_ptr<SafetyBar> m_bar;
    bool m_control = false;
};
} // namespace
bool hostSupported() { return true; }
std::unique_ptr<Host> createHost() { return std::make_unique<WindowsHost>(); }
} // namespace PaDesk::Screen
#else
namespace PaDesk::Screen {
bool hostSupported() { return false; }
std::unique_ptr<Host> createHost() { return {}; }
} // namespace PaDesk::Screen
#endif
