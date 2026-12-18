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
QByteArray epochSecret(const QByteArray &driveKey, const QString &user, const QString &keyId, const QString &secret);
QString fingerprint(const QByteArray &publicKey);
QByteArray unbase64(const QString &encoded);
QByteArray compact(const QJsonObject &object);
Result<QJsonObject> checkedMessage(const QJsonObject &object, const QJsonObject &envelope);
void wipe(QByteArray &bytes);

struct HistoryKey {
    QByteArray publicKey;
    QByteArray secretKey;
    ~HistoryKey() { wipe(secretKey); }
    static HistoryKey derive(const QString &owner, const QString &keyId, const QByteArray &drive);
    Result<QJsonObject> open(const QJsonObject &wire, const QByteArray &authorKey,
                             const QString &owner, const QString &keyId) const;
};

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

// A revocable, approved session. No password or password-derived verifier.
// The binding identifies the exact server, local profile and device.bin.
struct SavedLogin {
    Identity identity;
    QByteArray token;
    QString accountId, deviceId;
    qint64 expiresAt = 0;
    bool automatic = false;
    ~SavedLogin() { wipe(token); }
    bool valid() const;
    QByteArray seal(const QByteArray &binding) const;
    static SavedLogin open(const QByteArray &packet, const QByteArray &binding);
};

// On first login the wrapped key is only committed once server authentication succeeds.
QByteArray decodeBootstrap(const QByteArray &raw);
Result<Profile> unlockProfile(const QString &path, const QByteArray &passphrase, const Identity *rewrap = nullptr);
QString saveProfile(const QString &path, const QByteArray &wrapped, bool replace = false);
Result<QByteArray> encrypt(const QByteArray &plain, const QByteArray &aad, const QByteArray &key);
Result<QByteArray> decrypt(const QByteArray &box, const QByteArray &aad, const QByteArray &key);
} // namespace PaDesk

