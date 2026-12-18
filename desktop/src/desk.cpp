#include "desk.h"
#ifdef PADESK_HAS_RTC
#include "network/peerrelay.h"
#endif
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QGuiApplication>
#include <QJsonArray>
#include <QRegularExpression>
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
} // namespace

Desk::Desk(QString base, QObject *parent) : QObject(parent) {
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
    m_heartbeat.setInterval(25000);
    m_events.setInterval(2000);
    m_feedTimer.setSingleShot(true);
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
            if (m_authenticated && state == Qt::ApplicationActive) { poll(); markRead(); }
        });
    }
}
Desk::~Desk() {
    ++m_epoch;
    for (const auto &job : std::as_const(m_tasks)) if (job->stop) job->stop->store(true);
    if (m_recording) stopRecording(false);
    m_api.reset();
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
void Desk::registerAccount(const QString &server, const QString &account, const QString &password,
                           const QString &name, const QString &code) {
    authenticate(server, account, password, name, code.trimmed(), true);
}
void Desk::authenticate(const QString &server, const QString &account, const QString &password,
                        const QString &name, const QString &code, bool registering) {
    if (m_busy || m_authenticated || m_pendingApproval) return;
    clearError();
    const QString origin = Api::normalizedServer(server);
    const QString user = account.trimmed().toLower();
    static const QRegularExpression accountFormat(QStringLiteral(R"(\A[a-z0-9_.-]{3,32}\z)"));
    if (origin.isEmpty()) return fail(QStringLiteral("请输入不带路径的 HTTPS 核心地址。"));
    if (Api::isLan(QUrl(origin)) && !Api::pinConfigured())
        return fail(QStringLiteral("此版本未配置内网证书指纹。"));
    if (!accountFormat.match(user).hasMatch()) return fail(QStringLiteral("用户名需为 3 至 32 个英文字母、数字、点、横线或下划线。"));
    if (password.toUcs4().size() < 12 || password.toUtf8().size() > 1024)
        return fail(QStringLiteral("密码需至少 12 个字符，最多 1024 字节。"));
    if (name.trimmed().isEmpty() || name.trimmed().size() > 64)
        return fail(QStringLiteral("设备名称需为 1 至 64 个字符。"));
    if (registering && code.isEmpty() && !bootstrapAvailable(origin)) return fail(QStringLiteral("请输入初始化码或注册邀请码。"));
    ++m_epoch;
    m_lock.reset();
    m_store.close();
    m_api.setServer(origin);
    m_serverUrl = origin;
    m_loginName = user;
    m_deviceName = name.trimmed();
    // The approved public and pinned LAN origin address the same account and device key.
    const QString scope = Api::profileScope(origin);
    const auto profile = sha256(scope.toUtf8() + "\n" + user.toUtf8()).toHex();
    m_profilePath = QDir(m_base).filePath("profiles/" + QString::fromLatin1(profile));
    if (!QDir().mkpath(m_profilePath) || !Files::safeSource(m_profilePath))
        return fail(QStringLiteral("本机应用目录不可用。"));
#ifndef Q_OS_WIN
    if (!QFile::setPermissions(m_profilePath, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner))
        return fail(QStringLiteral("无法保护本机应用目录。"));
#endif
    m_lock = std::make_unique<QLockFile>(QDir(m_profilePath).filePath("device.lock"));
    if (!m_lock->tryLock(0)) return fail(QStringLiteral("此账号已在本机另一个 PaDesk 窗口中打开。"));
    changeBusy(true);
    status(QStringLiteral("验证设备身份…"));
    const QString keyPath = QDir(m_profilePath).filePath("device.bin");
    worker([keyPath, secret = password.toUtf8()]() mutable {
        auto result = unlockProfile(keyPath, secret);
        wipe(secret);
        return result;
    }, [this, keyPath, password, code, registering](Result<Profile> result) {
        if (!result) { changeBusy(false); m_lock.reset(); return fail(result.error); }
        m_identity = result.value.identity;
        const auto publicKey = QString::fromLatin1(m_identity.publicKey.toBase64());
        m_api.post("/auth/challenge", {{"public_key", publicKey}},
            [this, keyPath, password, code, registering, publicKey, wrapped = result.value.wrapped](Response answer) {
            const auto challenge = answer.json["id"].toString();
            auto proof = m_identity.prove(unbase64(answer.json["box"].toString()));
            if (!answer.ok() || !proof || !isId(challenge)) {
                changeBusy(false);
                m_lock.reset();
                m_identity = {};
                return fail(answer.ok() ? QStringLiteral("设备验证挑战不正确。") : answer.error);
            }
            QJsonObject auth{{"username", m_loginName}, {"password", password}, {"name", m_deviceName},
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
            m_api.post(registering ? "/auth/register" : "/auth/login", auth, [this, keyPath, wrapped, bootstrapDigest](Response response) {
                changeBusy(false);
                if (!response.ok()) {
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
                auto error = saveProfile(keyPath, wrapped);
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
            });
        });
    });
}

void Desk::acceptSession(const QJsonObject &response) {
    const auto device = response["device"].toObject();
    const auto user = response["user"].toObject();
    const auto state = device["status"].toString();
    if (!isId(user["id"].toString()) || device["user_id"] != user["id"] ||
        !isId(device["id"].toString()) || unbase64(device["public_key"].toString()) != m_identity.publicKey ||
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
    updateUser(user);
    QSettings settings(settingsPath(m_base), QSettings::IniFormat);
    settings.setValue("core", m_serverUrl);
    settings.setValue("account", m_loginName);
    settings.setValue("device", m_deviceName);
    m_events.start();
    if (m_pendingApproval) {
        status(QStringLiteral("等待已授权设备批准"));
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
    m_api.allowArchive(m_authenticated);
    m_quotaBytes = user["quota_bytes"].toInteger();
    m_usedBytes = user["used_bytes"].toInteger();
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
#endif
    if (m_remote->available()) capabilities.append("remote-view-v1");
    if (m_remote->canHost()) capabilities.append("remote-host-v1");
    m_api.post("/devices/heartbeat", {{"capabilities", capabilities}}, [](Response) {});
}

void Desk::logout() {
    ++m_epoch;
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
    m_keys.clear(); m_peers.clear(); m_devices.clear(); m_pendingDevices.clear();
    m_tasks.clear(); m_order.clear(); m_readPending.clear(); m_fetching.clear(); m_sending.clear(); m_deleted.clear();
    m_thumbnails.clear(); m_thumbnailPending.clear(); m_library.clear(); m_inventoryRecords.clear();
    m_selectedDevice.clear(); m_selectedDeviceId.clear(); m_deviceId.clear(); m_accountId.clear();
    m_displayName.clear(); m_fingerprint.clear(); m_messages.clear(); m_transfers.clear(); m_services.clear();
    m_cursor = m_quotaBytes = m_usedBytes = m_reservedBytes = 0;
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
    m_api.get("/devices", [this](Response response) {
        m_devicesPending = false;
        if (m_devicesAgain) {
            m_devicesAgain = false;
            QTimer::singleShot(0, this, &Desk::fetchDevices);
        }
        if (!response.ok()) return fail(response.error);
        const auto listed = response.json["devices"];
        if (!listed.isArray()) return fail(QStringLiteral("核心没有返回设备清单。"));
        QHash<QString, QByteArray> keys;
        QHash<QString, QVariantMap> peers;
        QVariantList pending;
        bool selfSeen = false;
        for (const auto &value : listed.toArray()) {
            const auto device = value.toObject();
            const QString id = device["id"].toString();
            const bool own = device["user_id"].toString() == m_accountId;
            const QByteArray key = unbase64(device["public_key"].toString());
            if (!isId(id) || key.size() != 32 || device["status"] == "revoked") continue;
            if (id == m_deviceId) {
                if (!own || key != m_identity.publicKey || device["status"] != "active") break;
                selfSeen = true;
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
            QVariantMap row = m_peers.value(id);
            row.insert("id", id);
            row.insert("name", device["name"].toString());
            row.insert("owner", device["username"].toString());
            row.insert("ownerId", device["user_id"].toString());
            row.insert("alias", own ? QString{} : device["alias"].toString());
            row.insert("platform", device["platform"].toString());
            row.insert("mine", own);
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
                keys.insert(id, key);
                peers.insert(id, row);
            }
        }
        if (!selfSeen) { logout(); return fail(QStringLiteral("当前设备已不在授权列表中。")); }
        m_peers = std::move(peers);
        m_keys = std::move(keys);
        m_pendingDevices = std::move(pending);
        for (const auto &job : std::as_const(m_tasks)) {
            if (!jobAllowed(job) && job->active) {
                if (job->stop) job->stop->store(true);
                job->active = false; job->state = "paused"; persist(job);
            }
        }
        const bool initial = !m_devicesReady;
        m_devicesReady = true;
        renderDevices();
        if (!validPeer(m_selectedDeviceId)) {
            const auto first = m_devices.isEmpty() ? QString{} : m_devices.first().toMap()["id"].toString();
            selectDevice(first);
        } else if (initial) resetHistory();
        if (initial) { restoreJobs(); restoreOutbox(); }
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
void Desk::selectDevice(const QString &id) {
    if (!id.isEmpty() && !validPeer(id)) return;
    const bool changed = m_selectedDeviceId != id;
    if (changed) {
        if (m_recording) stopRecording(false);
        if (m_player) m_player->stop();
        discardClipboardImage();
    }
    m_selectedDeviceId = id;
    m_selectedDevice = m_peers.value(id);
    if (m_store.isOpen()) m_store.put("profile", "selected", {{"id", id}});
    emit devicesChanged();
    if (changed || !m_historyStarted) resetHistory();
}
void Desk::conversations() {
    if (!m_authenticated || !m_devicesReady || m_conversationsPending) return;
    m_conversationsPending = true;
    m_api.get("/conversations?compact=1", [this](Response response) {
        m_conversationsPending = false;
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


