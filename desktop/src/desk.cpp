#include "desk.h"
#include <iterator>
#include "startup.h"
#ifdef PADESK_HAS_RTC
#include "network/peerrelay.h"
#endif
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QGuiApplication>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QSysInfo>
#include <algorithm>

namespace PaDesk {
namespace {
#ifdef Q_OS_WIN
const QString platform = "windows";
#else
const QString platform = "linux";
#endif
QString when(qint64 seconds) {
    if (seconds <= 0) return {};
    const auto moment = QDateTime::fromSecsSinceEpoch(seconds);
    return moment.toString(moment.date() == QDate::currentDate() ? "HH:mm" : "MM-dd HH:mm");
}
QString settingsPath(const QString &base) { return QDir(base).filePath("client.ini"); }
QString loginPath(const QString &base) { return QDir(base).filePath("login.bin"); }
QString profileDirectory(const QString &base, const QString &origin, const QString &user) {
    const auto profile = sha256(Api::profileScope(origin).toUtf8() + "\n" + user.toUtf8()).toHex();
    return QDir(base).filePath("profiles/" + QString::fromLatin1(profile));
}
QByteArray readLocalPacket(const QString &path) {
    QFile file(path);
    if (!Files::safeSource(path) || !QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly)) return {};
    const auto packet = file.read(16385);
    return packet.size() <= 16384 && file.atEnd() ? packet : QByteArray{};
}
QByteArray loginBinding(const QString &base, const QString &origin, const QString &user, bool test) {
    // Unlike the shared device key, a bearer grant never crosses origins.
    // Test profiles cannot be replayed in a normal installation or vice versa.
    const QUrl url(origin);
    if (origin.isEmpty() || origin != Api::normalizedServer(origin) || Api::profileScope(origin).isEmpty() ||
        user.isEmpty() || user != user.trimmed().toLower() ||
        (test ? (url.scheme() != "http" || url.host() != "127.0.0.1") : url.scheme() != "https")) return {};
    const auto profile = profileDirectory(base, origin, user);
    const auto device = readLocalPacket(QDir(profile).filePath("device.bin"));
    if (device.isEmpty()) return {};
    return sha256(QByteArray(test ? "PaDesk-test-login-1\n" : "PaDesk-login-1\n") +
                  profile.toUtf8() + '\n' + origin.toUtf8() + '\n' + user.toUtf8() + '\n' + sha256(device));
}
} // namespace

Desk::Desk(QString base, QObject *parent) : QObject(parent), m_testRoot(base) {
    m_base = base.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) : base;
#if defined(Q_OS_WIN) && PADESK_LOCAL_BOOTSTRAP
    if (base.isEmpty()) {
        const auto local = qEnvironmentVariable("LOCALAPPDATA");
        if (!local.isEmpty() && QDir::isAbsolutePath(local))
            m_bootstrapPath = QDir::fromNativeSeparators(QDir(local).filePath("PaDesk/bootstrap.bin"));
    }
#endif
    const QSettings settings(settingsPath(m_base), QSettings::IniFormat);
    m_serverUrl = settings.value("core", Api::defaultServer()).toString();
    m_loginName = settings.value("account").toString();
    m_deviceName = settings.value("device", QSysInfo::machineHostName().left(48)).toString();
    if (m_deviceName.trimmed().isEmpty()) m_deviceName = platform == "windows" ? "Windows PC" : "Linux PC";
    const QString downloads = base.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::DownloadLocation) : base;
    m_downloadDir = settings.value("downloads", QDir(downloads).filePath("PaDesk")).toString();
    m_remote = new Remote(this);
#ifdef PADESK_HAS_RTC
    m_relay = new Network::PeerRelay(this);
#endif
    m_statusText = QStringLiteral("请登录");
    loadLoginOptions();
    m_heartbeat.setInterval(25000);
    m_events.setInterval(2000);
    m_offers.setInterval(10000);
    connect(&m_offers, &QTimer::timeout, this, &Desk::pollOffers);
    m_feedTimer.setSingleShot(true);
    m_draftTimer.setSingleShot(true);
    connect(&m_draftTimer,&QTimer::timeout,this,&Desk::flushDrafts);
    m_backfill.setSingleShot(true);
    m_historyEvents.setSingleShot(true);
    connect(&m_backfill, &QTimer::timeout, this, [this] { backfill(); });
    connect(&m_historyEvents, &QTimer::timeout, this, [this] {
        if (!m_authenticated || !m_historyReady) return;
        conversations();
        sync();
        refreshUsage();
    });
    connect(&m_feedTimer, &QTimer::timeout, this, &Desk::poll);
    m_inventory.setInterval(30000);
    m_render.setInterval(120);
    m_render.setSingleShot(true);
    connect(&m_heartbeat, &QTimer::timeout, this, &Desk::heartbeat);
    connect(&m_events, &QTimer::timeout, this, [this] {
        if (m_pendingApproval) refresh();
        else if (m_authenticated) poll();
    });
    connect(&m_render, &QTimer::timeout, this, [this] { renderMessages(); renderTransfers(); });
    connect(&m_inventory, &QTimer::timeout, this, [this] {
        if (!m_authenticated) return;
        fetchDevices();
        // Keep the user's current cloud page and selection stable while browsing older files.
        if (!m_driveOpen || m_inventoryRecords.size() <= 40) refreshLibrary();
    });
    connect(&m_api, &Api::connectivityChanged, this, [this](bool reachable) {
        if (m_online == reachable) return;
        m_online = reachable;
        if (m_authenticated) m_statusText = reachable ? QStringLiteral("核心已连接") : QStringLiteral("核心连接中断");
        emit statusChanged();
    });
    connect(&m_api, &Api::sessionExpired, this, [this] {
        logout();
        fail(QStringLiteral("会话过期或设备已撤销，请重新登录。"));
    });
    if (auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        connect(app, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
            m_events.setInterval(state == Qt::ApplicationActive ? 2000 : 8000);
            if (m_authenticated && state == Qt::ApplicationActive) { poll(); markRead(); queueBackfill(); }
        });
    }
}
Desk::~Desk() {
    flushDrafts();
    wipe(m_recoveryKey);
    ++m_epoch;
    for (const auto &job : std::as_const(m_tasks)) if (job->stop) job->stop->store(true);
    if (m_recording) stopRecording(false);
    m_api.reset();
    wipe(m_tokenToSave);
    wipe(m_driveKey);
}
void Desk::changeBusy(bool value) {
    if (m_busy != value) { m_busy = value; emit statusChanged(); }
}
void Desk::fail(const QString &text) {
    if (m_errorText != text) { m_errorText = text; emit statusChanged(); }
}
void Desk::clearError() { fail({}); }
void Desk::status(const QString &text) {
    if (m_statusText != text) { m_statusText = text; emit statusChanged(); }
}

