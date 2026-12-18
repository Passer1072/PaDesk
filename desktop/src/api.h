#pragma once
#include <QElapsedTimer>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QUrl>
#include <functional>

namespace PaDesk {
struct Response {
    int status = 0;
    QByteArray data;
    QByteArray sha;
    QString error;
    QJsonObject json;
    bool noRtcRoute = false;
    bool ok() const { return status >= 200 && status < 300 && error.isEmpty(); }
    bool gatewayUnavailable() const {
        return status == 502 || status == 503 || status == 504 ||
               (status >= 520 && status <= 526) || status == 530;
    }
    bool retryable() const { return status == 0 || status == 408 || status == 429 || (status >= 500 && status <= 504); }
};

class Api final : public QObject {
    Q_OBJECT
public:
    using Callback = std::function<void(Response)>;
    using ChunkHandler = std::function<void(const QByteArray &, const QString &, const QByteArray &,
                                            const QByteArray &, Callback)>;
    explicit Api(QObject *parent = nullptr);
    ~Api() override;
    static QString normalizedServer(const QString &input);
    static QString profileScope(const QString &input);
    static bool isLan(const QUrl &origin);
    static bool isPreset(const QUrl &origin);
    static QString defaultServer();
    static QVariantList presets();
    static bool pinConfigured();
    void setServer(const QString &origin);
    void setToken(const QByteArray &token);
    void reset();
    void logout();
    void get(const QString &path, Callback done);
    void post(const QString &path, const QJsonObject &body, Callback done);
    void remove(const QString &path, Callback done);
    void allowArchive(bool allowed) { m_archiveAllowed = allowed; }
    void setChunkHandler(ChunkHandler handler);
    void probeArchive();
    void fetchChunk(const QByteArray &method, const QString &path, const QByteArray &body,
                    const QByteArray &sha, Callback done);
signals:
    void connectivityChanged(bool online);
    void sessionExpired();
    void sessionReset();
private:
    friend class Desk;
    void probeHealth(Callback done);
    void fallbackFile(const QString &id, qint64 size, const QByteArray &body,
                      const QByteArray &sha, Callback done);
    void request(const QUrl &origin, const QByteArray &method, const QString &path,
                 const QByteArray &body, const QByteArray &sha, bool binary, Callback done,
                 int probeTimeoutMs = 0);
    QNetworkAccessManager m_net, m_lan;
    QUrl m_fastArchive;
    QElapsedTimer m_lastProbe;
    quint64 m_routeGeneration = 0;
    QUrl m_origin;
    QByteArray m_token;
    quint64 m_generation = 0;
    ChunkHandler m_bridge;
    bool m_archiveAllowed = false;
};
} // namespace PaDesk
