#pragma once
#include "api.h"
#include "files.h"

#include <QElapsedTimer>
#include <QHash>
#include <QTimer>

namespace PaDesk {
class Desk;
struct Job;
namespace Network {

class FileLink;

// Capture only a bounded, volatile index of files this device has already
// archived. Requesters never supply local paths. Every read is checked against
// the original per-block hash and a live, revocable PaCore authorization.
class PeerRelay final : public QObject {
public:
    explicit PeerRelay(Desk *desk);
    ~PeerRelay() override;
    void clear();
    void remember(const Job &job);
    void prepare(const Job &job);
    bool fetch(const Job &job, int index, Api::Callback done);
    void stopDownload(const QString &tid);
    void withdrawn(const QString &mid);

private:
    struct Source {
        QString peer, message, path;
        Files::Manifest manifest;
        qint64 expires = 0;
        qint64 cost = 0;
    };
    struct Session;
    using Link = std::shared_ptr<Session>;
    bool allowed(const QString &peer) const;
    bool active(const Link &link) const;
    Link make(bool requester, const QString &sid, const QString &tid,
              const QString &mid, const QString &peer);
    void close(const Link &link);
    void validate();
    void receive(const QJsonObject &event);
    void process(const QJsonObject &envelope, const QString &id, const QString &peer);
    void send(const Link &link, const QString &type, QJsonObject detail);
    void dispatch(const Link &link);
    void authorize(const Link &link, std::function<void()> accepted);
    void supply(const Link &link, int index);

    Desk *m_desk;
    QElapsedTimer m_clock;
    QTimer m_expire;
    QHash<QString, Source> m_sources;
    QHash<QString, Link> m_sessions;
    QHash<QString, qint64> m_seen;
};

} // namespace Network
} // namespace PaDesk
