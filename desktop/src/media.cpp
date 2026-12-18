#ifdef _WIN32
#include "terminal.h"
#endif
#include "desk.h"
#include <QAudioDevice>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QGuiApplication>
#include <QHostAddress>
#include <QMediaDevices>
#include <QMediaFormat>
#include <QMimeData>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QWindow>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace PaDesk {
namespace {
QFileDialog *dialog(const QString &title, QFileDialog::FileMode mode) {
    auto *picker = new QFileDialog(nullptr, title);
    picker->setAttribute(Qt::WA_DeleteOnClose);
    picker->setFileMode(mode);
    picker->setOption(QFileDialog::DontResolveSymlinks);
    if (mode == QFileDialog::Directory) picker->setOption(QFileDialog::ShowDirsOnly);
    picker->setWindowModality(Qt::ApplicationModal);
    return picker;
}
QString localPath(const QJsonObject &card) {
    const auto path = card["localPath"].toString();
    return !card["retracted"].toBool() && Files::safeSource(path) ? path : QString{};
}
QString sshProgram() {
#ifdef Q_OS_WIN
    wchar_t root[MAX_PATH];
    const UINT len = GetSystemDirectoryW(root, MAX_PATH);
    if (!len || len >= MAX_PATH) return {};
    const auto path = QDir(QString::fromWCharArray(root)).filePath("OpenSSH/ssh.exe");
    return QFileInfo(path).isFile() ? path : QString{};
#else
    return {};
#endif
}
QString terminalProgram() {
#ifdef Q_OS_WIN
    const auto local = qEnvironmentVariable("LOCALAPPDATA");
    if (local.isEmpty()) return {};
    const auto wt = QDir(local).filePath("Microsoft/WindowsApps/wt.exe");
    if (QFileInfo::exists(wt)) return wt;
#endif
    return {};
}
} // namespace