bool Desk::loginOptionsAvailable() const {
#ifdef Q_OS_WIN
    return !m_base.isEmpty() && (!m_testRoot.isEmpty() || QCoreApplication::applicationName() == "PaDesk");
#else
    return false;
#endif
}
void Desk::loadLoginOptions() {
    if (!loginOptionsAvailable()) return;
    m_startOnBoot = m_startupApplied = Startup::enabled(m_testRoot);
    const auto packet = readLocalPacket(loginPath(m_base));
    if (packet.isEmpty()) return;
    m_loginDigest = sha256(packet);
    const auto saved = SavedLogin::open(packet, loginBinding(m_base, m_serverUrl, m_loginName, !m_testRoot.isEmpty()));
    if (!saved.valid()) {
        fail(QStringLiteral("保存的登录已失效，请输入密码。"));
        return;
    }
    m_savedOrigin = m_serverUrl;
    m_savedAccount = m_loginName;
    m_savedExpiry = saved.expiresAt;
    m_savedTarget = m_rememberMe = true;
    m_savedAuto = m_autoLogin = saved.automatic;
    if (m_autoLogin) {
        // Exactly one launch attempt. Reconnecting or resuming the window
        // never starts a login, nor does editing a different account.
        QTimer::singleShot(0, this, [this, epoch = m_epoch] {
            if (epoch == m_epoch && m_autoLogin && hasSavedLogin(m_serverUrl, m_loginName))
                authenticate(m_serverUrl, m_loginName, {}, m_deviceName, {}, false, {}, true);
        });
    }
}
bool Desk::hasSavedLogin(const QString &server, const QString &account) const {
    return m_savedTarget && m_rememberMe && m_savedExpiry > QDateTime::currentSecsSinceEpoch() &&
           m_savedOrigin == Api::normalizedServer(server) && m_savedAccount == account.trimmed().toLower();
}
void Desk::loginTargetChanged(const QString &server, const QString &account) {
    if (m_busy || m_authenticated || m_pendingApproval || m_savedAccount.isEmpty()) return;
    const bool matches = m_savedOrigin == Api::normalizedServer(server) && m_savedAccount == account.trimmed().toLower();
    if (matches == m_savedTarget) return;
    m_rememberMe = m_savedTarget = matches;
    m_autoLogin = matches && m_savedAuto;
    emit loginOptionsChanged();
}
bool Desk::saveLogin(const SavedLogin &login, const QString &origin, const QString &account) {
    const auto packet = login.seal(loginBinding(m_base, origin, account, !m_testRoot.isEmpty()));
    const auto path = loginPath(m_base);
    if (packet.isEmpty() || !Files::safeSource(m_base) || (QFileInfo::exists(path) && !Files::safeSource(path)))
        return false;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(packet) != packet.size() || !file.commit()) return false;
    m_loginDigest = sha256(packet);
    m_savedTarget = true;
    m_savedOrigin = origin;
    m_savedAccount = account;
    m_savedExpiry = login.expiresAt;
    m_savedAuto = login.automatic;
    return true;
}
void Desk::forgetLogin() {
    const auto path = loginPath(m_base);
    if (!m_loginDigest.isEmpty() && QFileInfo::exists(path)) {
        // Another window may have saved a different account in the meantime.
        const auto current = readLocalPacket(path);
        if (current.isEmpty() || (sha256(current) == m_loginDigest && !QFile::remove(path))) {
            fail(QStringLiteral("无法删除本机登录授权，请检查目录权限。"));
        }
    }
    if (!m_savedAccount.isEmpty()) {
        QSettings settings(settingsPath(m_base), QSettings::IniFormat);
        if (settings.value("core").toString() == m_savedOrigin && settings.value("account").toString() == m_savedAccount)
            settings.remove("account");
    }
    m_loginDigest.clear();
    m_savedOrigin.clear();
    m_savedAccount.clear();
    m_savedExpiry = 0;
    m_savedTarget = m_savedAuto = m_rememberMe = m_autoLogin = false;
}
void Desk::setRememberMe(bool on) {
    if (!loginOptionsAvailable() || m_authenticated || m_pendingApproval || m_busy || m_rememberMe == on) return;
    if (!on && m_savedTarget) forgetLogin();
    m_rememberMe = on;
    if (!on) m_autoLogin = false;
    emit loginOptionsChanged();
}
void Desk::setAutoLogin(bool on) {
    if (!loginOptionsAvailable() || m_authenticated || m_pendingApproval || m_busy || m_autoLogin == on) return;
    if (!on && m_savedTarget && m_savedAuto) {
        const auto packet = readLocalPacket(loginPath(m_base));
        auto saved = SavedLogin::open(packet, loginBinding(m_base, m_savedOrigin, m_savedAccount, !m_testRoot.isEmpty()));
        saved.automatic = false;
        if (sha256(packet) != m_loginDigest || !saveLogin(saved, m_savedOrigin, m_savedAccount))
            return fail(QStringLiteral("未能关闭自动登录，请检查本机登录授权。"));
    }
    m_autoLogin = on;
    if (on) m_rememberMe = true;
    emit loginOptionsChanged();
}
void Desk::applyStartup(bool on) {
    QString error;
    if (Startup::setEnabled(on, m_testRoot, &error)) m_startupApplied = on;
    else fail(error);
    m_startOnBoot = m_startupApplied;
}
void Desk::setStartOnBoot(bool on) {
    if (!loginOptionsAvailable() || m_busy || m_pendingApproval || m_startOnBoot == on) return;
    // Disabling an existing shortcut never requires a working network.
    if (on != m_startupApplied && (!on || m_authenticated)) applyStartup(on);
    else m_startOnBoot = on;
    emit loginOptionsChanged();
}
void Desk::commitLoginOptions(qint64 expires) {
    if (loginOptionsAvailable()) {
        if (m_rememberMe) {
            const SavedLogin login{m_identity, m_tokenToSave, m_accountId, m_deviceId, expires, m_autoLogin};
            if (!(m_restoringLogin && m_autoLogin == m_savedAuto) && !saveLogin(login, m_serverUrl, m_loginName)) {
                forgetLogin();
                fail(QStringLiteral("登录成功，但无法安全保存，请下次手动登录。"));
            }
        } else if (!m_loginDigest.isEmpty()) forgetLogin();
        if (m_startOnBoot != m_startupApplied) applyStartup(m_startOnBoot);
    }
    wipe(m_tokenToSave);
    QSettings settings(settingsPath(m_base), QSettings::IniFormat);
    settings.setValue("core", m_serverUrl);
    if (!loginOptionsAvailable() || m_rememberMe) settings.setValue("account", m_loginName);
    else settings.remove("account");
    settings.setValue("device", m_deviceName);
    emit loginOptionsChanged();
}
void Desk::cancelLogin() {
    if (m_restoringLogin && !m_authenticated) stopRestore({}, false);
}
void Desk::stopRestore(const QString &error, bool discard) {
    ++m_epoch;
    m_api.reset();
    m_identity = {};
    wipe(m_tokenToSave);
    m_lock.reset();
    m_store.close();
    m_restoringLogin = false;
    m_online = false;
    changeBusy(false);
    status(QStringLiteral("请登录"));
    fail(error);
    if (discard) forgetLogin();
    emit loginOptionsChanged();
}
void Desk::waitForGateway(quint64 epoch, int attempt, const QString &reason) {
    if (!m_restoringLogin || epoch != m_epoch) return;
    // Wait inside this launch only. No password, token, or device data goes to /health.
    static constexpr int delays[] = {4000, 8000, 16000, 30000, 30000};
    if (attempt >= int(std::size(delays))) return stopRestore(reason, false);
    QTimer::singleShot(delays[attempt], this, [this, epoch, attempt, reason] {
        if (!m_restoringLogin || epoch != m_epoch) return;
        m_api.probeHealth([this, epoch, attempt, reason](Response health) {
            if (!m_restoringLogin || epoch != m_epoch) return;
            if (health.ok() && health.status == 200 && health.json["ok"].toBool() &&
                health.json["version"].toInt() == 1 &&
                (!health.json.contains("upgrading") || health.json["upgrading"] == false)) {
                ++m_epoch;
                clearError();
                if (m_restoringLogin) restoreLogin(false);
                return;
            }
            if (!health.ok() && !health.gatewayUnavailable() && health.status != 0)
                return stopRestore(health.error, false);
            waitForGateway(epoch, attempt + 1, reason);
        });
    });
}
void Desk::restoreLogin(bool allowGatewayWait) {
    const auto packet = readLocalPacket(loginPath(m_base));
    const auto granted = SavedLogin::open(packet, loginBinding(m_base, m_serverUrl, m_loginName, !m_testRoot.isEmpty()));
    if (!granted.valid() || sha256(packet) != m_loginDigest)
        return stopRestore(QStringLiteral("本机登录已失效，请输入密码。"), true);
    m_restoringLogin = true;
    emit loginOptionsChanged();
    if (!m_restoringLogin) return;
    status(QStringLiteral("正在验证已保存的登录…"));
    if (!m_restoringLogin) return;
    m_api.setToken(granted.token);
    QTimer::singleShot(10000, this, [this, epoch = m_epoch] {
        if (m_restoringLogin && m_epoch == epoch)
            stopRestore(QStringLiteral("登录超时，请检查网络后手动登录。"), false);
    });
    // Only /auth/me may carry the saved grant until the approved identity is verified.
    m_api.get("/auth/me", [this, granted, allowGatewayWait](Response response) {
        if (allowGatewayWait && response.gatewayUnavailable() && m_autoLogin && m_savedAuto) {
            const auto epoch = ++m_epoch; // invalidate the original authentication deadline
            m_api.reset();
            if (!m_restoringLogin || epoch != m_epoch) return;
            fail(response.error + QStringLiteral(" 正在等待恢复，可取消。"));
            QTimer::singleShot(120000, this, [this, epoch, reason = response.error] {
                if (m_restoringLogin && epoch == m_epoch) stopRestore(reason, false);
            });
            return waitForGateway(epoch, 0, response.error);
        }
        if (!response.ok()) return stopRestore(response.error, response.status == 401 || response.status == 403);
        const auto device = response.json["device"].toObject(), user = response.json["user"].toObject();
        if (user["id"] != granted.accountId || user["username"] != m_loginName ||
            device["id"] != granted.deviceId || device["user_id"] != granted.accountId ||
            device["platform"] != platform || device["status"] != "active" ||
            unbase64(device["public_key"].toString()) != granted.identity.publicKey ||
            response.json["expires_at"].toInteger() != granted.expiresAt || !granted.valid())
            return stopRestore(QStringLiteral("账号或设备授权不匹配，请重新登录。"), true);
        const auto error = m_store.open(m_profilePath, granted.identity.storageKey);
        if (!error.isEmpty()) return stopRestore(error, false);
        m_identity = granted.identity;
        m_tokenToSave = granted.token;
        acceptSession(response.json);
        m_restoringLogin = false;
        changeBusy(false);
        emit loginOptionsChanged();
    });
}

