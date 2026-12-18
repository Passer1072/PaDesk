#pragma once
#include "remotehost.h"
#include "remotehome.h"
#include "remotetransport.h"
#include "keyframebudget.h"
#include <QElapsedTimer>
#include <QQuickImageProvider>
#include <QTimer>
#include <QThread>
#include <QPointer>
#include <QVideoSink>

namespace PaDesk {
class Desk;
struct ScreenBuffer;
class VideoLane;

class Remote final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool canHost READ canHost CONSTANT)
    Q_PROPERTY(bool videoActive READ videoActive NOTIFY changed)
    Q_PROPERTY(bool homeRelay READ homeRelay NOTIFY changed)
    Q_PROPERTY(bool hardwareVideo READ hardwareVideo NOTIFY changed)
    Q_PROPERTY(int bitrateKbps READ bitrateKbps NOTIFY changed)
    Q_PROPERTY(int droppedFrames READ droppedFrames NOTIFY changed)
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QString role READ role NOTIFY changed)
    Q_PROPERTY(QString peerId READ peerId NOTIFY changed)
    Q_PROPERTY(QString peerName READ peerName NOTIFY changed)
    Q_PROPERTY(QString fingerprint READ fingerprint NOTIFY changed)
    Q_PROPERTY(bool control READ control NOTIFY changed)
    Q_PROPERTY(QString reason READ reason NOTIFY changed)
    Q_PROPERTY(int secondsLeft READ secondsLeft NOTIFY changed)
    Q_PROPERTY(QString frameUrl READ frameUrl NOTIFY frameChanged)
    Q_PROPERTY(int frameWidth READ frameWidth NOTIFY frameChanged)
    Q_PROPERTY(int frameHeight READ frameHeight NOTIFY frameChanged)
    Q_PROPERTY(int fps READ fps NOTIFY changed)
    Q_PROPERTY(int rttMs READ rttMs NOTIFY changed)
public:
    explicit Remote(Desk *desk);
    ~Remote() override;
    bool available() const { return RemoteTransport::available(); }
    bool canHost() const { return available() && m_nativeHost; }
    bool videoActive() const { return m_video && m_state == "active"; }
    bool homeRelay() const { return m_homeSelected; }
    bool hardwareVideo() const { return m_hardwareVideo; }
    int bitrateKbps() const { return m_bitrateKbps; }
    int droppedFrames() const { return m_dropped; }
    Q_INVOKABLE void bindVideoSink(QObject *sink, bool active);
    QString state() const { return m_state; }
    QString role() const { return m_role; }
    QString peerId() const { return m_peer; }
    QString peerName() const { return m_name; }
    QString fingerprint() const { return m_fingerprint; }
    bool control() const { return m_control; }
    QString reason() const { return m_reason; }
    int secondsLeft() const { return m_seconds; }
    QString frameUrl() const { return m_frameUrl; }
    int frameWidth() const { return m_width; }
    int frameHeight() const { return m_height; }
    int fps() const { return m_fps; }
    int rttMs() const { return m_rtt; }
    QQuickImageProvider *createProvider() const;
    Q_INVOKABLE void request(const QString &deviceId, bool wantControl);
    Q_INVOKABLE void respond(bool accept, bool allowControl);
    Q_INVOKABLE void stop();
    Q_INVOKABLE void focus(bool active);
    Q_INVOKABLE void pointer(const QString &action, double x, double y, int button, int steps);
    Q_INVOKABLE void key(int qtKey, bool down, const QString &text, bool autoRepeat);
    Q_INVOKABLE void setQuality(int maxWidth, int fps, int jpegQuality);
signals:
    void changed();
    void frameChanged();
private:
    friend class RemoteHarness;
    std::function<std::unique_ptr<Screen::Host>()> m_hostFactory = Screen::createHost;
    bool m_nativeHost = Screen::hostSupported();
    bool ownPeer(const QString &peer) const;
    bool loopback() const;
    void transition(const QString &state, int timeout = 0);
    void identify(const QString &id, const QString &session, const QString &role, bool control);
    void finish(const QString &reason, bool notify = true);
    void onEvent(const QJsonObject &event);
    void onSignal(const QJsonObject &payload);
    void signalPeer(const QString &type, QJsonObject detail = {});
    void connectSession(const QString &offer = {});
    void connectHome(const QJsonObject &payload);
    void captureHome();
    void onOpened();
    void onControl(const QJsonObject &data, bool movement);
    void onFragment(const QByteArray &bytes);
    void sendControl(const QJsonObject &payload, bool movement = false);
    void checkAuthorization();
    void tick();
    void capture();
    void present(const QImage &image, quint32 number);
    void flushMove();
    void startVideo();
    void clearVideo();
    void fallBack(bool notify);
    void captureVideo();
    void onVideo(const QByteArray &bytes, quint32 timestamp);
    void requestIDR();
    void reportVideo(qint64 now);
    void adaptVideo(const QJsonObject &report);
    Screen::VideoProfile effectiveVideoProfile() const;
    VideoLane *m_lane = nullptr;
    QThread m_videoThread;
    QList<QPointer<QVideoSink>> m_sinks;
    QVideoFrame m_latest;
    Screen::VideoProfile m_videoProfile;
    Screen::VideoPacer m_videoPacer;
    Screen::VideoFeedback m_videoFeedback;
    quint64 m_videoGeneration = 0;
    qint64 m_lastVideo = 0, m_lastQuality = -2000;
    KeyframeBudget m_recovery;
    qint64 m_videoBytes = 0;
    int m_videoQueued = 0, m_videoMisses = 0, m_videoErrors = 0, m_dropped = 0, m_bitrateKbps = 0;
    int m_recentSent = 0;
    bool m_video = false, m_offerVideo = false, m_keyframe = false, m_hardwareVideo = false;
    bool m_needIDR = false, m_haveTimestamp = false;
    quint32 m_lastTimestamp = 0;
    Desk *m_desk;
    RemoteTransport m_transport;
    std::unique_ptr<Screen::Host> m_host;
    std::shared_ptr<ScreenBuffer> m_buffer;
    Screen::Assembler m_assembler;
    Screen::InputGuard m_input;
    Screen::Profile m_profile;
    QElapsedTimer m_clock;
    QTimer m_timer, m_capture, m_moveTimer;
    QJsonObject m_move;
    QHash<QString, qint64> m_seen;
    QString m_state = "idle", m_peer, m_sid, m_role, m_name, m_fingerprint, m_reason, m_frameUrl;
    bool m_trickle = false;
    QList<QJsonObject> m_earlyIce;
    bool m_control = false, m_focused = false, m_encoding = false, m_decoding = false;
    bool m_authPending = false, m_hasOffer = false, m_accepted = false;
    int m_seconds = 0, m_width = 0, m_height = 0, m_fps = 0, m_rtt = 0, m_frames = 0, m_rate = 0;
    qint64 m_deadline = 0, m_lastPacket = 0, m_lastPing = 0, m_lastAuth = 0, m_lastStats = 0, m_number = 0;
    quint32 m_frameNumber = 0, m_urlSerial = 0;
    RemoteHome m_home;
    QString m_homeGrant;
    qint64 m_homeUntil = 0;
    bool m_offerHome = false, m_homeSelected = false, m_directFailed = false;
};
} // namespace PaDesk
