#include "crypto.h"
#include "network/blockhash.h"
#include <limits>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUuid>
#include <sodium.h>
#ifdef Q_OS_WIN
#include <windows.h>
#include <dpapi.h>
#endif

namespace PaDesk {
namespace {
using Byte = unsigned char;
Byte *out(QByteArray &x) { return reinterpret_cast<Byte *>(x.data()); }
const Byte *in(const QByteArray &x) { return reinterpret_cast<const Byte *>(x.constData()); }
constexpr qsizetype nonceSize = crypto_aead_xchacha20poly1305_ietf_NPUBBYTES;
constexpr qsizetype tagSize = crypto_aead_xchacha20poly1305_ietf_ABYTES;
constexpr qsizetype keySize = crypto_aead_xchacha20poly1305_ietf_KEYBYTES;
const QByteArray profileMagic("PADESK-KEY-1");
const QByteArray vaultAad("PaDesk-v1/device-private-and-storage-keys");

#ifdef Q_OS_WIN
QByteArray protect(const QByteArray &input, bool encrypting) {
    DATA_BLOB src{static_cast<DWORD>(input.size()), const_cast<Byte *>(in(input))}, dst{};
    const BOOL ok = encrypting
        ? CryptProtectData(&src, L"PaDesk device", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &dst)
        : CryptUnprotectData(&src, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &dst);
    if (!ok) return {};
    const QByteArray result(reinterpret_cast<char *>(dst.pbData), dst.cbData);
    sodium_memzero(dst.pbData, dst.cbData);
    LocalFree(dst.pbData);
    return result;
}
#else
QByteArray protect(const QByteArray &input, bool) { return input; }
#endif
} // namespace

bool initCrypto() { return sodium_init() >= 0; }
bool isId(const QString &id) {
    static const QRegularExpression pattern(QStringLiteral("\\A[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}\\z"));
    return pattern.match(id).hasMatch();
}
QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
QByteArray randomBytes(int n) {
    QByteArray bytes(n, Qt::Uninitialized);
    randombytes_buf(bytes.data(), n);
    return bytes;
}
void wipe(QByteArray &bytes) {
    if (!bytes.isEmpty() && bytes.isDetached())
        sodium_memzero(bytes.data(), static_cast<size_t>(bytes.size()));
    bytes.clear();
}
QByteArray sha256(const QByteArray &content) {
    return Network::BlockHash::digest(content);
}
QString fingerprint(const QByteArray &publicKey) {
    if (publicKey.size() != crypto_box_PUBLICKEYBYTES) return {};
    const auto digest = sha256(publicKey).toHex().toUpper();
    QStringList parts;
    for (int i = 0; i < digest.size(); i += 8)
        parts.append(QString::fromLatin1(digest.mid(i, 8)));
    return parts.join(u' ');
}
QByteArray unbase64(const QString &value) {
    const auto raw = value.toLatin1();
    const auto decoded = QByteArray::fromBase64Encoding(raw, QByteArray::AbortOnBase64DecodingErrors);
    return decoded && decoded.decoded.toBase64() == raw ? decoded.decoded : QByteArray{};
}
QByteArray compact(const QJsonObject &object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

Identity::~Identity() {
    wipe(privateKey);
    wipe(storageKey);
}
Identity Identity::create() {
    Identity id;
    id.publicKey.resize(crypto_box_PUBLICKEYBYTES);
    id.privateKey.resize(crypto_box_SECRETKEYBYTES);
    crypto_box_keypair(out(id.publicKey), out(id.privateKey));
    id.storageKey = randomBytes(keySize);
    return id;
}
bool Identity::valid() const {
    return publicKey.size() == crypto_box_PUBLICKEYBYTES && privateKey.size() == crypto_box_SECRETKEYBYTES
        && storageKey.size() == keySize;
}

Result<QByteArray> Identity::prove(const QByteArray &box) const {
    QByteArray plain(32, Qt::Uninitialized);
    if (!valid() || box.size() != crypto_box_SEALBYTES + 32 ||
        crypto_box_seal_open(out(plain), in(box), box.size(), in(publicKey), in(privateKey)) != 0)
        return Result<QByteArray>::fail(QStringLiteral("登录挑战验证失败，请确认核心地址。"));
    return {plain, {}};
}

Result<QByteArray> Identity::openTerminalGrant(const QByteArray &box) const {
    // Distinct from the 32-byte login challenge, including the terminating NUL.
    constexpr auto label = "PaDesk-SSH-grant-v1";
    constexpr qsizetype labelSize = sizeof("PaDesk-SSH-grant-v1");
    QByteArray plain(labelSize + 32, Qt::Uninitialized);
    const bool validGrant = valid() && box.size() == crypto_box_SEALBYTES + plain.size()
        && crypto_box_seal_open(out(plain), in(box), box.size(), in(publicKey), in(privateKey)) == 0
        && sodium_memcmp(plain.constData(), label, labelSize) == 0;
    QByteArray secret;
    if (validGrant) secret = QByteArray(plain.constData() + labelSize, 32);
    wipe(plain);
    if (!validGrant) return Result<QByteArray>::fail(QStringLiteral("无法验证 SSH 授权，请重新连接。"));
    return {std::move(secret), {}};
}

Result<QByteArray> Identity::seal(const QJsonObject &payload, const QByteArray &peer) const {
    const auto value = compact(payload);
    if (!valid() || peer.size() != crypto_box_PUBLICKEYBYTES || value.size() > 6 * 1024 * 1024 - 1024)
        return Result<QByteArray>::fail(QStringLiteral("消息过长或设备密钥无效。"));
    const auto nonce = randomBytes(crypto_box_NONCEBYTES);
    QByteArray output(value.size() + crypto_box_MACBYTES, Qt::Uninitialized);
    if (crypto_box_easy(out(output), in(value), value.size(), in(nonce), in(peer), in(privateKey)) != 0)
        return Result<QByteArray>::fail(QStringLiteral("无法使用该设备的公钥。"));
    return {(nonce + output).toBase64(), {}};
}

Result<QJsonObject> Identity::openRouted(const QJsonObject &envelope, const QByteArray &peer, const QString &field) const {
    const bool drive = field == "drive";
    const auto box = unbase64(envelope[drive ? QStringLiteral("body") : field].toString());
    const auto invalid = Result<QJsonObject>::fail(QStringLiteral("消息身份或密文完整性校验失败。"));
    if (!valid() || peer.size() != crypto_box_PUBLICKEYBYTES ||
        box.size() < crypto_box_NONCEBYTES + crypto_box_MACBYTES || box.size() > 6 * 1024 * 1024)
        return invalid;
    QByteArray plain(box.size() - crypto_box_NONCEBYTES - crypto_box_MACBYTES, Qt::Uninitialized);
    if (crypto_box_open_easy(out(plain), in(box) + crypto_box_NONCEBYTES,
                             box.size() - crypto_box_NONCEBYTES, in(box), in(peer), in(privateKey)) != 0)
        return invalid;
    const auto object = QJsonDocument::fromJson(plain).object();
    wipe(plain);
    if (object["v"].toInt() != 1) return invalid;
    for (const auto *key : {drive ? "key_id" : "id", "from", "to"})
        if (!isId(object[key].toString()) || object[key] != envelope[key]) return invalid;
    return {object, {}};
}
Result<QByteArray> Identity::openDriveKey(const QJsonObject &envelope, const QByteArray &peer, const QString &user) const {
    const auto invalid = Result<QByteArray>::fail(QStringLiteral("云盘密钥信封未通过身份校验。"));
    if (!isId(user) || envelope["body"].toString().size() > 4096) return invalid;
    const auto opened = openRouted(envelope, peer, "drive");
    if (!opened || opened.value["kind"] != "drive-key" || opened.value["user_id"] != user) return invalid;
    const auto key = unbase64(opened.value["key"].toString());
    if (key.size() != 32) return invalid;
    return {key, {}};
}
Result<QJsonObject> Identity::openSignal(const QJsonObject &envelope, const QByteArray &peer) const {
    const auto invalid = Result<QJsonObject>::fail(QStringLiteral("会话信令未通过验证。"));
    if (envelope["kind"] != "remote" || envelope["payload"].toString().size() > 110000) return invalid;
    const auto opened = openRouted(envelope, peer, "payload");
    if (!opened || opened.value["kind"] != "remote" || !isId(opened.value["sid"].toString()) ||
        !opened.value["t"].isString() || opened.value["at"].toInteger() <= 0) return invalid;
    return opened;
}
Result<QJsonObject> Identity::openFileSignal(const QJsonObject &envelope, const QByteArray &peer) const {
    const auto invalid = Result<QJsonObject>::fail(QStringLiteral("直传信令未通过验证。"));
    if (envelope["kind"] != "files" || envelope["payload"].toString().size() > 110000) return invalid;
    const auto opened = openRouted(envelope, peer, "payload");
    if (!opened || opened.value["kind"] != "files" || !isId(opened.value["sid"].toString()) ||
        !isId(opened.value["tid"].toString()) || !isId(opened.value["mid"].toString()) ||
        !opened.value["t"].isString() || opened.value["at"].toInteger() <= 0) return invalid;
    return opened;
}

Result<QJsonObject> Identity::open(const QJsonObject &envelope, const QByteArray &peer) const {
    const auto opened = openRouted(envelope, peer, "body");
    if (!opened) return opened;
    const auto invalid = Result<QJsonObject>::fail(QStringLiteral("消息载荷格式错误。"));
    const auto &object = opened.value;
    if (!object["text"].isString()) return invalid;
    const QString kind = object["kind"].toString();
    if (kind == "text") {
        if (!envelope["transfer_id"].toString().isEmpty() || object.contains("attachment")) return invalid;
    } else {
        static const QStringList kinds{"file", "image", "video", "voice", "folder"};
        const QString transfer = envelope["transfer_id"].toString();
        if (!kinds.contains(kind) || !isId(transfer) ||
            object["attachment"].toObject()["id"].toString() != transfer) return invalid;
    }
    return {object, {}};
}

Result<QByteArray> encrypt(const QByteArray &plain, const QByteArray &aad, const QByteArray &key) {
    if (key.size() != keySize) return Result<QByteArray>::fail(QStringLiteral("加密密钥长度无效。"));
    if (plain.size() > std::numeric_limits<qsizetype>::max() - nonceSize - tagSize)
        return Result<QByteArray>::fail(QStringLiteral("数据过大。"));
    // The 24-byte nonce and ciphertext share one allocation but never overlap.
    QByteArray box(nonceSize + plain.size() + tagSize, Qt::Uninitialized);
    auto *base = out(box);
    randombytes_buf(base, nonceSize);
    if (crypto_aead_xchacha20poly1305_ietf_encrypt(
            base + nonceSize, nullptr, in(plain), plain.size(), in(aad), aad.size(), nullptr, base, in(key)) != 0)
        return Result<QByteArray>::fail(QStringLiteral("无法安全加密数据。"));
    return {std::move(box), {}};
}

Result<QByteArray> decrypt(const QByteArray &box, const QByteArray &aad, const QByteArray &key) {
    const auto invalid = Result<QByteArray>::fail(QStringLiteral("数据损坏，认证校验未通过。"));
    if (key.size() != keySize || box.size() < nonceSize + tagSize) return invalid;
    QByteArray plain(box.size() - nonceSize - tagSize, Qt::Uninitialized);
    if (crypto_aead_xchacha20poly1305_ietf_decrypt(
            out(plain), nullptr, nullptr, in(box) + nonceSize, box.size() - nonceSize,
            in(aad), aad.size(), in(box), in(key)) != 0)
        return invalid;
    return {plain, {}};
}

QByteArray decodeBootstrap(const QByteArray &raw) {
#ifdef Q_OS_WIN
    if (raw.isEmpty() || raw.size() > 16384) return {};
    auto bytes = protect(raw, false);
    if (bytes.size() < 16 || bytes.size() > 512 || bytes.contains('\0') ||
        bytes.contains('\n') || bytes.contains('\r')) {
        wipe(bytes);
        return {};
    }
    return bytes;
#else
    Q_UNUSED(raw)
    return {};
#endif
}
Result<Profile> unlockProfile(const QString &path, const QByteArray &passphrase) {
    QByteArray raw;
    const bool exists = QFileInfo::exists(path);
    if (exists) {
        QFile file(path);
        if (QFileInfo(path).isSymLink() || !file.open(QIODevice::ReadOnly) || file.size() > 16384)
            return Result<Profile>::fail(QStringLiteral("无法打开本机设备密钥。"));
        raw = protect(file.readAll(), false);
        if (!raw.startsWith(profileMagic) || raw.size() != profileMagic.size() + crypto_pwhash_SALTBYTES + 64 + nonceSize + tagSize)
            return Result<Profile>::fail(QStringLiteral("设备密钥损坏或不属于当前系统用户。"));
    }
    const QByteArray salt = exists ? raw.mid(profileMagic.size(), crypto_pwhash_SALTBYTES)
                                   : randomBytes(crypto_pwhash_SALTBYTES);
    QByteArray k(keySize, Qt::Uninitialized);
    if (crypto_pwhash(out(k), k.size(), passphrase.constData(), passphrase.size(), in(salt),
                       crypto_pwhash_OPSLIMIT_INTERACTIVE, crypto_pwhash_MEMLIMIT_INTERACTIVE,
                       crypto_pwhash_ALG_ARGON2ID13) != 0)
        return Result<Profile>::fail(QStringLiteral("内存不足，无法解锁本机密钥。"));
    Profile data;
    if (exists) {
        auto plain = decrypt(raw.mid(profileMagic.size() + crypto_pwhash_SALTBYTES), vaultAad, k);
        wipe(k);
        if (!plain || plain.value.size() != 64)
            return Result<Profile>::fail(QStringLiteral("账号密码不能解锁本机设备密钥。"));
        data.identity.privateKey = plain.value.left(32);
        data.identity.storageKey = plain.value.mid(32);
        wipe(plain.value);
        data.identity.publicKey.resize(crypto_box_PUBLICKEYBYTES);
        crypto_scalarmult_base(out(data.identity.publicKey), in(data.identity.privateKey));
    } else {
        data.identity = Identity::create();
        auto privateData = data.identity.privateKey + data.identity.storageKey;
        const auto box = encrypt(privateData, vaultAad, k);
        wipe(privateData);
        wipe(k);
        data.wrapped = protect(profileMagic + salt + box.value, true);
        if (data.wrapped.isEmpty()) return Result<Profile>::fail(QStringLiteral("操作系统无法保护本机密钥。"));
    }
    return {std::move(data), {}};
}

QString saveProfile(const QString &path, const QByteArray &wrapped) {
    if (wrapped.isEmpty()) return {};
    QSaveFile file(path);
    if (QFileInfo::exists(path) || !file.open(QIODevice::WriteOnly))
        return QStringLiteral("设备密钥已存在，或本机目录不可写。");
#ifndef Q_OS_WIN
    if (!file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner))
        return QStringLiteral("无法收紧本地密钥文件权限。");
#endif
    if (file.write(wrapped) != wrapped.size() || !file.commit())
        return QStringLiteral("本机密钥保存失败，请检查存储空间。");
    return {};
}
} // namespace PaDesk

