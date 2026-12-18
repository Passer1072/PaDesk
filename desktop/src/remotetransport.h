#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <memory>

namespace PaDesk {
class RemoteTransport final : public QObject {
    Q_OBJECT
public:
    explicit RemoteTransport(QObject *parent = nullptr);
    ~RemoteTransport() override;
    static bool available();
    static bool supportsVideo();
#ifdef PADESK_SYNTHETIC_LINK
    bool bindMeasurement(const QString &local, const QString &other);
    bool routeVerified() const;
    quint32 measurementBase() const;
    int measurementFailure() const { return m_failure; }
    unsigned measurementNacks() const;
    unsigned measurementCompleted() const;
#endif
    int videoLevel() const;
    void negotiate(bool viewer, const QString &offer, bool loopback, bool video = false, bool trickle = false);
    void addCandidates(const QJsonObject &payload);
    bool sendVideo(const QByteArray &annexB, quint32 timestamp, bool idr);
    void requestKeyframe();
    void answer(const QString &sdp);
    bool sendControl(const QJsonObject &data, bool movement = false);
    bool sendFrame(const QList<QByteArray> &packets);
    bool writable() const;
    void close();
signals:
    void localDescription(const QString &sdp);
    void localCandidates(const QJsonObject &payload);
    void opened();
    void closed();
    void input(const QJsonObject &data, bool movement);
    void fragment(const QByteArray &data);
    void videoFrame(const QByteArray &bytes, quint32 timestamp);
    void keyframeRequested();
    void videoLoss();
private:
#ifdef PADESK_SYNTHETIC_LINK
    QString m_measureLocal, m_measurePeer;
    int m_failure = 0;
    unsigned m_nacks = 0, m_completed = 0;
#endif
    struct Wire;
    struct WireVideo;
    std::shared_ptr<Wire> m_wire;
    enum class Fault {
        Protocol = 1, TrackClosed, TrackError, VideoSize, VideoQueue,
        ChannelClosed, ChannelError, MessageLimit, Disconnected, PeerFailed,
        PeerClosed, PacketWindow, MeasurementRoute
    };
    void fail(Fault reason = Fault::Protocol);
};
} // namespace PaDesk


