#include "terminal.h"
#ifdef Q_OS_WIN
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkProxy>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QSslConfiguration>
#include <QSslError>
#include <QStandardPaths>
#include <QWebSocketHandshakeOptions>
#include <QtEndian>
#include <winsock2.h>
#include <QtCore/qt_windows.h>
#include <iphlpapi.h>
#include <vector>

namespace PaDesk {
namespace {
constexpr qint64 frame = 32768;
constexpr qint64 backlog = 512 * 1024;
const QString protocol = QStringLiteral("padesk.ssh.v1");
const QString failedText = QStringLiteral("PaCore 终端连接中断，请重新打开 SSH。");
// Match both sides of the accepted connection, and the actual executable of the
// connecting process. A different local program cannot take the first socket.
bool expectedClient(QTcpSocket *socket, const QString &client) {
    if (!socket || socket->peerAddress() != QHostAddress::LocalHost || client.isEmpty()) return false;
    DWORD size = 0;
    if (GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0)
            != ERROR_INSUFFICIENT_BUFFER || !size || size > 16 * 1024 * 1024) return false;
    std::vector<unsigned char> bytes(size + 16384);
    size = static_cast<DWORD>(bytes.size());
    if (GetExtendedTcpTable(bytes.data(), &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0)
            != NO_ERROR) return false;
    const auto *table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID *>(bytes.data());
    for (DWORD i = 0; i != table->dwNumEntries; ++i) {
        const auto &conn = table->table[i];
        if (conn.dwState != MIB_TCP_STATE_ESTAB || conn.dwLocalAddr != 0x0100007f ||
            conn.dwRemoteAddr != 0x0100007f || qFromBigEndian(quint16(conn.dwLocalPort)) != socket->peerPort()
            || qFromBigEndian(quint16(conn.dwRemotePort)) != socket->localPort()) continue;
        auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, conn.dwOwningPid);
        if (!process) return false;
        wchar_t path[2048];
        DWORD length = 2048;
        const bool match = QueryFullProcessImageNameW(process, 0, path, &length)
            && QFileInfo(QString::fromWCharArray(path, length)).canonicalFilePath()
                .compare(client, Qt::CaseInsensitive) == 0;
        CloseHandle(process);
        return match;
    }
    return false;
}
}
CoreTerminal::CoreTerminal(QObject *parent) : QObject(parent) {
    m_listener.setProxy(QNetworkProxy::NoProxy);
    m_listener.setMaxPendingConnections(1);
    m_wire.setProxy(QNetworkProxy::NoProxy);
    m_wire.setReadBufferSize(backlog);
    m_wire.setMaxAllowedIncomingFrameSize(frame);
    m_wire.setMaxAllowedIncomingMessageSize(frame);
    m_wire.setOutgoingFrameSize(frame);
    m_deadline.setSingleShot(true);
    connect(&m_deadline, &QTimer::timeout, this, [this] {
        finish(QStringLiteral("SSH 连接超时，请检查系统终端和网络。"));
    });
    connect(&m_listener, &QTcpServer::newConnection, this, &CoreTerminal::accepted);
    connect(&m_wire, &QWebSocket::sslErrors, this, [this](const QList<QSslError> &errors) {
        if (m_pin.size() != 32) return;
        // Only trust the exact pinned, current LAN leaf. Never exempt a
        // hostname, expiration or revocation failure.
        bool exact = false;
        for (const auto &error : errors) {
            if (error.error() != QSslError::SelfSignedCertificate &&
                    error.error() != QSslError::SelfSignedCertificateInChain &&
                    error.error() != QSslError::UnableToGetLocalIssuerCertificate &&
                    error.error() != QSslError::UnableToVerifyFirstCertificate &&
                    error.error() != QSslError::CertificateUntrusted) return;
            if (!error.certificate().isNull() && error.certificate().digest(QCryptographicHash::Sha256) == m_pin)
                exact = true;
        }
        if (exact) m_wire.ignoreSslErrors(errors);
    });
    connect(&m_wire, &QWebSocket::connected, this, [this] {
        if (m_done || !m_socket || m_wire.subprotocol() != protocol ||
            (!m_pin.isEmpty() && m_wire.sslConfiguration().peerCertificate().digest(QCryptographicHash::Sha256) != m_pin))
            return finish(QStringLiteral("SSH 通道身份核验未通过。"));
        m_ready = true;
        m_deadline.stop();
        flushInput();
    });
    connect(&m_wire, &QWebSocket::bytesWritten, this, &CoreTerminal::flushInput, Qt::QueuedConnection);
    connect(&m_wire, &QWebSocket::binaryMessageReceived, this, [this](const QByteArray &data) {
        if (m_done || !m_ready || !m_socket || data.isEmpty() || data.size() > frame
            || m_socket->bytesToWrite() + data.size() > backlog
            || m_socket->write(data) != data.size()) finish(failedText);
    });
    connect(&m_wire, &QWebSocket::textMessageReceived, this, [this] { finish(failedText); });
    connect(&m_wire, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
        // The TLS backend may report a socket error before disconnected(),
        // even when the server's WebSocket close frame was already parsed.
        if (m_done) return;
        if (m_ready && m_wire.closeCode() == QWebSocketProtocol::CloseCodePolicyViolated) {
            emit accessEnded();
            return finish();
        }
        if (error == QAbstractSocket::RemoteHostClosedError && m_ready) return;
        finish(failedText);
    });
    connect(&m_wire, &QWebSocket::disconnected, this, [this] {
        if (!m_done && m_ready && m_wire.closeCode() == QWebSocketProtocol::CloseCodePolicyViolated) {
            emit accessEnded();
            return finish();
        }
        finish(m_ready && m_wire.closeCode() == QWebSocketProtocol::CloseCodeNormal
            ? QString{} : failedText);
    });
}
CoreTerminal::~CoreTerminal() {
    QObject::disconnect(&m_wire, nullptr, this, nullptr);
    if (m_socket) QObject::disconnect(m_socket, nullptr, this, nullptr);
    m_wire.abort();
}
bool CoreTerminal::validUser(const QString &user) {
    static const QRegularExpression valid(QStringLiteral(R"(\A[a-zA-Z_][a-zA-Z0-9_.-]{0,63}\z)"));
    return valid.match(user).hasMatch();
}
bool CoreTerminal::listen(QNetworkRequest request, const QString &client, const QByteArray &pin) {
    const QUrl url = request.url();
    if constexpr (sizeof(PADESK_CORE_HOST_KEY) <= 1) return false;
    if (m_done || m_files || url.scheme() != "wss" || url.path() != "/v1/terminal/ssh"
        || url.hasQuery() || url.hasFragment() || !url.userInfo().isEmpty()
        || request.rawHeader("Authorization").size() != 74 || !request.rawHeader("Authorization").startsWith("PaDeskSSH ")
        || (!pin.isEmpty() && pin.size() != 32)) return false;
    m_client = QFileInfo(client).canonicalFilePath();
    if (m_client.isEmpty()) return false;
    m_pin = pin;
    m_request = std::move(request);
    const auto root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (root.isEmpty() || !QDir().mkpath(root)) return false;
    m_files = std::make_unique<QTemporaryDir>(QDir(root).filePath("ssh-XXXXXX"));
    if (!m_files->isValid() || m_files->path().contains(QRegularExpression(QStringLiteral("[;\"%$\r\n]")))) return false;
    QFile known(m_files->filePath("known_hosts"));
    const QByteArray host = "pacore.invalid ssh-ed25519 " PADESK_CORE_HOST_KEY "\n";
    if (!known.open(QIODevice::NewOnly | QIODevice::WriteOnly) || known.write(host) != host.size() || !known.flush()) return false;
    known.close();
    if (!m_listener.listen(QHostAddress::LocalHost, 0)) return false;
    m_deadline.start(18000);
    return true;
}
QStringList CoreTerminal::arguments(const QString &user) const {
    if (!validUser(user) || !m_listener.isListening() || m_done || !m_files) return {};
    return {"-F", "none", "-o", "HostKeyAlias=pacore.invalid",
        "-o", "StrictHostKeyChecking=yes", "-o", "UserKnownHostsFile=\"" + m_files->filePath("known_hosts") + "\"",
        "-o", "GlobalKnownHostsFile=none", "-o", "HostKeyAlgorithms=ssh-ed25519",
        "-o", "CheckHostIP=no", "-o", "UpdateHostKeys=no", "-o", "ForwardAgent=no",
        "-o", "ClearAllForwardings=yes", "-o", "PermitLocalCommand=no", "-o", "ServerAliveInterval=30",
        "-o", "ServerAliveCountMax=3", "-p", QString::number(port()), "-l", user, "127.0.0.1"};
}
void CoreTerminal::accepted() {
    auto *socket = m_listener.nextPendingConnection();
    if (!socket) return;
    if (m_done || m_socket || !expectedClient(socket, m_client)) {
        socket->abort();
        socket->deleteLater();
        return;
    }
    m_listener.close();
    m_socket = socket;
    socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    socket->setReadBufferSize(backlog);
    connect(socket, &QTcpSocket::disconnected, this, &CoreTerminal::stop);
    connect(socket, &QTcpSocket::readyRead, this, &CoreTerminal::flushInput);
    QWebSocketHandshakeOptions options;
    options.setSubprotocols({protocol});
    m_wire.open(m_request, options);
    m_request = QNetworkRequest();
}
void CoreTerminal::flushInput() {
    if (!m_ready || m_done || !m_socket || m_flushing) return;
    QScopedValueRollback<bool> guard(m_flushing, true);
    while (!m_done && m_socket && m_socket->bytesAvailable() && m_wire.bytesToWrite() <= backlog - frame) {
        const QByteArray data = m_socket->read(frame);
        if (data.isEmpty() || m_wire.sendBinaryMessage(data) != data.size()) return finish(failedText);
    }
}
void CoreTerminal::stop() { finish(); }
void CoreTerminal::finish(const QString &error) {
    if (m_done) return;
    m_done = true;
    m_deadline.stop();
    m_listener.close();
    if (m_socket) m_socket->disconnectFromHost();
    m_wire.abort();
    if (!error.isEmpty()) emit failed(error);
    deleteLater();
}
} // namespace PaDesk
#endif



