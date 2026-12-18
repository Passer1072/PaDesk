#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <memory>

namespace PaDesk::Lab {
inline constexpr qsizetype blockSize = 4 * 1024 * 1024;
inline constexpr qsizetype totalSize = 10 * blockSize + 135;
inline constexpr auto localAddress = PADESK_LAB_LOCAL_IPV4;
inline constexpr auto peerAddress = PADESK_LAB_PEER_IPV4;

struct Failure { const char *stage; int status; };
inline void require(bool ok, const char *stage, int status = 0) {
    if (!ok) throw Failure{stage,status};
}
struct Chunk {
    QByteArray body;
    QByteArray digest;
};
class Http final {
public:
    explicit Http(QByteArray tag);
    ~Http();
    QJsonObject post(const QString &path, const QJsonObject &payload);
    void checkLab();
    QString registerSynthetic(const QByteArray &code);
    void lockRtc() { m_rtcOnly = true; }
    void put(const QString &path, const Chunk &packet);
    Chunk get(const QString &path);
    void logout();
private:
    Chunk request(const QByteArray &method, const QString &path, const Chunk &packet = {});
    QNetworkAccessManager m_net;
    QByteArray m_tag, m_token;
    bool m_verified = false, m_rtcOnly = false;
};
class Rtc final {
public:
    Rtc();
    ~Rtc();
    void connect(Http &http);
    void put(const QString &path, const Chunk &packet);
    Chunk get(const QString &path, qsizetype size);
    int rttMs() const;
private:
    struct State;
    std::shared_ptr<State> m_state;
};
} // namespace PaDesk::Lab
