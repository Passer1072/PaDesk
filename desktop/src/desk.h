#pragma once
#include "api.h"
#include "network/feed.h"
#include "files.h"
#include "store.h"
#include "remote.h"
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QHash>
#include <QLockFile>
#include <QImage>
#include <QMediaRecorder>
#include <QMediaPlayer>
#include <QMediaCaptureSession>
#include <QAudioInput>
#include <QAudioOutput>
#include <QSet>
#include <QTimer>
#include <QtConcurrentRun>
#include <memory>
#include <type_traits>

namespace PaDesk {
namespace Network { class PeerRelay; }
struct Job {
    QString id, message, peer, direction, state, source, destination, error, name, localPath, kind;
    qint64 size = 0, done = 0, created = 0, speedBase = 0;
    double speed = 0;
    int retries = 0, next = 0;
    qint64 directBytes = 0;
    int blocks = 0;
    bool waiting = false, deferredRetry = false;
    QString deferredFailure;
    bool active = false, committed = false, reserved = false, drive = false;
    QString sender, recipient;
    Files::Stop stop;
    QElapsedTimer watch;
    QSet<int> received;
    Files::Manifest manifest;
    QJsonObject toJson() const;
    static std::shared_ptr<Job> fromJson(const QJsonObject &value);
};
using Task = std::shared_ptr<Job>;

class Desk final : public QObject {
    Q_OBJECT
    Q_PROPERTY(PaDesk::Remote *remote READ remote CONSTANT)
    Q_PROPERTY(bool loadingOlderMessages READ loadingOlderMessages NOTIFY paginationChanged)
    Q_PROPERTY(bool loadingLibrary READ loadingLibrary NOTIFY libraryChanged)
    Q_PROPERTY(bool hasMoreLibrary READ hasMoreLibrary NOTIFY libraryChanged)
    Q_PROPERTY(bool quotaWarning READ quotaWarning NOTIFY sessionChanged)
    Q_PROPERTY(bool quotaExceeded READ quotaExceeded NOTIFY sessionChanged)
    Q_PROPERTY(bool driveReady READ driveReady NOTIFY libraryChanged)
    Q_PROPERTY(QString driveStatus READ driveStatus NOTIFY libraryChanged)
    Q_PROPERTY(qint64 availableBytes READ availableBytes NOTIFY sessionChanged)
    Q_PROPERTY(QString availableText READ availableText NOTIFY sessionChanged)
    Q_PROPERTY(bool cleanupBusy READ cleanupBusy NOTIFY libraryChanged)
    Q_PROPERTY(bool audioAvailable READ audioAvailable NOTIFY mediaChanged)
    Q_PROPERTY(bool sshAvailable READ sshAvailable CONSTANT)
    Q_PROPERTY(bool coreSshAvailable READ coreSshAvailable NOTIFY sessionChanged)
    Q_PROPERTY(QVariantList serverPresets READ serverPresets CONSTANT)
    Q_PROPERTY(bool recording READ recording NOTIFY mediaChanged)
    Q_PROPERTY(int recordingSeconds READ recordingSeconds NOTIFY mediaChanged)
    Q_PROPERTY(QString playingId READ playingId NOTIFY mediaChanged)
    Q_PROPERTY(QString serverUrl READ serverUrl NOTIFY sessionChanged)
    Q_PROPERTY(QString loginName READ loginName NOTIFY sessionChanged)
    Q_PROPERTY(QString deviceName READ deviceName NOTIFY sessionChanged)
    Q_PROPERTY(QString displayName READ displayName NOTIFY sessionChanged)
    Q_PROPERTY(QString deviceId READ deviceId NOTIFY sessionChanged)
    Q_PROPERTY(QString accountId READ accountId NOTIFY sessionChanged)
    Q_PROPERTY(QString fingerprint READ fingerprint NOTIFY sessionChanged)
    Q_PROPERTY(QString downloadDir READ downloadDir NOTIFY sessionChanged)
    Q_PROPERTY(QString quotaText READ quotaText NOTIFY sessionChanged)
    Q_PROPERTY(QString usedText READ usedText NOTIFY sessionChanged)
    Q_PROPERTY(QString reservedText READ reservedText NOTIFY sessionChanged)
    Q_PROPERTY(bool authenticated READ authenticated NOTIFY sessionChanged)
    Q_PROPERTY(bool pendingApproval READ pendingApproval NOTIFY sessionChanged)
    Q_PROPERTY(bool owner READ owner NOTIFY sessionChanged)
    Q_PROPERTY(qint64 quotaBytes READ quotaBytes NOTIFY sessionChanged)
    Q_PROPERTY(qint64 usedBytes READ usedBytes NOTIFY sessionChanged)
    Q_PROPERTY(qint64 reservedBytes READ reservedBytes NOTIFY sessionChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY statusChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(bool online READ online NOTIFY statusChanged)
    Q_PROPERTY(QVariantList devices READ devices NOTIFY devicesChanged)
    Q_PROPERTY(QVariantList pendingDevices READ pendingDevices NOTIFY devicesChanged)
    Q_PROPERTY(QVariantMap selectedDevice READ selectedDevice NOTIFY devicesChanged)
    Q_PROPERTY(QString selectedDeviceId READ selectedDeviceId NOTIFY devicesChanged)
    Q_PROPERTY(QVariantList messages READ messages NOTIFY messagesChanged)
    Q_PROPERTY(bool hasMoreMessages READ hasMoreMessages NOTIFY paginationChanged)
    Q_PROPERTY(QVariantList transfers READ transfers NOTIFY transfersChanged)
    Q_PROPERTY(QVariantList library READ library NOTIFY transfersChanged)
    Q_PROPERTY(QString inviteCode READ inviteCode NOTIFY invitationChanged)
    Q_PROPERTY(QString inviteKind READ inviteKind NOTIFY invitationChanged)
    Q_PROPERTY(QString inviteExpires READ inviteExpires NOTIFY invitationChanged)
    Q_PROPERTY(QVariantList services READ services NOTIFY servicesChanged)
    Q_PROPERTY(QVariantList quotaMembers READ quotaMembers NOTIFY quotaManagerChanged)
    Q_PROPERTY(qint64 quotaCapacity READ quotaCapacity NOTIFY quotaManagerChanged)
    Q_PROPERTY(qint64 quotaUnassigned READ quotaUnassigned NOTIFY quotaManagerChanged)
    Q_PROPERTY(bool quotaManagerBusy READ quotaManagerBusy NOTIFY quotaManagerChanged)
    Q_PROPERTY(QString quotaManagerError READ quotaManagerError NOTIFY quotaManagerChanged)
public:
    explicit Desk(QString baseDir = {}, QObject *parent = nullptr);
    ~Desk() override;
    QString serverUrl() const { return m_serverUrl; }
    QVariantList serverPresets() const { return Api::presets(); }
    QString loginName() const { return m_loginName; }
    QString deviceName() const { return m_deviceName; }
    QString displayName() const { return m_displayName; }
    QString deviceId() const { return m_deviceId; }
    QString accountId() const { return m_accountId; }
    QString fingerprint() const { return m_fingerprint; }
    QString downloadDir() const { return m_downloadDir; }
    QString quotaText() const { return m_quotaText; }
    QString usedText() const { return m_usedText; }
    QString reservedText() const { return m_reservedText; }
    bool authenticated() const { return m_authenticated; }
    bool pendingApproval() const { return m_pendingApproval; }
    bool owner() const { return m_owner; }
    qint64 quotaBytes() const { return m_quotaBytes; }
    qint64 usedBytes() const { return m_usedBytes; }
    qint64 reservedBytes() const { return m_reservedBytes; }
    QString statusText() const { return m_statusText; }
    QString errorText() const { return m_errorText; }
    bool busy() const { return m_busy; }
    bool online() const { return m_online; }
    QVariantList devices() const { return m_devices; }
    QVariantList pendingDevices() const { return m_pendingDevices; }
    QVariantMap selectedDevice() const { return m_selectedDevice; }
    QString selectedDeviceId() const { return m_selectedDeviceId; }
    QVariantList messages() const { return m_messages; }
    bool hasMoreMessages() const { return m_hasMoreMessages; }
    QVariantList transfers() const { return m_transfers; }
    QVariantList library() const { return m_library; }
    QString inviteCode() const { return m_inviteCode; }
    QString inviteKind() const { return m_inviteKind; }
    QString inviteExpires() const { return m_inviteExpires; }
    QVariantList services() const { return m_services; }
    QVariantList quotaMembers() const { return m_quotaMembers; }
    qint64 quotaCapacity() const { return m_quotaCapacity; }
    qint64 quotaUnassigned() const { return m_quotaUnassigned; }
    bool quotaManagerBusy() const { return m_quotaManagerBusy; }
    QString quotaManagerError() const { return m_quotaManagerError; }
    Q_INVOKABLE void loadQuotaMembers();
    Q_INVOKABLE void setMemberQuota(const QString &id, qint64 bytes, qint64 expected, bool reset);

    bool audioAvailable() const;
    bool sshAvailable() const;
    bool coreSshAvailable() const;
    bool recording() const { return m_recording; }
    int recordingSeconds() const { return m_recordingSeconds; }
    QString playingId() const { return m_playingId; }
    Q_INVOKABLE void startRecording();
    Q_INVOKABLE void stopRecording(bool send);
    Q_INVOKABLE void playVoice(const QString &id);
    Q_INVOKABLE void openCoreSsh(const QString &user);
    Q_INVOKABLE void openSsh(const QString &host, const QString &user, int port);
    Q_INVOKABLE bool prepareClipboardImage();
    Q_INVOKABLE void discardClipboardImage();
    Q_INVOKABLE void sendFilesTo(const QVariantList &urls, const QString &targetId);
    Q_INVOKABLE bool bootstrapAvailable(const QString &server) const;
    Q_INVOKABLE void login(const QString &server, const QString &account, const QString &password,
                           const QString &name);
    Q_INVOKABLE void registerAccount(const QString &server, const QString &account,
                                     const QString &password, const QString &name, const QString &code);
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void logout();
    Q_INVOKABLE void clearError();
    Q_INVOKABLE void clearInvite();
    bool loadingOlderMessages() const { return m_loadingOlderMessages; }
    bool loadingLibrary() const { return m_loadingLibrary; }
    bool hasMoreLibrary() const { return m_hasMoreLibrary; }
    bool quotaWarning() const { return m_authenticated && m_usedBytes + m_reservedBytes >= m_quotaBytes - m_quotaBytes / 10; }
    bool quotaExceeded() const { return m_quotaExceeded || (m_authenticated && m_usedBytes + m_reservedBytes >= m_quotaBytes); }
    bool driveReady() const { return m_driveReady; }
    QString driveStatus() const { return m_driveStatus; }
    Q_INVOKABLE void renameContact(const QString &ownerId, const QString &name);
    Q_INVOKABLE void removeFriend(const QString &ownerId);
    qint64 availableBytes() const { return qMax<qint64>(0, m_quotaBytes - m_usedBytes - m_reservedBytes); }
    QString availableText() const { return Files::prettySize(availableBytes()); }
    bool cleanupBusy() const { return m_cleanupBusy; }
    Q_INVOKABLE void closeDrive();
    Q_INVOKABLE void previewCleanup(const QString &scope);
    Q_INVOKABLE void confirmCleanup();
    Q_INVOKABLE void cancelCleanup();
    Q_INVOKABLE void markVisibleMessages(const QVariantList &ids);
    Q_INVOKABLE void uploadLibraryUrls(const QVariantList &urls);
    Q_INVOKABLE void uploadLibraryFiles();
    Q_INVOKABLE void uploadLibraryFolder();
    Q_INVOKABLE void downloadLibrary(const QString &id);
    Q_INVOKABLE void deleteHostedBatch(const QVariantList &ids);
    Q_INVOKABLE void refreshDrive();
    Q_INVOKABLE void loadOlderLibrary();
    Q_INVOKABLE void sendLibraryTo(const QVariantList &ids, const QString &deviceId);
    Q_INVOKABLE void createInvite();
    Q_INVOKABLE void createMemberInvite();
    Q_INVOKABLE void acceptInvite(const QString &code);
    Q_INVOKABLE void approveDevice(const QString &id);
    Q_INVOKABLE void revokeDevice(const QString &id);
    Q_INVOKABLE void removeContact(const QString &id);
    Q_INVOKABLE void setDirectAllowed(const QString &id, bool allow);
    Q_INVOKABLE void renameDevice(const QString &id, const QString &name);
    Q_INVOKABLE void pinDevice(const QString &id, bool pinned);
    Q_INVOKABLE void selectDevice(const QString &id);
    Q_INVOKABLE bool sendText(const QString &text);
    Q_INVOKABLE bool reply(const QString &id, const QString &text);
    Q_INVOKABLE void forward(const QString &id, const QString &peer);
    Q_INVOKABLE void deleteLocal(const QString &id);
    Q_INVOKABLE void retract(const QString &id);
    Q_INVOKABLE void retryMessage(const QString &id);
    Q_INVOKABLE void searchMessages(const QString &query);
    Q_INVOKABLE void loadOlderMessages();
    Q_INVOKABLE void chooseFiles();
    Q_INVOKABLE void chooseImages();
    Q_INVOKABLE void chooseFolder();
    Q_INVOKABLE void chooseDownloadDir();
    Q_INVOKABLE void sendFiles(const QVariantList &urls);
    Q_INVOKABLE void download(const QString &messageId);
    Q_INVOKABLE void pauseTransfer(const QString &id);
    Q_INVOKABLE void resumeTransfer(const QString &id);
    Q_INVOKABLE void cancelTransfer(const QString &id);
    Q_INVOKABLE void deleteHosted(const QString &id);
    Q_INVOKABLE void openFile(const QString &messageId);
    Q_INVOKABLE void revealFile(const QString &messageId);
    Q_INVOKABLE void copyText(const QString &text);
    Q_INVOKABLE bool clipboardHasImage() const;
    Q_INVOKABLE void sendClipboardImage();
    Q_INVOKABLE void runService(const QString &service, const QString &action);
    Remote *remote() const { return m_remote; }
    Api &api() { return m_api; }
signals:
    void sessionChanged();
    void statusChanged();
    void devicesChanged();
    void messagesChanged();
    void transfersChanged();
    void invitationChanged();
    void servicesChanged();
    void quotaManagerChanged();
    void memberQuotaSaved(const QString &id);
    void mediaChanged();
    void libraryChanged();
    void paginationChanged();
    void quotaAlert(const QString &text);
    void cleanupReady(int count, const QString &bytesText, const QString &scope);
    void notice(const QString &text);
    void signalReceived(const QJsonObject &event);
private:
    friend class Remote;
    friend class Network::PeerRelay;
    Network::PeerRelay *m_relay = nullptr;
    Remote *m_remote = nullptr;
    QString m_serverUrl{};
    QString m_loginName{};
    QString m_deviceName{};
    QString m_displayName{};
    QString m_deviceId{};
    QString m_accountId{};
    QString m_fingerprint{};
    QString m_downloadDir{};
    QString m_quotaText{};
    QString m_usedText{};
    QString m_reservedText{};
    bool m_authenticated{};
    bool m_pendingApproval{};
    bool m_owner{};
    qint64 m_quotaBytes{};
    qint64 m_usedBytes{};
    qint64 m_reservedBytes{};
    QString m_statusText{};
    QString m_errorText{};
    bool m_busy{};
    bool m_refreshPending{}, m_devicesAgain{};
    bool m_online{};
    QVariantList m_devices{};
    QVariantList m_pendingDevices{};
    QVariantMap m_selectedDevice{};
    QString m_selectedDeviceId{};
    QVariantList m_messages{};
    bool m_hasMoreMessages{};
    QVariantList m_transfers{};
    QVariantList m_library{};
    QString m_inviteCode{};
    QString m_inviteKind{};
    QString m_inviteExpires{};
    QVariantList m_services{};
    QVariantList m_quotaMembers;
    qint64 m_quotaCapacity = 0, m_quotaUnassigned = 0;
    bool m_quotaManagerBusy = false;
    QString m_quotaManagerError;
    void quotaManagerFail(const QString &reason);
    QString m_base, m_profilePath, m_search, m_bootstrapPath;
    std::unique_ptr<QLockFile> m_lock;
    Api m_api;
    QImage m_clipboard;
    QString m_clipPeer, m_playingId, m_recordPeer, m_recordFile;
    bool m_recording = false, m_recordSend = false;
    int m_recordingSeconds = 0;
    QMediaPlayer *m_player = nullptr;
    QAudioOutput *m_output = nullptr;
    QMediaCaptureSession *m_capture = nullptr;
    QAudioInput *m_input = nullptr;
    QMediaRecorder *m_recorder = nullptr;
    Identity m_identity;
    Store m_store;
    QTimer m_heartbeat, m_events, m_inventory, m_render, m_feedTimer;
    Network::Feed m_feed;
    quint64 m_epoch = 0;
    bool m_eventPending = false, m_syncPending = false, m_syncAgain = false;
    bool m_devicesPending = false, m_conversationsPending = false;
    bool m_loadingOlderMessages = false, m_loadingLibrary = false, m_hasMoreLibrary = false;
    bool m_quotaExceeded = false, m_driveReady = false, m_historyStarted = false, m_devicesReady = false;
    QString m_driveStatus;
    quint64 m_historyEpoch = 0;
    int m_syncLimit = 40;
    qint64 m_before = 0, m_cursor = 0;
    QHash<QString, QJsonObject> m_window;
    QSet<QString> m_visible;
    QByteArray m_driveKey;
    QString m_driveKeyId, m_cleanupCode;
    qint64 m_cleanupExpires = 0, m_driveBefore = 0;
    bool m_cleanupBusy = false, m_driveOpen = false, m_keyPending = false;
    bool m_driveRefreshing = false, m_keyRefreshAgain = false;
    quint64 m_driveEpoch = 0;
    quint64 m_cleanupEpoch = 0;
    bool m_pendingDriveCleanup = false;
    QList<QString> m_manifestQueue;
    QSet<QString> m_manifestPending, m_keySending;
    QHash<QString, QJsonObject> m_cloudObjects;
    QString m_cleanupScope;
    QStringList m_cleanupIds;
    QHash<QString, QByteArray> m_keys;
    QHash<QString, QVariantMap> m_peers;
    QHash<QString, Task> m_tasks;
    QList<QString> m_order;
    QSet<QString> m_readPending, m_fetching, m_sending, m_deleted, m_thumbnailPending;
    QHash<QString, QString> m_thumbnails;
    QVector<QJsonObject> m_inventoryRecords;

    template <class Work, class Finish>
    void worker(Work work, Finish finish) {
        using Value = std::invoke_result_t<Work>;
        auto *watcher = new QFutureWatcher<Value>(this);
        connect(watcher, &QFutureWatcher<Value>::finished, this,
                [this, watcher, epoch = m_epoch, finish = std::move(finish)]() mutable {
            watcher->deleteLater();
            if (epoch == m_epoch) finish(watcher->result());
        });
        watcher->setFuture(QtConcurrent::run(std::move(work)));
    }
    void changeBusy(bool active);
    void fail(const QString &message);
    void status(const QString &message);
    void authenticate(const QString &server, const QString &account, const QString &password,
                      const QString &name, const QString &code, bool registering);
    void acceptSession(const QJsonObject &response);
    void updateUser(const QJsonObject &user);
    void heartbeat();
    void fetchDevices();
    void renderDevices();
    void conversations();
    void requestInvite(bool member);
    void accountAction(const QString &path, const QJsonObject &params = {}, bool remove = false);
    void poll();
    void sync(bool older = false);
    void resetHistory();
    void cacheMessage(const QJsonObject &card);
    bool saveMessage(const QJsonObject &card);
    void fetchMessage(const QString &id);
    bool ingest(const QJsonObject &wire);
    void renderMessages();
    void markRead();
    bool textTo(const QString &peer, const QString &body, const QString &replyTo = {});
    bool enqueue(const QJsonObject &payload);
    void submitMessage(const QString &id);
    void restoreOutbox();
    void loadThumbnail(const QString &messageId, const QString &path);
    void startUpload(const QString &peer, const QString &path, const QString &kind = {}, bool standalone = false);
    void restoreJobs();
    void schedule();
    void startTask(const Task &job);
    void handshake(const Task &job);
    void nextChunk(const Task &job);
    void downloadChunk(const Task &, const Files::Stop &, int, std::function<void()>, bool);
    void finishUpload(const Task &job);
    void finishDownload(const Task &job);
    void transferError(const Task &job, const QString &error, bool retry = false);
    void persist(const Task &job);
    void renderTransfers();
    void refreshLibrary();
    void loadLibrary(bool older);
    void renderLibrary();
    void loadManifests();
    void updateDriveKey();
    void enableDrive(const QString &keyId, const QByteArray &key);
    void setDriveStatus(const QString &status);
    void shareDriveKey(const QString &peer);
    void publishDriveEntry(const Task &job);
    void completeDriveUpload(const Task &job);
    void submitChatAttachment(const Task &job);
    void acceptDriveManifest(const QString &id, const QJsonObject &payload);
    Result<QJsonObject> unpackEntry(const QString &id, const QJsonObject &wire) const;
    bool saveDriveCard(const QJsonObject &card);
    bool jobAllowed(const Task &task) const;
    QJsonObject localCard(const QString &id) const;
    void cleanupPreview(const QString &scope, const QStringList &ids);
    void markDeleted(const QString &id);
    void quotaError(const Response &r);
    void fetchServices();
    QString cachePath(const QString &id) const;
    bool validPeer(const QString &id) const;
    bool current(const Task &job, const Files::Stop &stop) const;
};
} // namespace PaDesk