void Desk::chooseFiles() {
    const auto peer = m_selectedDeviceId;
    if (!validPeer(peer)) return fail(QStringLiteral("请选择一个接收设备。"));
    auto *picker = dialog(QStringLiteral("发送文件"), QFileDialog::ExistingFiles);
    connect(picker, &QFileDialog::filesSelected, this, [this, peer, epoch = m_epoch](const QStringList &files) {
        if (epoch != m_epoch || peer != m_selectedDeviceId) return;
        for (const auto &path : files) startUpload(peer, path);
    });
    picker->open();
}
void Desk::chooseImages() {
    const auto peer = m_selectedDeviceId;
    if (!validPeer(peer)) return fail(QStringLiteral("请选择一个接收设备。"));
    auto *picker = dialog(QStringLiteral("发送原图"), QFileDialog::ExistingFiles);
    picker->setNameFilter(QStringLiteral("图片 (*.png *.jpg *.jpeg *.gif *.bmp *.webp *.heic *.avif)"));
    connect(picker, &QFileDialog::filesSelected, this, [this, peer, epoch = m_epoch](const QStringList &files) {
        if (epoch != m_epoch || peer != m_selectedDeviceId) return;
        for (const auto &path : files) startUpload(peer, path);
    });
    picker->open();
}
void Desk::chooseFolder() {
    const auto peer = m_selectedDeviceId;
    if (!validPeer(peer)) return fail(QStringLiteral("请选择一个接收设备。"));
    auto *picker = dialog(QStringLiteral("发送文件夹"), QFileDialog::Directory);
    connect(picker, &QFileDialog::fileSelected, this, [this, peer, epoch = m_epoch](const QString &path) {
        if (epoch == m_epoch && peer == m_selectedDeviceId) startUpload(peer, path);
    });
    picker->open();
}
void Desk::chooseDownloadDir() {
    auto *picker = dialog(QStringLiteral("选择下载目录"), QFileDialog::Directory);
    picker->setDirectory(m_downloadDir);
    connect(picker, &QFileDialog::fileSelected, this, [this, epoch = m_epoch](const QString &path) {
        if (epoch != m_epoch) return;
        if (!Files::safeSource(path) || !QFileInfo(path).isDir() || !QFileInfo(path).isWritable())
            return fail(QStringLiteral("请选择可写的本地目录。"));
        m_downloadDir = path;
        QSettings(QDir(m_base).filePath("client.ini"), QSettings::IniFormat).setValue("downloads", path);
        emit sessionChanged();
    });
    picker->open();
}
void Desk::sendFiles(const QVariantList &urls) { sendFilesTo(urls, m_selectedDeviceId); }
void Desk::sendFilesTo(const QVariantList &urls, const QString &targetId) {
    if (!validPeer(targetId) || m_selectedDeviceId != targetId)
        return fail(QStringLiteral("接收设备已改变，请重新选择。"));
    if (urls.size() > Files::maxEntries) return fail(QStringLiteral("选择项目过多，请分批发送。"));
    QStringList paths;
    for (const auto &value : urls) {
        const QUrl url = value.toUrl();
        if (!url.isLocalFile() || !url.host().isEmpty() || !Files::safeSource(url.toLocalFile()))
            return fail(QStringLiteral("仅支持本机文件及目录，不能拖入链接。"));
        paths.append(url.toLocalFile());
    }
    for (const auto &path : std::as_const(paths)) startUpload(targetId, path);
}
void Desk::openFile(const QString &id) {
    const auto path = localPath(localCard(id));
    if (path.isEmpty()) return fail(QStringLiteral("找不到本机文件。"));
    if (!Files::safeToOpen(path))
        return fail(QStringLiteral("此类型不直接打开，请先定位文件并核验来源。"));
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path))) fail(QStringLiteral("系统无法打开此文件。"));
}
void Desk::revealFile(const QString &id) {
    const auto path = localPath(localCard(id));
    if (path.isEmpty()) return fail(QStringLiteral("找不到本机文件。"));
#ifdef Q_OS_WIN
    wchar_t windows[MAX_PATH];
    const UINT len = GetWindowsDirectoryW(windows, MAX_PATH);
    if (len && len < MAX_PATH && QProcess::startDetached(
        QDir(QString::fromWCharArray(windows)).filePath("explorer.exe"),
        {"/select,", QDir::toNativeSeparators(path)})) return;
#endif
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath())))
        fail(QStringLiteral("无法打开文件所在目录。"));
}
void Desk::copyText(const QString &text) {
    if (auto *clipboard = QGuiApplication::clipboard()) clipboard->setText(text);
}
bool Desk::clipboardHasImage() const {
    const auto *clipboard = QGuiApplication::clipboard();
    return clipboard && clipboard->mimeData() && clipboard->mimeData()->hasImage();
}
bool Desk::prepareClipboardImage() {
    discardClipboardImage();
    if (!validPeer(m_selectedDeviceId) || !clipboardHasImage()) return false;
    const auto image = QGuiApplication::clipboard()->image();
    if (image.isNull() || image.sizeInBytes() > 128LL * 1024 * 1024) {
        fail(QStringLiteral("剪贴板图片不可用或过大。"));
        return false;
    }
    m_clipboard = image;
    m_clipPeer = m_selectedDeviceId;
    return true;
}
void Desk::discardClipboardImage() { m_clipboard = {}; m_clipPeer.clear(); }
void Desk::sendClipboardImage() {
    const auto peer = m_clipPeer;
    const auto image = m_clipboard;
    discardClipboardImage();
    if (!validPeer(peer) || m_selectedDeviceId != peer || image.isNull())
        return fail(QStringLiteral("图片或接收设备已变化，请重新粘贴。"));
    const auto folder = QDir(m_profilePath).filePath("outgoing");
    const auto path = QDir(folder).filePath(QStringLiteral("截图-") + newId() + ".png");
    worker([folder, path, image] {
        QSaveFile file(path);
        return QDir().mkpath(folder) && Files::safeSource(folder) && file.open(QIODevice::WriteOnly) &&
            image.save(&file, "PNG") && file.commit();
    }, [this, path, peer](bool saved) {
        if (!saved) return fail(QStringLiteral("无法保存剪贴板图片。"));
        if (!validPeer(peer)) return fail(QStringLiteral("接收设备已失去授权。"));
        startUpload(peer, path, "image");
    });
}

