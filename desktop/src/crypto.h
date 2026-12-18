#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <utility>

namespace PaDesk {

template <class T> struct Result {
    T value{};
    QString error;
    explicit operator bool() const { return error.isEmpty(); }
    static Result fail(QString e) { return {{}, std::move(e)}; }
};

bool initCrypto();
bool isId(const QString &value);
QString newId();
QByteArray randomBytes(int length);
QByteArray sha256(const QByteArray &data);
QString fingerprint(const QByteArray &publicKey);
QByteArray unbase64(const QString &encoded);
QByteArray compact(const QJsonObject &object);
void wipe(QByteArray &bytes);

struct Identity {
    QByteArray publicKey;
    QByteArray privateKey;
    QByteArray storageKey;

    Identity() = default;
    Identity(const Identity &) = default;
    Identity &operator=(const Identity &) = default;
    Identity(Identity &&) noexcept = default;
    Identity &operator=(Identity &&) noexcept = default;
    ~Identity();
    static Identity create();
    bool valid() const;
    Result<QByteArray> openTerminalGrant(const QByteArray &box) const;
    Result<QByteArray> prove(const QByteArray &sealedChallenge) const;
    Result<QByteArray> seal(const QJsonObject &payload, const QByteArray &peer) const;
    Result<QJsonObject> open(const QJsonObject &envelope, const QByteArray &peer) const;
    Result<QByteArray> openDriveKey(const QJsonObject &envelope, const QByteArray &peer, const QString &user) const;
    Result<QJsonObject> openSignal(const QJsonObject &envelope, const QByteArray &peer) const;
    Result<QJsonObject> openFileSignal(const QJsonObject &envelope, const QByteArray &peer) const;
private:
    Result<QJsonObject> openRouted(const QJsonObject &envelope, const QByteArray &peer, const QString &field) const;
};

struct Profile {
    Identity identity;
    QByteArray wrapped;
};

// On first login the wrapped key is only committed once server authentication succeeds.
QByteArray decodeBootstrap(const QByteArray &raw);
Result<Profile> unlockProfile(const QString &path, const QByteArray &passphrase);
QString saveProfile(const QString &path, const QByteArray &wrapped);
Result<QByteArray> encrypt(const QByteArray &plain, const QByteArray &aad, const QByteArray &key);
Result<QByteArray> decrypt(const QByteArray &box, const QByteArray &aad, const QByteArray &key);
} // namespace PaDesk

