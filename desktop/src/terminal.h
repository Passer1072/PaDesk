#pragma once
#include <QNetworkRequest>
#include <QPointer>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QWebSocket>
#include <memory>

namespace PaDesk {
// One local OpenSSH process, one authenticated connection, one fixed destination.
// The system client handles host verification, user authentication and shell I/O.
class CoreTerminal final : public QObject {
    Q_OBJECT
public:
    explicit CoreTerminal(QObject *parent);
    ~CoreTerminal() override;
    bool listen(QNetworkRequest request, const QString &client, const QByteArray &pin);
    static bool validUser(const QString &user);
    QStringList arguments(const QString &user) const;
    quint16 port() const { return m_listener.serverPort(); }
    void stop();
signals:
    void accessEnded();
    void failed(const QString &description);
private:
    void finish(const QString &error = {});
    void accepted();
    void flushInput();
    bool m_done = false;
    bool m_ready = false;
    bool m_flushing = false;
    QTcpServer m_listener;
    QPointer<QTcpSocket> m_socket;
    QWebSocket m_wire;
    QTimer m_deadline;
    QNetworkRequest m_request;
    QString m_client;
    QByteArray m_pin;
    std::unique_ptr<QTemporaryDir> m_files;
};
} // namespace PaDesk