bool Desk::audioAvailable() const { return !QMediaDevices::defaultAudioInput().isNull(); }
void Desk::startRecording() {
    if (m_recording || !m_recordPeer.isEmpty() || !validPeer(m_selectedDeviceId)) return;
    if (!audioAvailable()) return fail(QStringLiteral("没有可用的麦克风。"));
    const auto folder = QDir(m_profilePath).filePath("outgoing");
    if (!QDir().mkpath(folder) || !Files::safeSource(folder)) return fail(QStringLiteral("无法创建本地录音目录。"));
    if (!m_capture) {
        m_capture = new QMediaCaptureSession(this);
        m_input = new QAudioInput(this);
        m_recorder = new QMediaRecorder(this);
        m_capture->setAudioInput(m_input);
        m_capture->setRecorder(m_recorder);
        connect(m_recorder, &QMediaRecorder::errorOccurred, this, [this](QMediaRecorder::Error, const QString &) {
            m_recordSend = false;
            m_recording = false;
            m_recordPeer.clear();
            emit mediaChanged();
            fail(QStringLiteral("录音失败，请检查麦克风权限和本地空间。"));
        });
        connect(m_recorder, &QMediaRecorder::durationChanged, this, [this](qint64 ms) {
            m_recordingSeconds = static_cast<int>(ms / 1000);
            emit mediaChanged();
            if (m_recordingSeconds >= 120 && m_recording) stopRecording(true);
        });
        connect(m_recorder, &QMediaRecorder::recorderStateChanged, this, [this](QMediaRecorder::RecorderState state) {
            if (state == QMediaRecorder::RecordingState) {
                m_recording = true;
                emit mediaChanged();
            } else if (state == QMediaRecorder::StoppedState) {
                const auto peer = m_recordPeer, path = m_recordFile;
                const bool send = m_recordSend && m_recorder->error() == QMediaRecorder::NoError &&
                                  validPeer(peer) && peer == m_selectedDeviceId && QFileInfo(path).size() > 128;
                m_recordSend = false; m_recording = false;
                m_recordPeer.clear(); m_recordFile.clear();
                emit mediaChanged();
                if (send) startUpload(peer, path, "voice");
                else if (!path.isEmpty()) QFile::remove(path);
            }
        });
    }
    if (m_player) m_player->stop();
    QMediaFormat format(QMediaFormat::Mpeg4Audio);
    format.setAudioCodec(QMediaFormat::AudioCodec::AAC);
    QString extension = ".m4a";
    if (!format.isSupported(QMediaFormat::Encode)) {
        format.setFileFormat(QMediaFormat::Wave);
        format.setAudioCodec(QMediaFormat::AudioCodec::Wave);
        if (!format.isSupported(QMediaFormat::Encode)) return fail(QStringLiteral("系统不支持可用的录音格式。"));
        extension = ".wav";
    }
    m_recordPeer = m_selectedDeviceId;
    m_recordFile = QDir(folder).filePath(QStringLiteral("语音-") + newId() + extension);
    m_recordSend = false;
    m_recordingSeconds = 0;
    m_recorder->setMediaFormat(format);
    m_recorder->setAudioChannelCount(1);
    m_recorder->setAudioBitRate(64000);
    m_recorder->setOutputLocation(QUrl::fromLocalFile(m_recordFile));
    m_recorder->record();
}
void Desk::stopRecording(bool send) {
    if (!m_recorder || m_recordPeer.isEmpty()) return;
    m_recordSend = send && m_recordPeer == m_selectedDeviceId;
    m_recorder->stop();
}
void Desk::playVoice(const QString &id) {
    if (m_recording) return;
    if (m_player && id == m_playingId) { m_player->stop(); return; }
    const auto message = m_store.get("message", id);
    const auto path = localPath(message);
    if (message["type"] != "voice" || path.isEmpty()) return fail(QStringLiteral("请先下载语音。"));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return fail(QStringLiteral("无法打开语音文件。"));
    const auto header = file.read(16);
    if (!(header.mid(4, 4) == "ftyp" || (header.startsWith("RIFF") && header.mid(8, 4) == "WAVE") ||
          header.startsWith("OggS") || header.startsWith(QByteArray::fromHex("1a45dfa3"))))
        return fail(QStringLiteral("不支持此语音格式。"));
    if (!m_player) {
        m_player = new QMediaPlayer(this);
        m_output = new QAudioOutput(this);
        m_player->setAudioOutput(m_output);
        connect(m_player, &QMediaPlayer::playbackStateChanged, this, [this](QMediaPlayer::PlaybackState state) {
            if (state == QMediaPlayer::StoppedState) { m_playingId.clear(); emit mediaChanged(); }
        });
        connect(m_player, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error, const QString &) {
            m_playingId.clear(); emit mediaChanged(); fail(QStringLiteral("系统无法播放此语音文件。"));
        });
    }
    m_player->setSource(QUrl::fromLocalFile(path));
    m_playingId = id;
    emit mediaChanged();
    m_player->play();
}