bool Desk::bootstrapAvailable(const QString &server) const {
    const QUrl origin(Api::normalizedServer(server));
    if (m_bootstrapPath.isEmpty() || !Api::isPreset(origin))
        return false;
    const QFileInfo file(m_bootstrapPath);
    return file.isFile() && file.size() > 0 && file.size() <= 16384 && Files::safeSource(m_bootstrapPath);
}
void Desk::login(const QString &server, const QString &account, const QString &password, const QString &name) {
    authenticate(server, account, password, name, {}, false);
}
void Desk::loginAfterChange(const QString &server, const QString &account, const QString &password,
                            const QString &name, const QString &oldPassword) {
    if (!m_localLocked || oldPassword.isEmpty() || password.isEmpty()) return;
    authenticate(server, account, password, name, {}, false, oldPassword);
}
void Desk::registerAccount(const QString &server, const QString &account, const QString &password,
                           const QString &name, const QString &code) {
    authenticate(server, account, password, name, code.trimmed(), true);
}
void Desk::authenticate(const QString &server, const QString &account, const QString &password,
                        const QString &name, const QString &code, bool registering, const QString &localPassword,
                        bool launch) {
    if (m_busy || m_authenticated || m_pendingApproval) return;
    clearError();
    const QString origin = Api::normalizedServer(server);
    const QString user = account.trimmed().toLower();
    loginTargetChanged(origin, user);
    if (!registering && password.isEmpty() && m_savedTarget && m_rememberMe &&
        m_savedExpiry <= QDateTime::currentSecsSinceEpoch()) {
        forgetLogin();
        emit loginOptionsChanged();
        return fail(QStringLiteral("保存的登录已过期，请输入密码。"));
    }
    const bool restore = !registering && password.isEmpty() && hasSavedLogin(origin, user);
    static const QRegularExpression accountFormat(QStringLiteral(R"(\A[a-z0-9_.-]{3,32}\z)"));
    if (origin.isEmpty()) return fail(QStringLiteral("请输入不带路径的 HTTPS 核心地址。"));
    if (Api::isLan(QUrl(origin)) && !Api::pinConfigured())
        return fail(QStringLiteral("此版本未配置内网证书指纹。"));
    if (!accountFormat.match(user).hasMatch()) return fail(QStringLiteral("用户名需为 3 至 32 个英文字母、数字、点、横线或下划线。"));
    if (!restore && (password.toUcs4().size() < 12 || password.toUtf8().size() > 1024))
        return fail(QStringLiteral("密码需至少 12 个字符，最多 1024 字节。"));
    if (name.trimmed().isEmpty() || name.trimmed().size() > 64)
        return fail(QStringLiteral("设备名称需为 1 至 64 个字符。"));
    if (registering && code.isEmpty() && !bootstrapAvailable(origin)) return fail(QStringLiteral("请输入初始化码或注册邀请码。"));
    if (registering) {
        // Credentials entered on the registration page are never an opt-in.
        m_rememberMe = m_autoLogin = false;
        m_startOnBoot = m_startupApplied;
        emit loginOptionsChanged();
    }
    ++m_epoch;
    wipe(m_tokenToSave);
    wipe(m_recoveryKey);
    m_opaque = false;
    m_lock.reset();
    m_store.close();
    m_api.setServer(origin);
    m_serverUrl = origin;
    m_loginName = user;
    m_deviceName = name.trimmed();
    // The approved public and pinned LAN origin address the same account and device key.
    m_profilePath = profileDirectory(m_base, origin, user);
    if (!QDir().mkpath(m_profilePath) || !Files::safeSource(m_profilePath))
        return fail(QStringLiteral("本机应用目录不可用。"));
#ifndef Q_OS_WIN
    if (!QFile::setPermissions(m_profilePath, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner))
        return fail(QStringLiteral("无法保护本机应用目录。"));
#endif
    m_lock = std::make_unique<QLockFile>(QDir(m_profilePath).filePath("device.lock"));
    if (!m_lock->tryLock(0)) return fail(QStringLiteral("此账号已在本机另一个 PaDesk 窗口中打开。"));
    changeBusy(true);
    if (restore) return restoreLogin(launch);
    status(QStringLiteral("验证设备身份…"));
    const QString keyPath = QDir(m_profilePath).filePath("device.bin");
    const bool replace = !localPassword.isEmpty();
    if (replace && !QFileInfo::exists(keyPath)) {
        changeBusy(false); m_lock.reset(); return fail(QStringLiteral("找不到原设备密钥。"));
    }
    worker([keyPath, secret = password.toUtf8(), old = localPassword.toUtf8()]() mutable {
        auto result = unlockProfile(keyPath, old.isEmpty() ? secret : old);
        if (result && !old.isEmpty()) result = unlockProfile(keyPath, secret, &result.value.identity);
        wipe(secret); wipe(old);
        return result;
    }, [this, keyPath, password, code, registering, replace](Result<Profile> result) {
        if (!result) {
            m_localLocked = !registering && QFileInfo::exists(keyPath);
            emit sessionChanged();
            changeBusy(false); m_lock.reset(); return fail(result.error);
        }
        m_identity = result.value.identity;
        const auto publicKey = QString::fromLatin1(m_identity.publicKey.toBase64());
        m_api.post("/auth/challenge", {{"public_key", publicKey}},
            [this, keyPath, password, code, registering, publicKey, replace, wrapped = result.value.wrapped](Response answer) {
            const auto challenge = answer.json["id"].toString();
            auto proof = m_identity.prove(unbase64(answer.json["box"].toString()));
            if (!answer.ok() || !proof || !isId(challenge)) {
                changeBusy(false);
                m_lock.reset();
                m_identity = {};
                return fail(answer.ok() ? QStringLiteral("设备验证挑战不正确。") : answer.error);
            }
            QJsonObject auth{{"username", m_loginName}, {"name", m_deviceName},
                {"platform", platform}, {"public_key", publicKey}, {"challenge_id", challenge},
                {"proof", QString::fromLatin1(proof.value.toBase64())}};
            wipe(proof.value);
            QByteArray bootstrapDigest;
            if (registering && code.isEmpty()) {
                // Only after the approved TLS origin completed the challenge. The protected
                // bootstrap never becomes a QML property, clipboard value or setting.
                QFile file(m_bootstrapPath);
                QByteArray plain;
                if (bootstrapAvailable(m_serverUrl) && file.open(QIODevice::ReadOnly)) {
                    const auto raw = file.read(16385);
                    plain = decodeBootstrap(raw);
                    bootstrapDigest = sha256(raw);
                }
                if (plain.isEmpty()) {
                    changeBusy(false);
                    m_lock.reset();
                    m_identity = {};
                    return fail(QStringLiteral("本机引导码不可用，请确认当前 Windows 用户。"));
                }
                auth["code"] = QString::fromUtf8(plain);
                wipe(plain);
            } else if (registering) auth["code"] = code;
            Api::Callback finish = [this, keyPath, wrapped, bootstrapDigest, replace](Response response) {
                changeBusy(false);
                if (!response.ok()) {
                    wipe(m_recoveryKey);
                    m_lock.reset();
                    m_identity = {};
                    status(QStringLiteral("请登录"));
                    return fail(response.error);
                }
                const auto device = response.json["device"].toObject();
                const auto token = response.json["token"].toString().toLatin1();
                if (token.isEmpty() || token.contains('\r') || token.contains('\n') ||
                    !isId(device["id"].toString()) || unbase64(device["public_key"].toString()) != m_identity.publicKey) {
                    logout();
                    return fail(QStringLiteral("设备身份验证失败。"));
                }
                m_api.setToken(token);
                if (m_rememberMe) m_tokenToSave = token;
                m_localLocked = false;
                auto error = saveProfile(keyPath, wrapped, replace);
                if (error.isEmpty()) error = m_store.open(m_profilePath, m_identity.storageKey);
                if (!error.isEmpty()) { logout(); return fail(error); }
                acceptSession(response.json);
                if (m_authenticated && m_owner && !bootstrapDigest.isEmpty() && bootstrapAvailable(m_serverUrl)) {
                    QFile once(m_bootstrapPath);
                    if (once.open(QIODevice::ReadOnly) && sha256(once.read(16385)) == bootstrapDigest) {
                        once.close();
                        if (!once.remove()) fail(QStringLiteral("注册成功，但已使用的本机引导文件未能删除。"));
                    }
                }
            };
            if (answer.json.contains("opaque") || answer.json["required"].toBool() || replace) {
                if (answer.json["opaque"].toInt() != 1) {
                    Response error; error.error = QStringLiteral("核心登录协议不兼容，请更新客户端或核心。");
                    return finish(error);
                }
                m_opaque = true;
                return opaque(auth,password,{},registering ? "register" : "login",std::move(finish));
            }
            auth["password"] = password;
            m_api.post(registering ? "/auth/register" : "/auth/login",auth,std::move(finish));
        });
    });
}

