#pragma once
#include "api.h"
#include <QTimer>
#include <deque>
#include <memory>

namespace PaDesk {
// One strictly ordered channel multiplexes completed 4 MiB core chunks.
// All state lives on the Qt event thread. RTC callbacks only post bounded work.
class RtcBridge final : public QObject {
public:
    using SignalOffer = std::function<void(const QJsonObject &, Api::Callback)>;
    explicit RtcBridge(Api *api);
    ~RtcBridge() override;
    void clear();

private:
    friend class RtcLoopback;
    RtcBridge(QObject *parent, SignalOffer offer, bool loopback);
    struct Session;
    struct Operation {
        QByteArray method;
        QString path;
        QByteArray body, sha;
        Api::Callback done;
        qsizetype sent = 0;
        bool headerSent = false;
        qsizetype expecting = -1;
        Response reply;
    };
    void enqueue(const QByteArray &method, const QString &path, const QByteArray &body,
                 const QByteArray &hash, Api::Callback done);
    void run();
    void connectChannel();
    void gathered(bool complete = true);
    void finishIce();
    void pump();
    void receive(QByteArray bytes, bool binary);
    void complete(Response response);
    void abortChannel(const QString &reason, int status = 0);
    void closeTransport();
    SignalOffer m_offer;
    bool m_loopback = false, m_legacy = false;
    std::shared_ptr<Session> m_session;
    std::deque<Operation> m_queue;
    QTimer m_timeout;
};
} // namespace PaDesk
