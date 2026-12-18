#pragma once
#include "api.h"
#include "remoteprotocol.h"
#include <memory>

namespace PaDesk::Screen {
struct Patch {
    QImage canvas;
    QRect area;
    QByteArray jpeg;
};
// Compare against the last confirmed canvas, before JPEG compression.
Result<Patch> makePatch(QImage screen, const QImage &previous, Profile profile);
QList<QByteArray> patchPackets(const Patch &patch, quint32 frame);
} // namespace PaDesk::Screen

namespace PaDesk {
// Dedicated host-to-PaCore WebRTC transport. Only SDP and ICE use the API.
// The bridge routes opaque packets and never receives the session key.
class RemoteHome final : public QObject {
    Q_OBJECT
public:
    using Offer = std::function<void(const QJsonObject &, Api::Callback)>;
    explicit RemoteHome(QObject *parent = nullptr);
    ~RemoteHome() override;
    void start(Offer offer, bool loopback, const QString &sid, const QString &grant,
               const QString &peer, QByteArray key);
    void close();
    bool sendControl(const QJsonObject &message);
    bool writable() const;
    QImage previous() const;
    enum class Delivery { Sent, Deferred, Failed };
    Delivery sendPatch(const Screen::Patch &patch);
signals:
    void authenticated();
    void input(const QJsonObject &message, bool movement);
    void closed();
private:
    struct Session;
    std::shared_ptr<Session> m_session;
};
} // namespace PaDesk