void Desk::acceptSession(const QJsonObject &response) {
    const auto device = response["device"].toObject();
    const auto user = response["user"].toObject();
    const auto state = device["status"].toString();
    if (!isId(user["id"].toString()) || device["user_id"] != user["id"] ||
        device["platform"] != platform ||
        !isId(device["id"].toString()) || unbase64(device["public_key"].toString()) != m_identity.publicKey ||
        (!m_deviceId.isEmpty() && m_deviceId != device["id"].toString()) ||
        (!m_accountId.isEmpty() && m_accountId != user["id"].toString()) ||
        user["username"].toString().toLower() != m_loginName || (state != "pending" && state != "active")) {
        logout();
        return fail(QStringLiteral("账号或本设备身份不匹配，已安全退出。"));
    }
    m_deviceId = device["id"].toString();
    m_deviceName = device["name"].toString();
    m_accountId = user["id"].toString();
    m_fingerprint = PaDesk::fingerprint(m_identity.publicKey);
    m_displayName = user["username"].toString();
    m_pendingApproval = state == "pending";
    const bool first = !m_authenticated;
    m_authenticated = !m_pendingApproval;
    if (first && m_authenticated) commitLoginOptions(response["expires_at"].toInteger());
    updateUser(user);
    m_events.start();
    m_offers.start();
    if (m_pendingApproval) {
        status(QStringLiteral("等待已授权设备批准"));
        if (first && m_opaque && m_recoveryState.isEmpty()) refreshRecovery();
        return;
    }
    status(QStringLiteral("核心已连接"));
    if (first) {
        m_historyStarted = false;
        m_devicesReady = false;
        m_cursor = 0;
        m_selectedDeviceId = m_store.get("profile", "selected")["id"].toString();
        m_heartbeat.start();
        m_inventory.start();
        heartbeat();
        fetchServices();
    }
    fetchDevices();
    refreshLibrary();
}

