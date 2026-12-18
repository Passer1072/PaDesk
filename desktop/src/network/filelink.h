#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QTimer>
#include <memory>

namespace PaDesk::Network {

// A connection is bound by its owner to one chat attachment and one device.
// The wire has no paths, server credentials, source filenames or message keys.
class FileLink final : public QObject {
    Q_OBJECT
public:
    explicit FileLink(bool requester, bool loopback, QObject *parent = nullptr, bool history = false);
    ~FileLink() override;
    void begin(const QString &remoteOffer = {});
    void answer(const QString &sdp);
    void candidates(const QJsonObject &payload);
    bool ready() const { return m_open && !m_closed; }
    bool invalidFrame() const { return m_invalidFrame; }
    bool request(int index, qint64 bytes);
    void reply(int index, const QByteArray &cipher, const QByteArray &hash);
    void sendHistory(QList<QByteArray> frames);
    void close();

signals:
    void localSignal(const QString &type, const QJsonObject &detail);
    void connected();
    void historyFrame(const QByteArray &bytes);
    void requested(int index);
    void received(int index, const QByteArray &cipher, const QByteArray &hash);
    void failed();

private:
    struct Wire;
    std::shared_ptr<Wire> m_wire;
    void applyRemote(const QString &sdp);
    void flushLocal();
    void flushRemote();
    void handle(bool binary, QByteArray bytes);
    void opened();
    void drain();
    void fail();
    void rejectFrame() { m_invalidFrame = true; fail(); }
    bool m_invalidFrame = false;

    QTimer m_lifetime, m_batch, m_drain;
    bool m_requester = false, m_loopback = false, m_open = false, m_closed = false;
    bool m_local = false, m_remote = false, m_gathered = false, m_sentEnd = false;
    QString m_mid;
    QSet<QString> m_seen;
    QJsonArray m_localIce, m_remoteIce;
    int m_index = -1;
    qsizetype m_expected = 0, m_sent = 0;
    QByteArray m_cipher, m_hash;
    bool m_history = false;
    QList<QByteArray> m_frames;
};

} // namespace PaDesk::Network
