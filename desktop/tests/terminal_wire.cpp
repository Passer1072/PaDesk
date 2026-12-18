// Only built explicitly for the temporary Ubuntu TLS fixture. No real user,
// shell command or credential. The external test exits at SSH host key exchange.
#include "terminal.h"
#include "crypto.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>
#include <cstdio>

int main(int argc, char **argv) {
    QCoreApplication app(argc,argv);
    app.setApplicationName("PaDesk-Terminal-QA");
    QStandardPaths::setTestModeEnabled(true);
    using namespace PaDesk;
    if (!initCrypto()) return 1;
    auto key = Identity::create();
    auto exchange = [](const QByteArray &message) {
        std::fwrite(message.constData(),1,message.size(),stdout);
        std::fputc('\n',stdout);
        std::fflush(stdout);
    };
    exchange(key.publicKey.toBase64());
    QFile input;
    if (!input.open(stdin,QIODevice::ReadOnly)) return 2;
    auto proof = key.prove(unbase64(QString::fromUtf8(input.readLine(512).trimmed())));
    if (!proof) return 11;
    exchange(proof.value.toBase64());
    wipe(proof.value);
    const auto body = QJsonDocument::fromJson(input.readLine(2048)).object();
    auto secret = key.openTerminalGrant(unbase64(body["box"].toString()));
    const auto marker = body["lab"].toString().toLatin1();
    if (!secret || marker.size() != 32 || QByteArray::fromHex(marker).toHex() != marker) return 3;
    if constexpr (sizeof(PADESK_LAB_PEER_IPV4) <= 1) return 77;
    QNetworkRequest req(QUrl("wss://" PADESK_LAB_PEER_IPV4 ":17447/v1/terminal/ssh"));
    req.setRawHeader("Authorization",QByteArray("PaDeskSSH ")+secret.value.toHex());
    wipe(secret.value);
    req.setRawHeader("X-PaDesk-Lab",marker);
    auto *session = new CoreTerminal(&app);
    const auto pin = QByteArray::fromHex(PADESK_LAN_CERT_SHA256);
    if (pin.size()!=32 || !session->listen(req,body["verifier"].toString(),pin)) return 4;
    if (!session->arguments("-o").isEmpty() || !session->arguments("bad;user").isEmpty()
        || !session->arguments("ok\n").isEmpty()) return 5;
    auto args = session->arguments("synthetic");
    if (args.isEmpty() || args.join(" ").contains("PaDeskSSH")) return 6;
    args.prepend("-G"); // print local configuration only, no socket or authentication
    QProcess check;
    check.start(qEnvironmentVariable("SystemRoot")+"/System32/OpenSSH/ssh.exe",args);
    if (!check.waitForFinished(4000) || check.exitCode()!=0) return 7;
    const auto config = check.readAllStandardOutput();
    if (!config.contains("hostkeyalias pacore.invalid") ||
        !config.contains("stricthostkeychecking true") || !config.contains("hostkeyalgorithms ssh-ed25519") ||
        !config.contains("clearallforwardings yes") || !config.contains("forwardagent no")) return 8;
    QObject::connect(session,&CoreTerminal::failed,&app,[&](const QString &reason){
        std::fprintf(stderr,"QA: %s\n",reason.toUtf8().constData());
        app.exit(9);
    });
    bool revoked = false;
    QObject::connect(session,&CoreTerminal::accessEnded,&app,[&]{revoked = true;});
    QObject::connect(session,&QObject::destroyed,&app,[&]{app.exit(revoked ? 0 : 12);});
    QTimer::singleShot(22000,&app,[]{QCoreApplication::exit(10);});
    exchange(QByteArray::number(session->port()));
    return app.exec();
}