bool Desk::sshAvailable() const { return !sshProgram().isEmpty() && !terminalProgram().isEmpty(); }
bool Desk::coreSshAvailable() const {
#ifdef Q_OS_WIN
    return sizeof(PADESK_CORE_HOST_KEY) > 1 && Api::isPreset(QUrl(m_serverUrl));
#else
    return false;
#endif
}
void Desk::openCoreSsh(const QString &user) {
#ifdef Q_OS_WIN
    if (!m_authenticated || !m_owner || !sshAvailable())
        return fail(QStringLiteral("仅所有者可用，请检查 Windows Terminal 和系统 OpenSSH。"));
    const auto origin = QUrl(m_serverUrl);
    const bool lan = Api::isLan(origin);
    if (!coreSshAvailable())
        return fail(QStringLiteral("PaCore SSH 需要预设入口和已配置的主机公钥。"));
    if (!CoreTerminal::validUser(user)) return fail(QStringLiteral("请检查 Ubuntu 用户名。"));
    m_api.post("/terminal/grant", {}, [this, epoch = m_epoch, origin, user, lan](Response r) {
        if (m_epoch != epoch || !m_authenticated || !m_owner || QUrl(m_serverUrl) != origin) return;
        if (!r.ok()) return fail(r.status == 404 ? QStringLiteral("PaCore 尚未启用所有者 SSH。") : r.error);
        auto grant = m_identity.openTerminalGrant(unbase64(r.json["box"].toString()));
        if (!grant) return fail(grant.error);
        QUrl url = origin;
        url.setScheme("wss");
        url.setPath("/v1/terminal/ssh");
        QNetworkRequest req(url);
        req.setRawHeader("Authorization", QByteArray("PaDeskSSH ") + grant.value.toHex());
        wipe(grant.value);
        const auto client = sshProgram();
        auto *channel = new CoreTerminal(this);
        connect(&m_api, &Api::sessionReset, channel, &CoreTerminal::stop);
        connect(channel, &CoreTerminal::failed, this, &Desk::fail);
        connect(channel, &CoreTerminal::accessEnded, this, [this] { status(QStringLiteral("SSH 授权已结束。")); });
        if (!channel->listen(std::move(req), client, lan ? QByteArray::fromHex(PADESK_LAN_CERT_SHA256) : QByteArray{})) {
            channel->stop();
            return fail(QStringLiteral("无法初始化 PaCore 本机 SSH 通道。"));
        }
        auto options = channel->arguments(user);
        QStringList args{"-w", "new", "new-tab", "--title", "PaCore SSH", client};
        args.append(options);
        if (options.isEmpty() || !QProcess::startDetached(terminalProgram(), args)) {
            channel->stop();
            return fail(QStringLiteral("系统终端启动失败。"));
        }
    });
#else
    Q_UNUSED(user)
    fail(QStringLiteral("PaCore 专用终端目前支持 Windows。"));
#endif
}
void Desk::openSsh(const QString &host, const QString &user, int port) {
    if (!m_authenticated || !m_owner || !sshAvailable())
        return fail(QStringLiteral("需要所有者身份、Windows Terminal 和系统 OpenSSH 客户端。"));
    static const QRegularExpression username(QStringLiteral(R"(\A[a-zA-Z_][a-zA-Z0-9_.-]{0,63}\z)"));
    static const QRegularExpression domain(QStringLiteral(R"(\A[a-zA-Z0-9](?:[a-zA-Z0-9.-]{0,251}[a-zA-Z0-9])?\z)"));
    QHostAddress address;
    if (!username.match(user).hasMatch() || port <= 0 || port > 65535 || host.contains('%') ||
        (!domain.match(host).hasMatch() && !address.setAddress(host)) || host.contains(".."))
        return fail(QStringLiteral("请检查主机、用户名和端口。"));
    // No shell, command field, password collection, or automatic host-key acceptance.
    const QStringList args{"-w", "new", "new-tab", "--title", "PaDesk SSH", sshProgram(), "-o",
        "StrictHostKeyChecking=ask", "-o", "ForwardAgent=no", "-o", "ClearAllForwardings=yes",
        "-o", "PermitLocalCommand=no", "-p", QString::number(port), "-l", user, host};
    if (!QProcess::startDetached(terminalProgram(), args)) fail(QStringLiteral("无法启动系统终端。"));
}
} // namespace PaDesk


