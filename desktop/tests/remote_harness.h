#pragma once
#include "remote.h"
#include <atomic>

namespace PaDesk {
struct RecordedDesktop {
    std::atomic_int captures{0};
    bool visible = false;
    bool healthy = true;
    bool consented = false;
    QList<Screen::Input> events;
    std::function<void()> emergency;
};
class SyntheticSource final : public Screen::Source {
public:
    explicit SyntheticSource(std::shared_ptr<RecordedDesktop> log) : m_log(std::move(log)) {}
    Result<QImage> next() override {
        if (m_stopped.load()) return {};
        ++m_log->captures;
        QImage image(320, 180, QImage::Format_RGB32);
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
                image.setPixel(x, y, qRgb((x + m_log->captures.load()) % 256, y, (x ^ y) % 256));
        return {image, {}};
    }
    void stop() override { m_stopped.store(true); }
private:
    std::atomic_bool m_stopped = false;
    std::shared_ptr<RecordedDesktop> m_log;
};
class VirtualHost final : public Screen::Host {
public:
    explicit VirtualHost(std::shared_ptr<RecordedDesktop> log) : m_log(std::move(log)) {}
    bool begin(const QString &, bool control, std::function<void()> interrupt) override {
        m_log->visible = true;
        m_log->consented = control;
        m_log->emergency = std::move(interrupt);
        m_source = std::make_shared<SyntheticSource>(m_log);
        return true;
    }
    bool healthy() const override { return m_log->visible && m_log->healthy; }
    bool apply(const Screen::Input &input) override {
        m_log->events.append(input);
        return true;
    }
    std::shared_ptr<Screen::Source> source() const override { return m_source; }
    void close() override {
        if (m_source) m_source->stop();
        m_source.reset();
        m_log->visible = false;
        m_log->emergency = {};
    }
private:
    std::shared_ptr<RecordedDesktop> m_log;
    std::shared_ptr<SyntheticSource> m_source;
};
class RemoteHarness {
public:
    static std::shared_ptr<RecordedDesktop> install(Remote *remote) {
        auto log = std::make_shared<RecordedDesktop>();
        remote->m_nativeHost = true;
        remote->m_hostFactory = [log] { return std::make_unique<VirtualHost>(log); };
        return log;
    }
    static void fallback(Remote *viewer) { viewer->fallBack(true); }
    static void focusOffscreen(Remote *viewer) {
        viewer->m_focused = true;
        viewer->m_transport.sendControl({{"t", "focus"}, {"active", true}});
    }
    static void attemptUnapprovedKey(Remote *viewer) {
        viewer->m_transport.sendControl({{"t", "focus"}, {"active", true}});
        viewer->m_transport.sendControl({{"t", "key"}, {"code", "KeyA"}, {"down", true}});
    }
};
} // namespace PaDesk