void Desk::updateUser(const QJsonObject &user) {
    if (user["id"].toString() != m_accountId) return;
    m_owner = user["role"].toString() == "owner";
#ifdef PADESK_HAS_ACCOUNT
    if (m_restoringLogin && user["history_sync"].toInt() == 1) m_opaque = true;
#endif
    m_api.allowArchive(m_authenticated);
    if (user.contains("small_file_bytes"))
        m_smallFileEnabled = user["small_file_bytes"].toInteger() == 2000000;
    if (user.contains("transfer_offers"))
        m_transferOffers = user["transfer_offers"].toInt() == 1;
    m_quotaBytes = user["quota_bytes"].toInteger();
    m_usedBytes = user["used_bytes"].toInteger();
    updateUsage(user);
    m_quotaText = Files::prettySize(m_quotaBytes);
    m_usedText = Files::prettySize(m_usedBytes);
    m_reservedText = Files::prettySize(m_reservedBytes);
    emit sessionChanged();
}
void Desk::refresh() {
    if (m_refreshPending || (!m_pendingApproval && !m_authenticated)) return;
    // A listener can deliver a new pending device while this read is in flight.
    // Keep account writes (approve, revoke) independent of read-only refreshes.
    m_refreshPending = true;
    m_api.get("/auth/me", [this](Response r) {
        m_refreshPending = false;
        if (!r.ok()) return fail(r.error);
        clearError();
        acceptSession(r.json);
    });
}
void Desk::heartbeat() {
    if (!m_authenticated) return;
    m_api.probeArchive();
    QJsonArray capabilities{"chat", "files"};
#ifdef PADESK_HAS_RTC
    capabilities.append("files-direct-v1");
    if (m_historySync) capabilities.append("history-direct-v1");
#endif
    if (m_remote->available()) capabilities.append("remote-view-v1");
    if (m_remote->canHost()) capabilities.append("remote-host-v1");
    m_api.post("/devices/heartbeat", {{"capabilities", capabilities}}, [](Response) {});
}

void Desk::logout() {
    flushDrafts();
    m_drafts.clear();
    m_preparing.clear(); m_attachments.clear(); emit attachmentDraftsChanged();
    ++m_epoch;
    const bool eraseSaved = m_authenticated || m_restoringLogin;
    wipe(m_tokenToSave);
    m_heartbeat.stop(); m_events.stop(); m_inventory.stop(); m_render.stop();
    m_feedTimer.stop(); m_feed = {};
    m_refreshPending = m_devicesAgain = false;
    if (m_recording) stopRecording(false);
    if (m_player) m_player->stop();
    discardClipboardImage();
    for (const auto &job : std::as_const(m_tasks)) if (job->stop) job->stop->store(true);
    m_api.logout();
    m_store.close();
    m_lock.reset();
    m_identity = {};
    m_authenticated = m_pendingApproval = m_owner = m_online = m_busy = false;
    m_eventPending = m_devicesPending = m_conversationsPending = m_syncPending = m_syncAgain = false;
    m_conversationsAgain = m_accountFriends = false;
    m_friendWrites.clear();
    m_unsyncedFriends.clear();
    m_keys.clear(); m_peers.clear(); m_devices.clear(); m_pendingDevices.clear();
    m_tasks.clear(); m_order.clear(); m_readPending.clear(); m_fetching.clear(); m_sending.clear(); m_deleted.clear();
    m_thumbnails.clear(); m_thumbnailPending.clear(); m_library.clear(); m_inventoryRecords.clear();
    m_selectedDevice.clear(); m_selectedDeviceId.clear(); m_deviceId.clear(); m_accountId.clear();
    m_displayName.clear(); m_fingerprint.clear(); m_messages.clear(); m_transfers.clear(); m_services.clear();
    m_cursor = m_quotaBytes = m_usedBytes = m_reservedBytes = 0;
    m_smallFileEnabled = false;
    m_transferOffers = false; m_offers.stop(); m_offerCursor = 0;
    m_historyBytes = 0;
    m_historySync = false;
    wipe(m_recoveryKey);
    m_opaque = m_recoveryPosting = m_localLocked = false;
    m_recoveries.clear(); m_recoveryState.clear(); emit recoveryChanged();
    resetAccountHistory();
    m_quotaManagerBusy = false;
    m_quotaMembers.clear(); m_quotaManagerError.clear();
    m_quotaCapacity = m_quotaUnassigned = 0;
    emit quotaManagerChanged();
    ++m_historyEpoch;
    ++m_driveEpoch;
    m_historyStarted = m_devicesReady = m_loadingOlderMessages = false;
    m_window.clear(); m_visible.clear(); m_before = 0;
    m_manifestQueue.clear(); m_manifestPending.clear(); m_cloudObjects.clear(); m_keySending.clear();
    m_keyPending = m_keyRefreshAgain = m_driveReady = m_driveOpen = m_driveRefreshing = false;
    m_loadingLibrary = m_hasMoreLibrary = m_quotaExceeded = m_cleanupBusy = false;
    m_driveBefore = 0; m_driveKeyId.clear(); m_driveStatus.clear(); wipe(m_driveKey);
    cancelCleanup();
    m_usedText.clear(); m_quotaText.clear(); m_reservedText.clear();
    m_search.clear(); m_hasMoreMessages = false;
    m_profilePath.clear(); m_errorText.clear(); m_statusText = QStringLiteral("请登录");
    m_restoringLogin = false;
    m_startOnBoot = m_startupApplied;
    if (eraseSaved) forgetLogin();
    else m_rememberMe = m_autoLogin = false;
    emit loginOptionsChanged();
    clearInvite();
    emit sessionChanged(); emit devicesChanged(); emit messagesChanged();
    emit transfersChanged(); emit statusChanged(); emit servicesChanged(); emit libraryChanged(); emit paginationChanged();
}

