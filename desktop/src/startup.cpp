#include "startup.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QScopeGuard>
#ifdef Q_OS_WIN
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#endif

namespace PaDesk::Startup {
#ifdef Q_OS_WIN
namespace {
using Microsoft::WRL::ComPtr;
constexpr wchar_t label[] = L"PaDesk | Launch at sign-in";
struct Apartment {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~Apartment() { if (SUCCEEDED(hr)) CoUninitialize(); }
    bool valid() const { return SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE; }
};
QString shortcutPath(const QString &testRoot) {
    if (!testRoot.isEmpty())
        return QDir(testRoot).absoluteFilePath("startup/PaDesk.lnk");
    if (QCoreApplication::applicationName() != "PaDesk") return {};
    PWSTR raw = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(FOLDERID_Startup, KF_FLAG_DEFAULT, nullptr, &raw);
    const QString folder = SUCCEEDED(hr) && raw ? QString::fromWCharArray(raw) : QString();
    CoTaskMemFree(raw);
    if (folder.isEmpty() || !QDir(folder).exists()) return {};
    return QDir(folder).filePath("PaDesk.lnk");
}
QString native(const QString &path) { return QDir::toNativeSeparators(QDir::cleanPath(path)); }
ComPtr<IShellLinkW> shellLink() {
    ComPtr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(link.GetAddressOf())))) return {};
    return link;
}
enum class State { Missing, Current, Previous, Foreign };
State inspect(const QString &path) {
    if (path.isEmpty()) return State::Foreign;
    const auto name = native(path).toStdWString();
    const auto attr = GetFileAttributesW(name.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        const auto err = GetLastError();
        return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND ? State::Missing : State::Foreign;
    }
    if (attr & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) return State::Foreign;
    const auto link = shellLink();
    ComPtr<IPersistFile> file;
    wchar_t target[32768]{}, description[256]{}, args[4096]{};
    if (!link || FAILED(link.As(&file)) || FAILED(file->Load(name.c_str(), STGM_READ)) ||
        FAILED(link->GetDescription(description, 256)) || wcscmp(label, description) ||
        FAILED(link->GetArguments(args, 4096)) || args[0] ||
        FAILED(link->GetPath(target, 32768, nullptr, SLGP_RAWPATH))) return State::Foreign;
    const QString saved = QString::fromWCharArray(target);
    const QString exe = QCoreApplication::applicationFilePath();
    if (native(saved).compare(native(exe), Qt::CaseInsensitive) == 0) return State::Current;
    return QFileInfo(saved).fileName().compare(QFileInfo(exe).fileName(), Qt::CaseInsensitive) == 0
        ? State::Previous : State::Foreign;
}

bool save(const QString &path, State expected) {
    const auto link = shellLink();
    ComPtr<IPersistStream> persist;
    ComPtr<IStream> stream;
    const auto exe = native(QCoreApplication::applicationFilePath()).toStdWString();
    const auto dir = native(QCoreApplication::applicationDirPath()).toStdWString();
    if (!link || FAILED(link->SetPath(exe.c_str())) || FAILED(link->SetWorkingDirectory(dir.c_str())) ||
        FAILED(link->SetDescription(label)) || FAILED(link->SetShowCmd(SW_SHOWNORMAL)) ||
        FAILED(link.As(&persist)) || FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
        FAILED(persist->Save(stream.Get(), TRUE))) return false;
    STATSTG info{};
    if (FAILED(stream->Stat(&info, STATFLAG_NONAME)) || info.cbSize.QuadPart == 0 ||
        info.cbSize.QuadPart > 1024 * 1024 || FAILED(stream->Seek({}, STREAM_SEEK_SET, nullptr))) return false;
    QByteArray data(qsizetype(info.cbSize.QuadPart), Qt::Uninitialized);
    ULONG read = 0;
    if (FAILED(stream->Read(data.data(), ULONG(data.size()), &read)) || read != ULONG(data.size())) return false;
    // Write a new file beside the shortcut. Never open an existing .lnk
    // for writing, even when updating a shortcut for an older installation.
    QString staged;
    {
        QTemporaryFile file(path + ".XXXXXX.tmp");
        if (!file.open() || file.write(data) != data.size() || !file.flush()) return false;
        staged = file.fileName();
        file.setAutoRemove(false);
    }
    const auto src = native(staged).toStdWString();
    auto cleanup = qScopeGuard([&] { DeleteFileW(src.c_str()); });
    if (inspect(staged) != State::Current || inspect(path) != expected) return false;
    const auto dest = native(path).toStdWString();
    const DWORD flags = MOVEFILE_WRITE_THROUGH |
        (expected == State::Previous ? MOVEFILE_REPLACE_EXISTING : 0);
    if (!MoveFileExW(src.c_str(), dest.c_str(), flags)) return false;
    cleanup.dismiss();
    return true;
}
}
#endif

bool enabled(const QString &testRoot) {
#ifdef Q_OS_WIN
    Apartment com;
    return com.valid() && inspect(shortcutPath(testRoot)) == State::Current;
#else
    Q_UNUSED(testRoot)
    return false;
#endif
}

bool setEnabled(bool on, const QString &testRoot, QString *error) {
    if (error) error->clear();
#ifdef Q_OS_WIN
    Apartment com;
    const QString path = shortcutPath(testRoot);
    if (com.valid() && !path.isEmpty()) {
        const auto state = inspect(path);
        if (state == State::Foreign) {
            if (error) *error = QStringLiteral("启动文件夹中已有其他同名快捷方式，未更改。");
            return false;
        }
        if (on && state == State::Current) return true;
        if (!on && state == State::Missing) return true;
        if (!on && DeleteFileW(native(path).toStdWString().c_str())) return true;
        if (on && (testRoot.isEmpty() || QDir().mkpath(QFileInfo(path).absolutePath())) &&
            save(path, state) && inspect(path) == State::Current) return true;
    }
#else
    Q_UNUSED(on)
    Q_UNUSED(testRoot)
#endif
    if (error) *error = QStringLiteral("无法更改开机自启，请检查当前用户的启动文件夹。");
    return false;
}
} // namespace PaDesk::Startup