bool Desk::validPeer(const QString &id) const {
    return m_authenticated && isId(id) && m_peers.contains(id) && m_keys.value(id).size() == 32;
}
void Desk::fetchDevices() {
    if (!m_authenticated) return;
    if (m_devicesPending) { m_devicesAgain = true; return; }
    m_devicesPending = true;
    m_api.get("/devices", [this, serial = m_friendWriteSerial](Response response) {
        m_devicesPending = false;
        if (m_devicesAgain) {
            m_devicesAgain = false;
            QTimer::singleShot(0, this, &Desk::fetchDevices);
        }
        if (!response.ok()) return fail(response.error);
        const auto listed = response.json["devices"];
        if (!listed.isArray()) return fail(QStringLiteral("核心没有返回设备清单。"));
        if (response.json["history_sync"].toInt() == 1 && !m_historySync) {
            m_historySync = true;
            emit sessionChanged();
        }
        m_historyTargets.clear();
        QHash<QString, QByteArray> keys;
        QHash<QString, QVariantMap> peers;
        QVariantList pending;
        bool selfSeen = false, accountFriends = false;
        for (const auto &value : listed.toArray()) {
            const auto device = value.toObject();
            const QString id = device["id"].toString();
            const bool own = device["user_id"].toString() == m_accountId;
            const QByteArray key = unbase64(device["public_key"].toString());
            if (!isId(id) || key.size() != 32 || (device["status"] == "revoked" && !own)) continue;
            if (id == m_deviceId) {
                if (!own || key != m_identity.publicKey || device["status"] != "active") break;
                selfSeen = true;
                trackHistoryKey(device);
                accountFriends = device["account_friend"].isBool() && device["friend_last"].isBool();
                const QString name = device["name"].toString();
                if (!name.isEmpty() && name != m_deviceName) { m_deviceName = name; emit sessionChanged(); }
                continue;
            }
            const auto pinned = m_store.get("key", id);
            if ((!pinned.isEmpty() && (pinned["public_key"] != device["public_key"] ||
                 pinned["user_id"] != device["user_id"])) || key == m_identity.publicKey) {
                fail(QStringLiteral("检测到设备身份变更，已阻止该设备收发。"));
                continue;
            }
            if (pinned.isEmpty() && !m_store.put("key", id, {{"public_key", device["public_key"]},
                                                               {"user_id", device["user_id"]}})) {
                fail(m_store.lastError());
                continue;
            }
            // History authors may have since lost their grant. A verified
            // historical key never becomes a live peer or a pairing.
            if (device["status"] == "revoked") continue;
            QVariantMap row = m_peers.value(id);
            row.insert("id", id);
            row.insert("name", device["name"].toString());
            row.insert("owner", device["username"].toString());
            row.insert("ownerId", device["user_id"].toString());
            row.insert("alias", own ? QString{} : device["alias"].toString());
            row.insert("platform", device["platform"].toString());
            row.insert("mine", own);
            const bool accountFriend = !own && device["account_friend"].toBool();
            row.insert("accountFriend", accountFriend);
            // A GET started before a completed write may still contain the old target.
            row.insert("friendLast", accountFriend && (serial == m_friendWriteSerial
                ? device["friend_last"].toBool() : row.value("friendLast").toBool()));
            row.insert("online", device["online"].toBool());
            row.insert("pending", device["status"] == "pending");
            row.insert("lastSeen", when(device["last_seen"].toInteger()));
            row.insert("fingerprint", PaDesk::fingerprint(key));
            row.insert("directAllowed", device["direct_allowed"].toBool());
            row.insert("directRequested", device["direct_requested"].toBool(
                device["direct_allowed"].toBool() || row["directRequested"].toBool()));
            row.insert("capabilities", device["capabilities"].toArray().toVariantList());
            if (!row.contains("pinned")) {
                row.insert("pinned", false); row.insert("lastMessage", "");
                row.insert("lastTime", ""); row.insert("unread", 0); row.insert("order", 0);
            }
            if (device["status"] == "pending" && own) {
                pending.append(row);
            } else if (device["status"] == "active") {
                trackHistoryKey(device);
                keys.insert(id, key);
                peers.insert(id, row);
            }
        }
        if (!selfSeen) { logout(); return fail(QStringLiteral("当前设备已不在授权列表中。")); }
        // Keep an offline choice ahead of the old cloud snapshot until a new,
        // successful inventory read that started after the failed POST.
        if (serial == m_friendWriteSerial) m_unsyncedFriends.clear();
        const auto previousOwner = m_selectedDevice.value("ownerId").toString();
        // A removed pairing must not regain its old preference after a new invitation.
        for (auto it = m_peers.cbegin(); it != m_peers.cend(); ++it) {
            if (it->value("mine").toBool() || peers.contains(it.key())) continue;
            const auto key = friendPreferenceKey(it->value("ownerId").toString());
            if (m_store.get("friend-device", key)["id"] == it.key()) m_store.erase("friend-device", key);
        }
        m_accountFriends = accountFriends;
        m_peers = std::move(peers);
        m_keys = std::move(keys);
        m_pendingDevices = std::move(pending);
        for (const auto &job : std::as_const(m_tasks)) {
            if (!jobAllowed(job) && (job->active || (job->parked() && !validPeer(job->peer)))) {
                if (job->stop) job->stop->store(true);
                job->active = false; job->state = "paused"; persist(job);
            }
        }
        const bool initial = !m_devicesReady;
        m_devicesReady = true;
        renderDevices();
        if (!validPeer(m_selectedDeviceId)) {
            QVariantList remaining;
            if (isId(previousOwner) && previousOwner != m_accountId) {
                for (const auto &device : std::as_const(m_devices)) {
                    const auto row = device.toMap();
                    if (row["ownerId"] == previousOwner) remaining.append(row["id"]);
                }
            }
            auto first = friendDestination(previousOwner, remaining);
            if (first.isEmpty() && !m_devices.isEmpty()) first = m_devices.first().toMap()["id"].toString();
            changeDevice(first, false);
        } else if (initial) resetHistory();
        if (initial) { restoreJobs(); restoreOutbox(); }
        if (initial) refreshAttachments();
        updateDriveKey();
        conversations();
        schedule();
    });
}
void Desk::renderDevices() {
    QVariantList devices;
    for (const auto &peer : std::as_const(m_peers)) devices.append(peer);
    std::sort(devices.begin(), devices.end(), [](const QVariant &a, const QVariant &b) {
        const auto l = a.toMap(), r = b.toMap();
        if (l["pinned"] != r["pinned"]) return l["pinned"].toBool();
        if (l["order"] != r["order"]) return l["order"].toLongLong() > r["order"].toLongLong();
        if (l["mine"] != r["mine"]) return l["mine"].toBool();
        if (l["online"] != r["online"]) return l["online"].toBool();
        return l["name"].toString().localeAwareCompare(r["name"].toString()) < 0;
    });
    m_devices = std::move(devices);
    m_selectedDevice = m_peers.value(m_selectedDeviceId);
    emit devicesChanged();
}
QString Desk::friendPreferenceKey(const QString &ownerId) const {
    // The pinned LAN and public origins are routes to the same service.
    const auto scope = Api::profileScope(m_serverUrl) + '\n' + m_accountId + '\n' + m_deviceId + '\n' + ownerId;
    return QString::fromLatin1(sha256(scope.toUtf8()).toHex());
}
QString Desk::friendDestination(const QString &ownerId, const QVariantList &candidates) const {
    if (!m_authenticated || !isId(ownerId) || ownerId == m_accountId || candidates.isEmpty()) return {};
    const auto waiting = m_friendWrites.value(ownerId, m_unsyncedFriends.value(ownerId));
    const auto saved = m_store.get("friend-device", friendPreferenceKey(ownerId))["id"].toString();
    QString cloud, local, best;
    qint64 bestOrder = -1;
    bool bestOnline = false;
    for (const auto &value : candidates) {
        const auto id = value.toString();
        if (!validPeer(id)) continue;
        const auto peer = m_peers.value(id);
        if (peer.value("mine").toBool() || peer.value("ownerId") != ownerId) continue;
        if (peer.value("accountFriend").toBool()) {
            if (id == waiting) return id;
            if (peer.value("friendLast").toBool()) cloud = id;
        }
        if (id == saved) local = id;
        const auto order = peer.value("order").toLongLong();
        const bool online = peer.value("online").toBool();
        if (best.isEmpty() || order > bestOrder || (order == bestOrder && online && !bestOnline)) {
            best = id;
            bestOrder = order;
            bestOnline = online;
        }
    }
    if (!cloud.isEmpty()) return cloud;
    return local.isEmpty() ? best : local;
}
void Desk::saveFriendDestination(const QString &ownerId) {
    // Only one POST per friend at once. Further clicks replace the queued target.
    const auto id = m_friendWrites.value(ownerId);
    const auto device = m_peers.value(id);
    if (!validPeer(id) || device["ownerId"] != ownerId || !device["accountFriend"].toBool()) {
        m_friendWrites.remove(ownerId);
        return;
    }
    m_api.post("/friends/" + ownerId + "/last-device", {{"device_id", id}}, [this, ownerId, id](Response r) {
        if (m_friendWrites.value(ownerId) != id) return saveFriendDestination(ownerId);
        m_friendWrites.remove(ownerId);
        ++m_friendWriteSerial;
        m_unsyncedFriends.remove(ownerId);
        if (r.ok() && r.json["ok"].toBool()) {
            for (auto it = m_peers.begin(); it != m_peers.end(); ++it) {
                if (it->value("ownerId") == ownerId && it->value("accountFriend").toBool())
                    it->insert("friendLast", it.key() == id);
            }
            renderDevices();
        } else if (validPeer(id) && r.status != 401) {
            m_unsyncedFriends.insert(ownerId, id);
            emit notice(QStringLiteral("上次打开的好友设备未能同步，已保留本机记录。"));
        }
        // Reconcile concurrent writes from other devices without changing the active conversation.
        fetchDevices();
    });
}
void Desk::selectDevice(const QString &id) {
    changeDevice(id, true);
}
void Desk::changeDevice(const QString &id, bool rememberFriend) {
    if (!id.isEmpty() && !validPeer(id)) return;
    const bool changed = m_selectedDeviceId != id;
    if (changed) {
        if (m_recording) stopRecording(false);
        if (m_player) m_player->stop();
        discardClipboardImage();
    }
    m_selectedDeviceId = id;
    m_selectedDevice = m_peers.value(id);
    if (changed) refreshAttachments();
    if (m_store.isOpen()) m_store.put("profile", "selected", {{"id", id}});
    // Startup defaults and automatic fallback are not explicit user choices.
    const auto ownerId = m_selectedDevice.value("ownerId").toString();
    if (rememberFriend && m_store.isOpen() && isId(ownerId) && ownerId != m_accountId &&
            !m_selectedDevice.value("mine").toBool()) {
        m_store.put("friend-device", friendPreferenceKey(ownerId), {{"id", id}});
        if (m_selectedDevice.value("accountFriend").toBool()) {
            const bool writing = m_friendWrites.contains(ownerId);
            m_friendWrites.insert(ownerId, id);
            if (!writing) saveFriendDestination(ownerId);
        }
    }
    emit devicesChanged();
    if (changed || !m_historyStarted) resetHistory();
}
void Desk::conversations() {
    if (!m_authenticated || !m_devicesReady) return;
    if (m_conversationsPending) { m_conversationsAgain = true; return; }
    m_conversationsPending = true;
    m_api.get(m_historyReady ? "/conversations?compact=1&history=1" : "/conversations?compact=1", [this](Response response) {
        m_conversationsPending = false;
        if (m_conversationsAgain) {
            m_conversationsAgain = false;
            QTimer::singleShot(0, this, &Desk::conversations);
        }
        if (!response.ok()) return fail(response.error);
        const auto anchor = response.json["event_cursor"].toInteger(-1);
        if (anchor < 0 || !response.json["conversations"].isArray())
            return fail(QStringLiteral("核心版本不支持分页会话，请更新 PaCore。"));
        const bool first = !m_historyStarted;
        if (first) {
            m_cursor = anchor;
            if (!m_store.put("profile", "event_cursor", {{"cursor", anchor}})) return fail(m_store.lastError());
            m_historyStarted = true;
        }
        for (const auto &value : response.json["conversations"].toArray()) {
            const auto chat = value.toObject();
            const auto peer = chat["device_id"].toString();
            if (!validPeer(peer)) continue;
            auto &item = m_peers[peer];
            item["pinned"] = chat["pinned"].toBool();
            item["unread"] = chat["unread"].toInt();
            const auto latest = chat["latest_id"].toString();
            const auto sequence = chat["latest_seq"].toInteger();
            if (item["lastId"].toString() != latest || peer == m_selectedDeviceId) {
                const auto card = m_window.value(latest);
                QString preview;
                if (!card.isEmpty()) {
                    preview = card["fileName"].toString().isEmpty() ? card["text"].toString()
                        : QStringLiteral("[附件] ") + card["fileName"].toString();
                } else if (!latest.isEmpty()) {
                    preview = item["unread"].toInt() ? QStringLiteral("有新消息") : QStringLiteral("加密消息");
                }
                item["lastMessage"] = preview.left(120);
                item["lastId"] = latest;
            }
            item["lastTime"] = when(chat["latest_at"].toInteger());
            item["order"] = sequence;
        }
        renderDevices();
        if (first) { sync(); poll(); }
    });
}
void Desk::renameContact(const QString &ownerId, const QString &name) {
    if (!isId(ownerId) || ownerId == m_accountId) return;
    const QString alias = name.trimmed();
    if (alias.toUcs4().size() > 40 || std::any_of(alias.cbegin(), alias.cend(), [](QChar c) {
        return c.category() == QChar::Other_Control;
    })) return fail(QStringLiteral("好友备注最多 40 个字符，不能包含控制符。"));
    for (const auto &peer : std::as_const(m_peers))
        if (!peer["mine"].toBool() && peer["ownerId"] == ownerId)
            return accountAction("/friends/" + ownerId + "/alias", {{"alias", alias}});
}
void Desk::removeFriend(const QString &ownerId) {
    if (!isId(ownerId) || ownerId == m_accountId) return;
    for (const auto &peer : std::as_const(m_peers))
        if (!peer["mine"].toBool() && peer["ownerId"] == ownerId)
            return accountAction("/friends/" + ownerId, {}, true);
}
void Desk::clearInvite() {
    m_inviteCode.clear(); m_inviteKind.clear(); m_inviteExpires.clear();
    emit invitationChanged();
}
void Desk::requestInvite(bool member) {
    if (!m_authenticated || m_busy || (member && !m_owner)) return;
    clearInvite();
    changeBusy(true);
    m_api.post(member ? "/auth/invites" : "/contacts/invites", {}, [this, member](Response r) {
        changeBusy(false);
        if (!r.ok()) return fail(r.error);
        m_inviteCode = r.json["code"].toString();
        m_inviteKind = member ? "member" : "contact";
        m_inviteExpires = when(r.json["expires_at"].toInteger());
        emit invitationChanged();
    });
}
void Desk::createInvite() { requestInvite(false); }
void Desk::createMemberInvite() { requestInvite(true); }
void Desk::accountAction(const QString &path, const QJsonObject &params, bool remove) {
    if (m_busy || !m_authenticated) return;
    clearError();
    changeBusy(true);
    auto completed = [this, showNotice = !path.endsWith("/pin")](Response response) {
        changeBusy(false);
        if (!response.ok()) return fail(response.error);
        clearInvite();
        fetchDevices();
        if (showNotice) emit notice(QStringLiteral("已更新"));
    };
    if (remove) m_api.remove(path, completed);
    else m_api.post(path, params, completed);
}
void Desk::acceptInvite(const QString &code) {
    if (code.trimmed().isEmpty()) return fail(QStringLiteral("请输入好友邀请。"));
    accountAction("/contacts/accept", {{"code", code.trimmed()}});
}
void Desk::approveDevice(const QString &id) {
    if (!isId(id)) return;
    for (const auto &pending : std::as_const(m_pendingDevices)) {
        if (pending.toMap()["id"] == id) return accountAction("/devices/" + id + "/approve");
    }
}
void Desk::logoutDevice(const QString &id) {
    if (!validPeer(id) || id == m_deviceId || !m_peers.value(id)["mine"].toBool()) return;
    accountAction("/devices/" + id + "/logout", {});
}
void Desk::revokeDevice(const QString &id) {
    if (!isId(id) || id == m_deviceId) return;
    const bool pending = std::any_of(m_pendingDevices.cbegin(), m_pendingDevices.cend(),
        [&id](const QVariant &value) { return value.toMap()["id"] == id; });
    if (pending || m_peers.value(id)["mine"].toBool()) accountAction("/devices/" + id + "/revoke");
}
void Desk::setDirectAllowed(const QString &id, bool allow) {
    if (!validPeer(id) || m_peers.value(id)["mine"].toBool() || m_busy) return;
    if (!allow) {
        // Stop using this route locally even while the server update is pending.
        m_peers[id].insert("directAllowed", false);
        renderDevices();
    }
    changeBusy(true);
    m_api.post("/contacts/" + id + "/direct", {{"allow", allow}}, [this,id,allow](Response r) {
        changeBusy(false);
        if (!r.ok()) {
            fetchDevices();
            return fail(r.error);
        }
        if (!validPeer(id) || m_peers.value(id)["mine"].toBool()) return;
        const bool connected = allow && r.json["allowed"].toBool();
        m_peers[id].insert("directRequested", allow);
        m_peers[id].insert("directAllowed", connected);
        renderDevices();
        fetchDevices();
        emit notice(!allow ? QStringLiteral("已撤销文件直连") : connected ?
            QStringLiteral("双方已允许文件直连") : QStringLiteral("已允许，等待对方同意"));
    });
}
void Desk::removeContact(const QString &id) {
    if (validPeer(id) && !m_peers.value(id)["mine"].toBool()) accountAction("/contacts/" + id, {}, true);
}
void Desk::renameDevice(const QString &id, const QString &name) {
    if (!isId(id) || (id != m_deviceId && !m_peers.value(id)["mine"].toBool())) return;
    if (name.trimmed().isEmpty() || name.trimmed().size() > 64) return fail(QStringLiteral("设备名长度需为 1 至 64 个字符。"));
    accountAction("/devices/" + id + "/rename", {{"name", name.trimmed()}});
}
void Desk::pinDevice(const QString &id, bool pinned) {
    if (validPeer(id)) accountAction("/conversations/" + id + "/pin", {{"pinned", pinned}});
}
void Desk::fetchServices() {
    if (!m_authenticated) return;
    m_api.get("/services", [this](Response r) {
        if (!r.ok()) return;
        m_services = r.json["services"].toArray().toVariantList();
        emit servicesChanged();
    });
}
void Desk::runService(const QString &service, const QString &action) {
    if (!m_authenticated || !m_owner || m_busy) return;
    bool listed = false;
    for (const auto &v : std::as_const(m_services)) {
        const auto item = v.toMap();
        if (item["id"].toString() != service) continue;
        for (const auto &a : item["actions"].toList()) {
            if (a.toString() == action || a.toMap()["id"] == action) { listed = true; break; }
        }
    }
    if (!listed || action.isEmpty()) return fail(QStringLiteral("该操作不在核心许可清单中。"));
    accountAction("/actions", {{"service", service}, {"action", action}});
}
} // namespace PaDesk


