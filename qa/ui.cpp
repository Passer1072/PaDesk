// Test only. Keep all state, keys, artifacts and loopback server data under this build.
#include "desk.h"
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <qpa/qplatformdrag.h>
#include <qpa/qwindowsysteminterface.h>
#include <QFontDatabase>
#include <QInputMethodEvent>
#include <QMimeData>
#include <QNetworkProxy>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSettings>
#include <QStyleHints>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QtTest>
#include <algorithm>
#include <stdexcept>

using namespace PaDesk;
namespace {
QString output;
QStringList qmlWarnings;
QStringList operations;
void check(bool ok, const QString &why) {
    if (!ok) throw std::runtime_error(why.toUtf8().constData());
}
template<typename F> void await(F done, const QString &what, int limit = 12000) {
    QElapsedTimer timer;
    timer.start();
    while (!done()) {
        check(timer.elapsed() < limit, "Timed out: " + what);
        QTest::qWait(15);
    }
}
QVariantMap row(const QVariantList &rows, const QString &key, const QString &value) {
    for (const auto &v : rows) {
        auto m = v.toMap();
        if (m.value(key).toString() == value) return m;
    }
    return {};
}
void writeFile(const QString &path, const QByteArray &bytes) {
    QFile f(path);
    check(f.open(QIODevice::NewOnly | QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.flush(), "write fixture");
}
QByteArray readFile(const QString &path) {
    QFile f(path);
    check(f.open(QIODevice::ReadOnly), "read received file");
    return f.readAll();
}

// Only a child process using disposable local accounts. Never inherits live service settings.
struct LocalCore {
    QTemporaryDir dir{output + "/core-XXXXXX"};
    QProcess process;
    QString origin;
    const QString secret = QString::fromLatin1(randomBytes(22).toHex());
    const QString code = QString::fromLatin1(randomBytes(22).toHex());
    void start(qint64 ownerQuota = -1, qint64 memberQuota = -1, qint64 capacity = -1) {
        const auto exe = qEnvironmentVariable("PADESK_TEST_CORE");
        check(QFileInfo(exe).isAbsolute() && QFileInfo(exe).isExecutable(), "Set PADESK_TEST_CORE to a local PaCore executable.");
        check(dir.isValid(), "create isolated test dir");
        QTcpServer socket;
        check(socket.listen(QHostAddress::LocalHost, 0), "reserve loopback port");
        const auto port = socket.serverPort();
        const QString addr = "127.0.0.1:" + QString::number(port);
        origin = "http://" + addr;
        QProcessEnvironment env;
        for (const auto *key : {"SystemRoot", "PATH", "LD_LIBRARY_PATH"}) {
            if (qEnvironmentVariableIsSet(key)) env.insert(key, qEnvironmentVariable(key));
        }
        for (const auto *key : {"TEMP", "TMP", "TMPDIR"}) env.insert(key, dir.path());
        env.insert("PACORE_LISTEN", addr);
        env.insert("PACORE_DATA_DIR", dir.filePath("store"));
        env.insert("PACORE_BOOTSTRAP_CODE", code);
        env.insert("PACORE_FLOOR_BYTES", "1048576");
        if (ownerQuota >= 0) env.insert("PACORE_OWNER_BYTES", QString::number(ownerQuota));
        if (memberQuota >= 0) env.insert("PACORE_MEMBER_BYTES", QString::number(memberQuota));
        if (capacity >= 0) env.insert("PACORE_CAPACITY_BYTES", QString::number(capacity));
        process.setProcessEnvironment(env);
        process.setWorkingDirectory(dir.path());
        process.setStandardErrorFile(QProcess::nullDevice());
        process.setStandardOutputFile(QProcess::nullDevice());
        socket.close();
        process.start(exe, QStringList{});
        check(process.waitForStarted(5000), "start test PaCore");
        await([&] {
            check(process.state() == QProcess::Running, "local test process exited");
            QTcpSocket probe;
            probe.connectToHost(QHostAddress::LocalHost, port);
            return probe.waitForConnected(100);
        }, "PaCore loopback");
    }
    ~LocalCore() {
        if (process.state() != QProcess::NotRunning) {
            process.kill();
            process.waitForFinished(3000);
        }
    }
};

QRectF scene(QQuickItem *item) { return item->mapRectToScene(item->boundingRect()); }
QRectF visiblePart(QQuickItem *item) {
    auto r = scene(item).intersected(QRectF(QPointF(0,0), item->window()->size()));
    for (auto p = item->parentItem(); p; p = p->parentItem()) if (p->clip()) r = r.intersected(scene(p));
    return r;
}
QQuickItem *locate(QQuickItem *root, const QString &value, const char *property = "objectName") {
    if (!root || !root->isVisible() || root->opacity() <= 0) return nullptr;
    const auto children = root->childItems();
    for (auto it = children.crbegin(); it != children.crend(); ++it)
        if (auto item = locate(*it, value, property)) return item;
    if (root->property(property).toString() == value && root->width() > 0 && root->height() > 0)
        return root;
    return nullptr;
}

struct Client {
    const QString label;
    Desk desk;
    QQmlApplicationEngine engine;
    QQuickWindow *w{};
    Client(const QString &base, const QString &id, const QString &origin)
        : label(id), desk(QDir(base).filePath(id)) {
        QObject::connect(&engine, &QQmlEngine::warnings, &engine, [](const QList<QQmlError> &warnings) {
            for (const auto &warning : warnings) qmlWarnings << warning.toString();
        });
        engine.rootContext()->setContextProperty("desk", &desk);
        engine.load(QUrl("qrc:/qml/Main.qml"));
        check(engine.rootObjects().size() == 1, "Main.qml missing or invalid");
        w = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        check(w && w->objectName() == "paDeskWindow", "invalid root window");
        size(1160, 800);
        focus();
        // No preset or saved URL is ever submitted. Use only the isolated child.
        check(origin.startsWith("http://127.0.0.1:"), "blocked a non-test endpoint");
        if (desk.serverPresets().isEmpty())
            check(text("serverUrl").isEmpty() && !find("chooseServer"),"public build must not offer private presets");
        edit("serverUrl", origin);
        edit("deviceName", id);
    }
    void focus() {
        if (w->isActive()) return;
        w->requestActivate();
        await([&]{ return w->isActive(); }, label + " window activation", 1500);
    }
    void size(int width, int height) {
        w->resize(width, height);
        QTest::qWait(26);
        check(w->size() == QSize(width, height), "unexpected client area");
    }
    QQuickItem *find(const QString &name, const char *prop = "objectName") {
        return locate(w->contentItem(), name, prop);
    }
    QQuickItem *item(const QString &name) {
        auto it = find(name);
        check(it, label + " missing visible control " + name);
        return it;
    }
    QPoint point(const QString &name) {
        check(name != "launchSsh", "test clients must never launch an external terminal");
        const auto it = item(name);
        const auto box = scene(it);
        const auto part = visiblePart(it);
        check(it->isEnabled(), label + " disabled control " + name);
        check(part.contains(box.center()), label + " occluded control " + name + " at " +
            QString::number(box.x()) + "," + QString::number(box.y()));
        return box.center().toPoint();
    }
    bool inView(const QString &name) {
        const auto it = find(name);
        return it && visiblePart(it).adjusted(-1, -1, 1, 1).contains(scene(it));
    }
    void fits(const QString &name) {
        check(inView(name),
              QString("%1 clipped at %2x%3").arg(name).arg(w->width()).arg(w->height()));
    }
    void tap(const QString &name, Qt::MouseButton button = Qt::LeftButton) {
        focus();
        operations << label + "/tap/" + name;
        const auto pos = point(name);
        if (auto *launch = find("launchSsh"))
            check(!scene(launch).contains(pos), "overlap with terminal launch button");
        QTest::mouseClick(w, button, Qt::NoModifier, pos);
    }
    void click(const QString &name, Qt::MouseButton button = Qt::LeftButton) {
        tap(name,button);
        QTest::qWait(25);
    }
    void nextFrame(const QString &reason) {
        QSignalSpy frames(w, &QQuickWindow::frameSwapped);
        check(frames.isValid(), "observe Qt frame");
        w->update();
        await([&]{ return !frames.isEmpty(); }, label + " rendered " + reason, 2500);
    }
    void tapToShow(const QString &from, const QString &to) {
        tap(from);
        const auto ready = [&]{
            auto *action = find(to);
            return action && action->isEnabled() && inView(to);
        };
        await(ready, label + " visible enabled " + to + " after " + from, 2500);
        // The popup can be visible before the first layout of its controls.
        nextFrame(to);
        check(ready(), label + " lost action after layout: " + to);
    }
    void wheel(const QString &name, int ticks) {
        focus();
        const auto pos = point(name);
        QTest::mouseMove(w, pos);
        QWheelEvent wheel(pos, w->mapToGlobal(pos), {}, QPoint(0, ticks * 120), Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        wheel.setTimestamp(quint64(QDateTime::currentMSecsSinceEpoch()));
        operations << label + "/scroll/" + name;
        QApplication::sendEvent(w, &wheel);
        QTest::qWait(230);
        await([&] { return !item(name)->property("moving").toBool(); }, "scroll settle on " + name, 3000);
    }
    void key(Qt::Key k, Qt::KeyboardModifiers mod = Qt::NoModifier) {
        check(!find("launchSsh") || (k != Qt::Key_Return && k != Qt::Key_Enter && k != Qt::Key_Space),
              "activation keys forbidden in terminal sheet");
        focus();
        QTest::keyClick(w, k, mod);
        QTest::qWait(20);
    }
    void esc() { key(Qt::Key_Escape); }
    QString text(const QString &name) { return item(name)->property("text").toString(); }
    void commit(const QString &s) {
        QInputMethodEvent input;
        input.setCommitString(s);
        check(w->activeFocusItem(), "missing input target");
        QApplication::sendEvent(w->activeFocusItem(), &input);
        QTest::qWait(15);
    }
    void edit(const QString &name, const QString &value) {
        click(name);
        check(item(name)->hasActiveFocus(), label + " missing focus " + name);
        key(Qt::Key_A, Qt::ControlModifier);
        if (value.isEmpty()) key(Qt::Key_Backspace);
        else commit(value);
        check(text(name) == value, label + " input rejected by " + name);
    }
    QImage shot(const QString &name) {
        // Call only for screens without credentials, codes or user data.
        const auto image = w->grabWindow();
        check(!image.isNull() && image.save(output + "/" + name + ".png"), "capture " + name);
        if (name.startsWith("narrow-") || name.startsWith("drive-normal-360") ||
            name.startsWith("drive-marked-360") || name == "drive-zoom-150") {
            // Inspect all four exposed edges, including the upper-right profile
            // area. A translucent mask can leave half an avatar or toolbar.
            const QRgb fill = image.pixel(1,1);
            const int margin = qRound(7 * w->devicePixelRatio());
            check(qAlpha(fill) == 255,"unpainted edge: " + name);
            // Fractional DPR can round the last physical pixel beyond the
            // overlay. Keep the surrounding six logical pixels under test.
            for (int y = 1; y + 1 < image.height(); ++y) {
                for (int x = 1; x + 1 < image.width(); ++x) {
                    if (y >= margin && y < image.height()-margin && x >= margin && x < image.width()-margin)
                        continue;
                    if (image.pixel(x,y) != fill)
                        check(false,QString("nonuniform modal frame %1 at %2,%3").arg(name).arg(x).arg(y));
                }
            }
        }
        if (name.startsWith("login")) checkIcon("authAppearance", image);
        if (name.startsWith("layout-")) {
            for (const auto *button : {"deviceSwitcher", "openAppearance", "searchMessages", "sendMessage"})
                checkIcon(button, image);
        }
        return image;
    }
    void checkIcon(const QString &name, const QImage &image) {
        // Hit testing alone misses clickable but blank controls. Sample the strokes inside
        // the icon, away from button outlines, for the selected theme and actual DPR.
        const auto button = item(name);
        const auto tone = button->property("tone").value<QColor>();
        const qreal dpr = qreal(image.width()) / w->width();
        const auto icon = locate(button, button->property("glyph").toString(), "name");
        check(icon && icon->isVisible(), "missing glyph in " + name);
        const QPointF c = scene(icon).center() * dpr;
        const qreal size = button->property("iconSize").toDouble() * w->property("zoomFactor").toDouble() * dpr;
        const int r = qCeil(size * .54);
        int upper = 0, lower = 0;
        for (int dy = -r; dy <= r; ++dy) {
            for (int dx = -r; dx <= r; ++dx) {
                const auto pixel = image.pixelColor(qFloor(c.x()) + dx, qFloor(c.y()) + dy);
                const int distance = qAbs(pixel.red() - tone.red()) + qAbs(pixel.green() - tone.green()) +
                                     qAbs(pixel.blue() - tone.blue());
                if (distance > 120) continue;
                if (dy <= -size * .14) ++upper;
                if (dy >=  size * .14) ++lower;
            }
        }
        check(upper >= 2 && lower >= 2,
              QString("missing or clipped icon %1 @%2x (upper %3, lower %4, center %5,%6, size %7)")
                  .arg(name).arg(dpr).arg(upper).arg(lower).arg(c.x()).arg(c.y()).arg(size));
    }
    void submit(LocalCore &core, const QString &account, const QString &name, const QString &invite = {}) {
        size(1160, 840);
        if (!invite.isEmpty()) click("changeAuthMode");
        edit("loginName", account);
        edit("password", core.secret);
        edit("deviceName", name);
        if (!invite.isEmpty()) edit("registrationCode", invite);
        check(text("serverUrl") == core.origin, "refusing unexpected origin");
        click("submitAuth");
        await([&] { return desk.authenticated() || desk.pendingApproval() || !desk.errorText().isEmpty(); }, label + " login");
        check(desk.authenticated() || desk.pendingApproval(), label + " login " + desk.errorText());
        QTest::qWait(60);
    }
    void signout() {
        size(1160,840);
        click("openAccount");
        click("logOut");
        click("confirmAccept");
        await([&]{ return !desk.authenticated() && find("loginName"); }, "sign out");
        check(text("password").isEmpty(), "password after logout");
    }
    void choose(const QString &device) {
        click("deviceSwitcher");
        click("peer_" + device);
        await([&]{ return desk.selectedDeviceId() == device && !find("findDevice"); }, "choose device");
    }
    void style(int layout, int palette) {
        click("openAppearance");
        click("layout_" + QString::number(layout));
        click("palette_" + QString::number(palette));
        check(item("layout_" + QString::number(layout))->property("selected").toBool(), "layout not selected");
        check(item("palette_" + QString::number(palette))->property("selected").toBool(), "palette not selected");
        esc();
        check(!find("layout_0"), "appearance still open");
    }
    QVariantMap message(const QString &value) { return row(desk.messages(), "text", value); }
    QVariantMap transfer(const QString &id) { return row(desk.transfers(), "id", id); }
    void send(const QString &value) {
        edit("messageEditor", value);
        click("sendMessage");
        check(text("messageEditor").isEmpty(), "editor not cleared");
    }
    bool drop(const QList<QUrl> &files, const QString &zone = "fileDropArea") {
        focus();
        // QPA receives native pixels and owns the drag state, including cancellation.
        const auto center = point(zone) * w->devicePixelRatio();
        QMimeData data;
        data.setUrls(files);
        const auto enter = QWindowSystemInterface::handleDrag(w, &data, center, Qt::CopyAction, Qt::LeftButton, Qt::NoModifier);
        QTest::qWait(20);
        if (!enter.isAccepted()) {
            QWindowSystemInterface::handleDrag(w, nullptr, center, Qt::IgnoreAction, Qt::NoButton, Qt::NoModifier);
            return false;
        }
        const auto release = QWindowSystemInterface::handleDrop(w, &data, center, Qt::CopyAction, Qt::NoButton, Qt::NoModifier);
        QTest::qWait(25);
        return release.isAccepted();
    }
    QVariantList staged(int expected) {
        await([&] {
            return !desk.stagingAttachments() && desk.attachmentDrafts().size()==expected &&
                   (expected ? inView("draftAttachments") : !find("draftAttachments"));
        }, label + " staged attachment count " + QString::number(expected));
        nextFrame("attachment queue");
        check(!find("confirmAccept"),"chat staging opened a send confirmation");
        return desk.attachmentDrafts();
    }
    void removeStaged(const QString &id) {
        const auto count = desk.attachmentDrafts().size();
        const auto control = "removeAttachment_" + id;
        fits(control);
        click(control);
        staged(int(count)-1);
        check(row(desk.attachmentDrafts(),"id",id).isEmpty() && item("messageEditor")->hasActiveFocus(),
              "wrong draft removed or editor lost focus");
    }
    QString invite(bool member) {
        click("addFriend");
        click(member ? "createMemberCode" : "createFriendCode");
        await([&]{ return !desk.inviteCode().isEmpty() && find("createdCode"); }, "invite generated");
        const auto value = text("createdCode");
        check(value == desk.inviteCode(), "wrong invitation visible");
        esc();
        return value;
    }
};

void loginChoices(Client &client) {
    // Client always constructs Desk with a non-empty, disposable test root.
    // The Windows startup adapter is file-backed there. Never test a real Run key.
#ifdef Q_OS_WIN
    check(client.desk.loginOptionsAvailable() && client.find("loginOptions"), "missing Windows sign-in controls");
    auto state = [&](bool remember, bool automatic, bool startup) {
        check(client.item("rememberMe")->property("checked").toBool()==remember &&
              client.item("autoLogin")->property("checked").toBool()==automatic &&
              client.item("startOnBoot")->property("checked").toBool()==startup &&
              client.desk.rememberMe()==remember && client.desk.autoLogin()==automatic &&
              client.desk.startOnBoot()==startup, "Windows sign-in choices out of sync");
    };
    auto layout = [&]{
        const auto scroll = scene(client.item("loginScroll"));
        qreal edge = 0;
        for (auto option : {"rememberMe","autoLogin","startOnBoot","loginOptionsHelp"}) {
            client.fits(option);
            const auto box = scene(client.item(option));
            check(scroll.contains(box) && box.left()>=edge && box.height()>=29, "login option overlapped or clipped");
            edge = box.right();
        }
        client.fits("submitAuth");
        client.fits("changeAuthMode");
    };
    state(false,false,false);
    layout();
    client.click("autoLogin");
    state(true,true,false);
    client.click("startOnBoot");
    state(true,true,true);
    client.click("rememberMe");
    state(false,false,true);
    client.click("startOnBoot");
    state(false,false,false);
    client.click("loginOptionsHelp");
    check(client.item("loginOptionsHelp")->property("pinned").toBool(), "login help did not open");
    client.key(Qt::Key_Escape);
    check(!client.item("loginOptionsHelp")->property("pinned").toBool(), "login help did not close");
    client.size(360,480);
    layout();
    client.item("rememberMe")->forceActiveFocus(Qt::TabFocusReason);
    client.key(Qt::Key_Space);
    state(true,false,false);
    client.key(Qt::Key_Tab);
    check(client.item("autoLogin")->hasActiveFocus(), "automatic login keyboard focus");
    client.key(Qt::Key_Space);
    state(true,true,false);
    client.shot("login-options-360x480");
    client.size(360,294);
    client.item("startOnBoot")->forceActiveFocus(Qt::TabFocusReason);
    QTest::qWait(40);
    layout();
    const auto point = client.point("startOnBoot");
    auto touch = QTest::createTouchDevice();
    QTest::touchEvent(client.w,touch).press(0,point,client.w);
    QTest::touchEvent(client.w,touch).release(0,point,client.w);
    QTest::qWait(40);
    state(true,true,true);
    client.shot("login-options-360x294");
    client.click("startOnBoot");
    client.click("autoLogin");
    state(true,false,false);
    client.click("rememberMe");
    state(false,false,false);
    client.size(1160,800);
#else
    check(!client.find("loginOptions") && !client.find("rememberMe") &&
          !client.find("autoLogin") && !client.find("startOnBoot"), "Windows options on another platform");
#endif
}

void friendBadge(Client &client, const QString &owner, const QString &name, int unread) {
    const auto label = "friendName_" + owner;
    const auto count = "friendUnreadText_" + owner;
    const auto tag = "friendUnread_" + owner;
    check(client.text(label)==name, "friend header replaced alias or username with a device");
    if (auto summary = client.find("friendSummary_" + owner))
        check(!summary->property("text").toString().contains('@'), "friend handle repeated in a subtitle");
    check(bool(client.find(tag)) == (unread > 0), "friend badge visibility");
    if (!unread) return;
    check(client.text(count)==(unread > 99 ? QStringLiteral("99+") : QString::number(unread)), "friend unread sum");
    const auto dot = client.item(tag);
    const auto color = dot->property("color").value<QColor>();
    check(color.red() > 200 && color.green() < 90 && color.blue() < 100 &&
          client.item(count)->property("color").value<QColor>() == QColor(Qt::white), "friend badge colors");
    const auto badge = scene(dot), avatar = scene(client.item("friendAvatar_" + owner));
    check(badge.left() >= avatar.center().x() + 4 && badge.center().y() < avatar.center().y() &&
          !badge.intersects(scene(client.item("friendStatus_" + owner))) &&
          !badge.intersects(scene(client.item(label))), "friend unread obscures face, status or name");
    client.fits(tag);
    client.fits(count);
    client.fits(label);
}

void badgeLimits(Client &client) {
    // Project two independent unread counters into the production delegate.
    // No fake messages, writes to the client's model or extra server traffic.
    QQmlComponent rowComponent(&client.engine);
    rowComponent.setData(R"(
        import QtQuick
        import "theme"
        DestinationRow {
            property int laptop: 104
            property int phone: 7
            property var peers: [
                {id:"alpha",ownerId:"fixture",owner:"example",alias:"Windows 端更新",name:"Laptop",unread:laptop,online:true},
                {id:"beta",ownerId:"fixture",owner:"example",alias:"Windows 端更新",name:"Phone",unread:phone,online:false}
            ]
            destination: Theme.destinations([peers[1]],"fixture",peers)[1]
            compact: true
            tight: true
            width: 60; height: 59
        }
    )", QUrl("qrc:/qml/BadgeTest.qml"));
    QScopedPointer<QObject> panel(rowComponent.create());
    auto item = qobject_cast<QQuickItem *>(panel.data());
    check(item, "badge fixture: " + rowComponent.errorString());
    item->setParentItem(client.w->contentItem());
    item->setZ(100);
    for (const auto &size : {QSize(60,59), QSize(59,42), QSize(220,46), QSize(184,42)}) {
        item->setProperty("horizontal",size.height()==42);
        item->setProperty("compact",size.width()<100);
        item->setSize(size);
        QTest::qWait(22);
        friendBadge(client,"fixture","Windows 端更新",111);
    }
    item->setProperty("laptop",0);
    QTest::qWait(22);
    friendBadge(client,"fixture","Windows 端更新",7);
    item->setProperty("phone",0);
    QTest::qWait(22);
    friendBadge(client,"fixture","Windows 端更新",0);
}

void pair(LocalCore &core, Client &owner, Client &other, const QString &peerName = QStringLiteral("Studio")) {
    owner.submit(core, "qaowner", "Master", core.code);
    check(owner.desk.owner() && owner.find("workspace"), "initial owner");
    other.submit(core, "qaowner", peerName);
    check(other.desk.pendingApproval() && !other.desk.authenticated(), "approval is required");
    check(!other.find("messageEditor") && !other.find("loginOptions"), "pending approval showed private controls");
    owner.click("coreStatus");
    await([&]{ return owner.desk.pendingDevices().size() == 1; }, "pending peer");
    auto pending = owner.desk.pendingDevices().first().toMap();
    check(pending["fingerprint"].toString() == other.desk.fingerprint(), "device fingerprint mismatch");
    const auto request = "pending_" + pending["id"].toString();
    owner.tapToShow("openAccount",request);
    owner.tapToShow(request,"approveDevice");
    owner.tapToShow("approveDevice","confirmAccept");
    const auto *confirmation = owner.w->findChild<QObject *>("confirmation");
    check(confirmation && owner.inView("confirmCancel") &&
          confirmation->property("bodyText").toString().contains(other.desk.fingerprint()),
          "approval confirmation missing device fingerprint");
    owner.tap("confirmAccept");
    await([&]{return !owner.find("confirmAccept") && !owner.find("approveDevice");},
          "approval sheets closed",2500);
    owner.esc();
    await([&]{ return other.desk.authenticated() && owner.desk.devices().size() == 1 &&
                      other.desk.devices().size() == 1 && other.find("messageEditor") &&
                      owner.find("messageEditor"); }, "device approved and visible", 20000);
    check(owner.desk.selectedDeviceId() == other.desk.deviceId(), "unexpected approved peer");
}
} // namespace

#include "drive_checks.h"
#include "panel_checks.h"
#include "quota_checks.h"
#include "release_checks.h"
#include "offer_checks.h"
#include "image_checks.h"

class Interaction : public QObject {
    Q_OBJECT
private slots:
    void init() {
        operations.clear();
        qmlWarnings.clear();
        QSettings().clear();
    }
    void cleanup() {
        if (QTest::currentTestFailed()) qWarning().noquote() << operations.mid(qMax(0, operations.size() - 8)).join(" -> ");
        QVERIFY2(qmlWarnings.empty(), qPrintable(qmlWarnings.join('\n')));
    }
    void cloudAndLocal() {
        try { release::cloudAndLocal(); } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void deviceSafety() {
        try { release::deviceSafety(); } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void physicalScreens() {
        try { release::physicalScreens(); } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void attachmentQueue() {
        try { release::attachmentQueue(); } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void photoAttachments() {
        try { images::run(); } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void fileInvitations() {
#ifdef PADESK_HAS_RTC
        try { offers::run(); } catch (const std::exception &e) { QFAIL(e.what()); }
#else
        QSKIP("File invitation QA requires the production loopback RTC transport");
#endif
    }
    void login() {
        try {
            QTemporaryDir local(output + "/login-XXXXXX");
            check(local.isValid(), "temporary settings");
            Client a(local.path(), "qa-only", "http://127.0.0.1:1");
            loginChoices(a);
            a.click("submitAuth");
            check(a.item("loginName")->hasActiveFocus() && !a.text("authError").isEmpty(), "empty username not rejected");
            a.edit("loginName", "demo");
            a.key(Qt::Key_Return);
            check(a.item("password")->hasActiveFocus(), "Enter did not focus password");
            a.edit("password", "not-a-password");
            a.click("changeAuthMode");
            check(a.text("password").isEmpty(), "password retained on mode change");
            check(!a.find("loginOptions") && !a.find("rememberMe") && !a.find("autoLogin") &&
                  !a.find("startOnBoot") && a.find("registrationCode"), "Windows options visible on registration");
            a.shot("login-registration");
            a.edit("password", "short");
            a.click("submitAuth");
            check(a.item("password")->hasActiveFocus() && !a.text("authError").isEmpty(), "short password not rejected");
            a.click("changeAuthMode");
            check(a.text("password").isEmpty(), "registration password visible after cancel");
            a.size(360,294);
            a.shot("login-mini");
            a.size(1366,768);
            a.shot("login");
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }

    void responsive() {
        try {
            LocalCore core; core.start();
            Client a(core.dir.path(), "owner", core.origin), b(core.dir.path(), "paired", core.origin);
            pair(core, a, b);
            b.send("文档、照片或任意文件，都在这里传递。");
            await([&]{ return !a.desk.messages().isEmpty(); }, "receive test message");
            const auto draft = QStringLiteral("草稿 👩‍💻 • 行一\n行二保留");
            a.edit("messageEditor", draft);
            const QList<QSize> sizes = {{360,294},{425,360},{639,424},{640,425},{641,426},{670,500},{671,501},
                {779,503},{780,504},{889,580},{890,580},{891,580},{1007,660},{1008,660},{1009,660},
                {1279,719},{1280,720},{1281,721},{1366,768},{1920,1080}};
            for (int layout = 0; layout < 4; ++layout) {
                a.size(1160,800);
                for (int palette = 0; palette < 4; ++palette) {
                    a.style(layout, palette);
                    check(a.text("messageEditor") == draft, "appearance changed draft");
                    if (palette == layout) a.shot(QString("layout-%1").arg(layout));
                }
                a.style(layout, layout);
                for (const auto &s : sizes) {
                    a.size(s.width(),s.height());
                    for (const auto *widget : {"messageHistory","sendMessage","deviceDetails","openAccount",
                                               "deviceSwitcher","transferCenter","searchMessages","conversationFiles"})
                        a.fits(widget);
                    check(a.text("messageEditor") == draft, "resize lost draft");
                    if (s == QSize(360,294) || s == QSize(1008,660)) {
                        a.shot(QString("layout-%1-%2").arg(layout).arg(s.width()));
                        a.click("searchMessages");
                        a.fits("messageQuery");
                        check(a.item("messageQuery")->hasActiveFocus(), "search focus");
                        a.esc();
                        check(!a.find("messageQuery") && a.item("messageEditor")->hasActiveFocus(), "search did not restore editor focus");
                        a.click("deviceSwitcher");
                        a.fits("findDevice");
                        a.esc();
                    }
                }
            }
            a.size(1190,810);
            for (int i=0;i<6;++i) a.key(Qt::Key_Plus, Qt::ControlModifier);
            check(qAbs(a.w->property("zoomFactor").toDouble() - 1.5) < .01, "zoom did not stop at 150%");
            a.size(360,294);
            check(qAbs(a.w->property("zoomFactor").toDouble() - 1.) < .01, "small window zoom clamp");
            a.fits("sendMessage");
            a.size(1190,810);
            a.key(Qt::Key_0, Qt::ControlModifier);
            check(qAbs(a.w->property("zoomFactor").toDouble() - 1.) < .01, "Ctrl+0 reset");
            a.click("sendMessage");
            await([&]{ return !b.message(draft).isEmpty(); }, "draft survived every resize and theme");
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void offlineFolder() {
        try {
            LocalCore core; core.start();
            Client a(core.dir.path(), "owner", core.origin), b(core.dir.path(), "paired", core.origin);
            pair(core, a, b);
            const auto delivery = b.desk.deviceId();
            b.signout();
            const auto parcel = core.dir.filePath("照片 #1+原图");
            check(QDir().mkpath(parcel + "/空目录"), "empty folder fixture");
            const auto bytes = randomBytes(int(Files::chunkSize) * 8 + 17);
            writeFile(parcel + "/data.bin", bytes);
            writeFile(parcel + "/empty.txt", {});
            writeFile(parcel + "/说明.txt", QStringLiteral("保留文件名").toUtf8());
            const auto url = QUrl::fromLocalFile(parcel);
            check(!a.drop({QUrl("https://example.invalid/test")}) && !a.find("confirmAccept"), "external URL accepted");
            check(a.drop({url}), "local folder drop");
            const auto staged=a.staged(1).first().toMap();
            check(staged["type"]=="folder" && staged["fileName"]=="照片 #1+原图" &&
                  staged["size"].toLongLong()==bytes.size()+QStringLiteral("保留文件名").toUtf8().size(),
                  "folder draft wrong name, type or recursive size");
            a.removeStaged(staged["id"].toString());
            check(a.desk.transfers().isEmpty() && a.desk.reservedBytes()==0, "cancelled drop submitted");
            check(a.drop({url}), "folder drop failed");
            a.staged(1);
            check(a.desk.transfers().empty(), "folder upload before explicit send");
            a.click("sendMessage");
            a.staged(0);
            await([&]{ return !a.desk.transfers().isEmpty(); }, "queued archive");
            const auto task = a.desk.transfers().first().toMap();
            const auto id = task["id"].toString(), msg = task["messageId"].toString();
            check(task["deviceId"].toString() == delivery, "wrong target device");
            a.click("transferCenter");
            await([&]{ return a.transfer(id)["done"].toLongLong() > 0 && a.find("toggleTransfer_" + id); },
                  "archive progress and pause button");
            a.click("toggleTransfer_" + id);
            await([&]{ return a.transfer(id)["state"].toString() == "paused"; }, "pause from transfer panel");
            const auto progress = a.transfer(id)["done"].toLongLong();
            check(progress > 0 && progress < bytes.size(), "paused outside partially completed transfer");
            a.shot("paused-upload");
            a.click("toggleTransfer_" + id);
            await([&]{ return a.transfer(id)["state"].toString() == "hosted"; }, "offline storage commit", 30000);
            a.click("openLibrary");
            await([&]{ return !a.desk.library().isEmpty() && a.find("照片 #1+原图", "text"); }, "file library entry");
            a.shot("file-library");
            a.click("selectLoaded");
            drive::selectionGuard(a,1);
            a.click("selectLoaded");
            drive::scopeRestored(a);
            QSignalSpy cleanupRequests(&a.desk,&Desk::cleanupReady);
            a.click("quickCleanup");
            drive::preview(a,1);
            check(cleanupRequests.size()==1 && cleanupRequests.first().at(2).toString()=="chat",
                  "quick cleanup did not preview exactly the chat scope");
            drive::cancel(a);
            check(a.item("quickCleanup")->isEnabled() && a.item("cleanupOptions")->isEnabled() &&
                  a.transfer(id)["state"]=="hosted","cancelled quick cleanup changed chat archive");
            a.esc();
            a.signout();
            b.submit(core,"qaowner","Studio");
            check(b.desk.deviceId() == delivery, "profile identity changed");
            const auto download=(b.desk.transferOffers() ? "accept_" : "download_")+msg;
            await([&]{ return b.find(download); }, "download offered after login");
            check(b.transfer(id).isEmpty() && row(b.desk.messages(), "id", msg)["localPath"].toString().isEmpty(),
                  "offline file downloaded or reported a save prematurely");
            if (b.desk.transferOffers()) {
                check(row(b.desk.messages(),"id",msg)["offerStage"]=="cloud" && !b.find("decline_"+msg),
                      "offline folder did not automatically archive");
                b.shot("offer-offline-folder");
            }
            b.click(download);
            await([&]{ return b.transfer(id)["state"].toString() == "saved"; }, "file saved", 30000);
            const auto dest = b.transfer(id)["localPath"].toString();
            check(!dest.isEmpty() && QDir::cleanPath(dest).startsWith(core.dir.path() + "/paired/"), "outside isolated downloads");
            check(QFileInfo(dest + "/空目录").isDir(), "empty subfolder missing");
            check(readFile(dest + "/empty.txt").isEmpty(), "empty file missing");
            check(readFile(dest + "/说明.txt") == QStringLiteral("保留文件名").toUtf8(), "lost Unicode file");
            check(sha256(readFile(dest + "/data.bin")) == sha256(bytes), "file digest mismatch");
            check(!b.find(download) && !b.find("download_"+msg), "saved item still offers download");
            b.shot("received-folder");
            a.submit(core, "qaowner", "Master");
            await([&]{ return a.find("attachmentTitle_" + msg) && a.desk.usedBytes() >= bytes.size(); }, "archive survives login");
            a.click("attachmentTitle_" + msg, Qt::RightButton);
            a.click("deleteHosted");
            drive::preview(a,1,"archive-confirm");
            drive::cancel(a);
            check(a.transfer(id)["state"].toString() == "hosted", "cancelled delete removed server copy");
            a.click("attachmentTitle_" + msg, Qt::RightButton);
            a.click("deleteHosted");
            drive::preview(a,1);
            drive::commit(a);
            await([&]{ return a.transfer(id)["state"].toString() == "deleted" &&
                              a.desk.usedBytes() == a.desk.historyBytes() && a.desk.historyBytes() > 0; },
                  "explicit archive deletion releases quota");
            check(sha256(readFile(dest + "/data.bin")) == sha256(bytes), "archive delete touched local copy");
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void namesAndPrivacy() {
        try {
            LocalCore core; core.start();
            Client a(core.dir.path(), "owner", core.origin), b(core.dir.path(), "paired", core.origin);
            pair(core, a, b);
            Client c(core.dir.path(), "friend", core.origin);
            c.submit(core, "qa_friend", "Studio", a.invite(true));
            check(!c.desk.owner() && c.desk.devices().empty(), "new member inherited private devices");
            c.click("openAccount");
            check(!c.find("openSshSheet"), "non-owner SSH control");
            c.esc();
            const auto code = a.invite(false);
            c.click("addFriend");
            check(!c.find("createMemberCode"), "non-owner can create member invitation");
            c.edit("friendCode", code);
            c.click("acceptInvite");
            c.click("confirmAccept");
            await([&]{ return a.desk.devices().size() == 2 && b.desk.devices().size() == 2 &&
                              c.desk.devices().size() == 2; }, "friend accounts paired", 18000);
            const auto local = b.desk.deviceId(), peer = c.desk.deviceId();
            const auto selfTag = "#" + local.right(6), friendTag = "#" + peer.right(6);
            check(b.desk.deviceName() == c.desk.deviceName() && local != peer,
                  "test must use different devices with the same name");
            c.choose(a.desk.deviceId());
            a.choose(local);
            check(a.text("currentPeerName").contains(selfTag) && a.text("currentPeerStatus").contains("@qaowner"),
                  "same-name header lacks the device suffix and owner");
            a.edit("messageEditor", "我的设备草稿");
            a.choose(peer);
            check(a.text("messageEditor").isEmpty(), "own draft leaked to friend's conversation");
            a.edit("messageEditor", "好友设备草稿");
            a.choose(local);
            check(a.text("messageEditor") == "我的设备草稿", "own draft lost");
            a.click("sendMessage");
            await([&]{ return !b.message("我的设备草稿").isEmpty(); }, "own-device delivery");
            check(c.desk.messages().empty(), "message leaked to same-name device");
            const auto source = core.dir.filePath("note.txt");
            writeFile(source, "local only");
            check(a.drop({QUrl::fromLocalFile(source)}), "drop to own device");
            const auto staged=a.staged(1).first().toMap();
            check(a.text("currentPeerName").contains(selfTag) && a.text("currentPeerStatus").contains("@qaowner") &&
                  a.find("note.txt","text") && a.desk.transfers().empty(),"draft missing device identity or sent early");
            a.shot("drop-identity");
            a.choose(peer);
            a.staged(0);
            check(a.desk.transfers().empty() && !a.find("note.txt","text"), "drop leaked after peer change");
            check(a.text("messageEditor") == "好友设备草稿", "friend draft lost");
            a.click("messageEditor");
            a.key(Qt::Key_Return);
            await([&]{ return !c.message("好友设备草稿").isEmpty(); }, "friend delivery");
            check(c.desk.transfers().empty() && a.desk.transfers().empty(),"draft sent to the wrong peer");
            check(b.message("好友设备草稿").isEmpty(), "friend thread leaked into own-device conversation");
            const auto remote=a.message("好友设备草稿");
            b.choose(peer);
            await([&]{return b.message("好友设备草稿")["archived"].toBool();},"same account on another device sees sent history");
            const auto copy=b.message("好友设备草稿");
            check(copy["id"]==remote["id"] && copy["seq"]==remote["seq"] && copy["peer"]==peer &&
                  copy["mine"].toBool() && !copy["id"].toString().isEmpty() &&
                  b.message("我的设备草稿").isEmpty() && b.desk.attachmentDrafts().empty() &&
                  b.text("messageEditor").isEmpty(),"projected copy lost its identity or copied a local draft");
            c.send("已看到工作资料，今晚核对。");
            b.click("messageEditor");
            await([&]{
                const auto original=a.message("已看到工作资料，今晚核对。");
                const auto other=b.message("已看到工作资料，今晚核对。");
                return !other.isEmpty() && other["id"]==original["id"] && !other["mine"].toBool() &&
                    other["read"].toBool() && original["read"].toBool() && c.message("已看到工作资料，今晚核对。")["read"].toBool();
            },"read receipt from second own device reached both accounts",18000);
            b.shot("friend-shared-history");
            a.choose(local);
            check(a.staged(1).first().toMap()==staged, "same-name device switch lost the staged draft");
            a.removeStaged(staged["id"].toString());
            const auto id = a.message("我的设备草稿")["id"].toString();
            a.click("textMenu_" + id);
            a.click("forwardMessage");
            a.click("peer_" + peer);
            auto confirm = a.w->findChild<QObject *>("confirmation");
            check(confirm && confirm->property("bodyText").toString().contains("@qa_friend · " + friendTag),
                  "forward confirmation missing identity");
            a.click("confirmAccept");
            await([&]{ return !c.message("我的设备草稿").isEmpty(); }, "explicit forwarding");
            check(a.desk.selectedDeviceId() == local && a.desk.transfers().empty(), "forward changed conversation or started transfer");
            a.click("deviceDetails");
            QSignalSpy pinNotices(&a.desk,&Desk::notice);
            check(pinNotices.isValid(),"pin notification observer");
            a.click("togglePin");
            await([&]{ return a.desk.selectedDevice()["pinned"].toBool(); }, "pin own device");
            check(pinNotices.isEmpty() && !a.find("deskNotice"), "pin emitted an obstructing success notice");
            QElapsedTimer fromPin;
            fromPin.start();
            a.size(360,294);
            a.click("deviceSwitcher");
            a.fits("peer_"+local);
            a.fits("peer_"+peer);
            check(!a.find("deskNotice"), "pin notice covered chooser");
            a.shot("narrow-just-pinned");
            panels::press(a,"添加好友或邀请成员");
            check(a.inView("friendCode") && fromPin.elapsed()<1000,"invitation not immediately usable after pin");
            check(pinNotices.isEmpty() && !a.find("deskNotice"), "delayed pin toast covered invitation");
            a.esc();
            a.size(1160,800);
            a.click("deviceSwitcher");
            a.edit("findDevice", "Studio");
            a.key(Qt::Key_Return);
            check(a.find("findDevice") && a.desk.selectedDeviceId() == local, "ambiguous name selected by Enter");
            check(a.text("peerSubtitle_" + local).contains("@qaowner · " + selfTag), "own peer identity missing");
            check(a.text("peerSubtitle_" + peer).contains("@qa_friend · " + friendTag), "friend identity missing");
            a.shot("lookalikes");
            a.edit("findDevice", friendTag);
            a.key(Qt::Key_Return);
            check(!a.find("findDevice") && a.desk.selectedDeviceId() == peer, "device suffix search");
            a.size(360,294);
            a.click("deviceSwitcher");
            a.fits("peer_" + local);
            a.fits("peer_" + peer);
            panels::button(a,"添加好友或邀请成员");
            a.shot("narrow-two-peers");
            a.esc();
            a.size(1160,800);
            const auto contact = "friend_" + c.desk.accountId();
            const QString alias("朋友的工作设备");
            a.choose(local);
            a.click(contact);
            await([&]{ return a.desk.selectedDeviceId()==peer && a.find("peer_"+peer); }, "single friend opens inline");
            check(a.text("friendName_"+c.desk.accountId())=="qa_friend", "single friend must show the username");
            check(!a.find("editFriendAlias") && !a.find("findDevice"), "friend opened a picker");
            a.shot("friend-inline-single");
            a.click(contact,Qt::RightButton);
            a.click("editFriendAlias");
            a.edit("friendAlias",alias);
            a.click("saveFriendAlias");
            await([&]{ return row(a.desk.devices(),"id",peer)["alias"]==alias; }, "friend rename");
            await([&]{ return a.text("friendName_"+c.desk.accountId())==alias; }, "friend heading uses private alias");
            a.shot("friend-renamed");
            a.click("peer_" + peer);
            check(a.text("currentPeerName").contains(alias) && !c.text("currentPeerName").contains(alias),
                  "alias missing or disclosed to friend");
            a.click(contact,Qt::RightButton);
            a.click("deleteFriend");
            a.click("confirmCancel");
            check(a.find("deleteFriend") && a.desk.devices().size() == 2,"cancel removed binding");
            a.click("deleteFriend");
            a.click("confirmAccept");
            await([&]{ return a.desk.devices().size()==1 && !a.find(contact) && !a.find("deleteFriend"); }, "friend removed");
            check(a.desk.devices().first().toMap()["id"] == local, "removed wrong device");
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void inlineFriends() {
        try {
            LocalCore core; core.start();
            Client a(core.dir.path(), "owner", core.origin), b(core.dir.path(), "own-peer", core.origin);
            pair(core, a, b);
            Client c(core.dir.path(), "friend-primary", core.origin), d(core.dir.path(), "friend-phone", core.origin);
            c.submit(core, "qa_friend", "好友笔记本", a.invite(true));
            d.submit(core, "qa_friend", "好友手机");
            c.click("coreStatus");
            await([&]{ return c.desk.pendingDevices().size()==1; }, "friend pending");
            c.desk.approveDevice(d.desk.deviceId());
            await([&]{ return d.desk.authenticated() && c.desk.devices().size()==1 && d.desk.devices().size()==1; },
                  "friend's second device approved", 20000);
            const auto owner = c.desk.accountId(), contact = "friend_" + owner;
            const auto first = c.desk.deviceId(), second = d.desk.deviceId(), local = b.desk.deviceId();
            auto connect = [&](Client &friendDevice) {
                const auto code = a.invite(false);
                friendDevice.click("addFriend");
                friendDevice.edit("friendCode",code);
                friendDevice.click("acceptInvite");
                friendDevice.click("confirmAccept");
                await([&]{ return !row(a.desk.devices(),"id",friendDevice.desk.deviceId()).isEmpty()
                    && !row(friendDevice.desk.devices(),"id",a.desk.deviceId()).isEmpty(); }, "friend connected", 18000);
                friendDevice.choose(a.desk.deviceId());
            };
            connect(c);
            await([&]{ return !row(a.desk.devices(),"id",second).isEmpty()
                && !row(d.desk.devices(),"id",a.desk.deviceId()).isEmpty(); }, "friend's other device", 18000);
            d.choose(a.desk.deviceId());
            const QVariantList choices{local, second, first};
            check(a.desk.friendDestination(owner,{local}).isEmpty(), "accepted a device from the wrong account");
            check(a.desk.selectedDeviceId()==local && !a.find("peer_"+first), "pairing changed the active chat");
            d.signout();
            a.click("coreStatus");
            await([&]{ return !row(a.desk.devices(),"id",second)["online"].toBool(); }, "phone offline");
            check(a.desk.friendDestination(owner,choices)==first, "first visit did not prefer an online device");

            d.submit(core, "qa_friend", "好友手机");
            await([&]{ return d.desk.selectedDeviceId()==a.desk.deviceId() && d.find("messageEditor"); }, "resume paired device");
            d.send("上次聊天在手机");
            await([&]{ return row(a.desk.devices(),"id",second)["unread"].toInt()>0
                              && a.find("friendUnread_"+owner); }, "unread count on collapsed friend");
            friendBadge(a,owner,"qa_friend",1);
            d.signout();
            a.click("coreStatus");
            await([&]{ return !row(a.desk.devices(),"id",second)["online"].toBool(); }, "recent phone offline");
            a.click(contact);
            await([&]{ return a.desk.selectedDeviceId()==second && a.find("peer_"+first) && a.find("peer_"+second); },
                  "first opening did not prefer latest conversation");
            check(!a.find("editFriendAlias") && !a.find("findDevice"), "normal click opened a modal");
            a.click("peer_"+first);
            check(a.desk.selectedDeviceId()==first && a.desk.friendDestination(owner,choices)==first,
                  "explicit choice was not remembered");
            a.edit("messageEditor","只给笔记本的草稿");
            a.click("peer_"+local);
            check(!a.find("peer_"+first), "switching to own device did not close the group");
            a.click(contact);
            check(a.desk.selectedDeviceId()==first && a.text("messageEditor")=="只给笔记本的草稿",
                  "reopening a friend lost selection or draft");
            a.click("peer_"+second);
            c.send("笔记本发来的新消息");
            await([&]{ return a.find("peerUnread_"+first) && a.find("friendUnread_"+owner); }, "nested unread badge");
            check(a.desk.selectedDeviceId()==second && a.item("peer_"+second)->property("selected").toBool(),
                  "incoming message stole selection");
            for (int layout=0; layout<4; ++layout) {
                a.style(layout,layout);
                a.fits(contact);
                a.fits("peer_"+second);
                auto totals = [&]{
                    int unread = 0;
                    for (const auto &id : {first,second}) {
                        const auto device = row(a.desk.devices(),"id",id);
                        const auto count = device["unread"].toInt();
                        unread += count;
                        if (a.find("peer_"+id) && count > 0)
                            check(a.text("peerUnreadText_"+id)==QString::number(count), "individual device unread");
                    }
                    check(unread > 0, "reading the phone also cleared the laptop");
                    friendBadge(a,owner,"qa_friend",unread);
                };
                totals();
                a.shot(QString("inline-friends-%1").arg(layout));
                if (layout==1) {
                    a.edit("filterDevices","好友手机");
                    await([&]{ return !a.find("peer_"+first) && a.find("peer_"+second); }, "filter nested peers");
                    totals();
                    a.edit("filterDevices","");
                    await([&]{ return a.find("peer_"+first); }, "clear friend filter");
                    a.click("manageFriend_"+owner);
                    check(a.find("editFriendAlias") && a.desk.selectedDeviceId()==second, "manage switched the chat");
                    a.esc();
                }
                a.click(contact);
                check(!a.find("peer_"+first) && a.desk.selectedDeviceId()==second,"collapse changed conversation");
                totals();
                a.click(contact);
                check(a.desk.selectedDeviceId()==second && a.find("peer_"+first), "saved offline device not restored");
                const auto narrow = layout==2 ? QSize(671,360) : layout==3 ? QSize(360,480) : QSize(641,294);
                a.size(narrow.width(),narrow.height());
                await([&]{ return a.inView("peer_"+second); }, "selected friend after resize layout "+QString::number(layout), 2500);
                if (layout!=2) totals(); // The horizontal strip can intentionally scroll the parent out of view.
                a.shot(QString("inline-friends-narrow-%1").arg(layout));
                a.size(1160,840);
            }
            a.style(0,0);
            a.click("peer_"+local);
            a.signout();
            a.submit(core,"qaowner","Master");
            await([&]{ return a.desk.selectedDeviceId()==local && a.find(contact); }, "owner signed back in");
            a.item(contact)->forceActiveFocus(Qt::TabFocusReason);
            a.key(Qt::Key_Right);
            check(a.desk.selectedDeviceId()==second && a.find("peer_"+first), "encrypted selection lost after sign-in");
            a.key(Qt::Key_Left);
            check(!a.find("peer_"+first),"keyboard did not collapse group");
            const auto point = a.point(contact);
            auto touch = QTest::createTouchDevice();
            QTest::touchEvent(a.w,touch).press(0,point,a.w);
            QTest::qWait(QApplication::styleHints()->mousePressAndHoldInterval()+150);
            QTest::touchEvent(a.w,touch).release(0,point,a.w);
            await([&]{ return a.find("editFriendAlias"); }, "touch hold opens friend management");
            a.esc();
            check(!a.find("peer_"+first), "long press also activated the account");
            QTest::touchEvent(a.w,touch).press(0,point,a.w);
            QTest::touchEvent(a.w,touch).release(0,point,a.w);
            await([&]{ return a.find("peer_"+first) && a.desk.selectedDeviceId()==second; }, "touch opens inline");
            check(!a.find("editFriendAlias"),"touch tap opened management");
            for (const auto &id : {first,second}) {
                const auto devicePoint = a.point("peer_"+id);
                QTest::touchEvent(a.w,touch).press(0,devicePoint,a.w);
                QTest::touchEvent(a.w,touch).release(0,devicePoint,a.w);
                await([&]{ return a.desk.selectedDeviceId()==id; }, "touch chooses an individual device");
                check(!a.find("removeDevice") && !a.find("editFriendAlias"), "touch tap also triggered a context menu");
            }
            a.click("deviceDetails");
            a.click("removeDevice");
            a.click("confirmAccept");
            await([&]{ return a.desk.selectedDeviceId()==first && a.desk.devices().size()==2 && !a.find("peer_"+second); },
                  "removed device did not fall back within the same friend");
            check(a.desk.friendDestination(owner,{local,second}).isEmpty(), "stale target selected");
            a.size(360,294);
            a.click("deviceSwitcher");
            a.fits("peer_"+first);
            a.click("peer_"+first);
            check(a.desk.selectedDeviceId()==first,"narrow explicit selection failed");
            badgeLimits(a);
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void accountFriendSync() {
        try {
            LocalCore core; core.start();
            Client a(core.dir.path(), "owner", core.origin), b(core.dir.path(), "previous", core.origin);
            pair(core, a, b);
            Client c(core.dir.path(), "friend", core.origin), d(core.dir.path(), "new-device", core.origin);
            c.submit(core, "qa_friend", "好友电脑", a.invite(true));
            const auto owner = c.desk.accountId(), account = "friend_"+owner;
            const auto first = c.desk.deviceId(), master = a.desk.deviceId(), local = b.desk.deviceId();
            auto peer = [](Client &client, const QString &id) { return row(client.desk.devices(),"id",id); };
            auto confirmation = [](Client &client) {
                const auto dialog = client.w->findChild<QObject *>("confirmation");
                check(dialog && client.find("confirmAccept"), "confirmation missing");
                return dialog->property("bodyText").toString();
            };
            auto connect = [&](Client &other) {
                const auto code = a.invite(false);
                other.click("addFriend");
                other.edit("friendCode",code);
                other.click("acceptInvite");
                const auto message = confirmation(other);
                check(message.contains("批准") && message.contains("不开放远控"), "friend consent scope");
                other.click("confirmAccept");
                await([&]{ return !peer(a,other.desk.deviceId()).isEmpty() &&
                      !peer(b,other.desk.deviceId()).isEmpty() && !peer(other,master).isEmpty() &&
                      !peer(other,local).isEmpty(); }, "account relationship on existing devices", 18000);
            };
            connect(c);
            check(a.desk.accountFriends() && b.desk.accountFriends() && c.desk.accountFriends(), "account mode");
            check(peer(a,first)["accountFriend"].toBool() && peer(b,first)["accountFriend"].toBool() &&
                  !peer(a,local)["accountFriend"].toBool(), "own/foreign classification");
            a.desk.setDirectAllowed(first,true);
            c.desk.setDirectAllowed(master,true);
            await([&]{ return peer(a,first)["directAllowed"].toBool() && peer(c,master)["directAllowed"].toBool(); },
                  "pair-specific direct consent", 14000);
            check(!peer(b,first)["directAllowed"].toBool() && !peer(b,first)["directRequested"].toBool(),
                  "another device inherited direct consent");
            a.desk.renameContact(owner, "朋友");
            await([&]{ return peer(b,first)["alias"]=="朋友" && !a.desk.busy(); }, "alias synchronized");
            a.desk.pinDevice(first,true);
            await([&]{ return peer(b,first)["pinned"].toBool() && !a.desk.busy(); }, "pin synchronized");
            check(peer(c,master)["alias"].toString().isEmpty() && !peer(c,master)["pinned"].toBool(),
                  "private alias/pin disclosed");
            d.submit(core, "qa_friend", "好友新手机");
            const auto second = d.desk.deviceId();
            await([&]{ return c.desk.pendingDevices().size()==1; }, "new device awaiting approval", 18000);
            check(d.desk.pendingApproval() && !d.desk.authenticated() && d.desk.devices().isEmpty() &&
                  !d.find("messageEditor") && peer(a,second).isEmpty() && peer(b,second).isEmpty(),
                  "pending approval exposed contacts");
            c.desk.approveDevice(second);
            await([&]{ return d.desk.authenticated() && a.desk.devices().size()==3 && b.desk.devices().size()==3 &&
                  c.desk.devices().size()==3 && d.desk.devices().size()==3; }, "new approved device inherits contacts", 20000);
            check(peer(d,master)["accountFriend"].toBool() && peer(d,local)["accountFriend"].toBool() &&
                  peer(a,second)["alias"]=="朋友" && !peer(a,second)["directAllowed"].toBool() &&
                  !peer(d,master)["directRequested"].toBool(), "new device inherited incorrect permissions");

            const QVariantList targets{first,second};
            auto remoteLast = [&](Client &client, const QString &id) {
                return peer(client,id)["friendLast"].toBool() && client.desk.friendDestination(owner,targets)==id;
            };
            b.choose(first);
            b.edit("messageEditor","仅在本机的草稿");
            await([&]{ return remoteLast(a,first); }, "peer saved first device");
            check(a.desk.selectedDeviceId()==local, "remote change took over local chat");
            // No event-loop turn between choices. Only the newest pending choice should win.
            for (const auto &id : {first,second,first,second}) {
                a.desk.selectDevice(id);
                check(a.desk.friendDestination(owner,targets)==id,"stale cloud result beat local choice");
            }
            await([&]{ return remoteLast(b,second) && remoteLast(a,second); }, "queued write converged", 18000);
            check(b.desk.selectedDeviceId()==first && b.text("messageEditor")=="仅在本机的草稿",
                  "cloud preference changed current chat or draft");
            check(!peer(c,master)["friendLast"].toBool() && !peer(c,local)["friendLast"].toBool(),
                  "last selection leaked across accounts");
            b.choose(master);
            b.click(account);
            check(b.desk.selectedDeviceId()==second && b.text("messageEditor").isEmpty() &&
                  !b.find("editFriendAlias"), "reopening ignored cloud choice or copied the draft");
            b.style(1,1);
            b.shot("friend-account-sync");
            b.click("peer_"+first);
            check(b.text("messageEditor")=="仅在本机的草稿", "saved draft lost");
            await([&]{ return remoteLast(a,first); }, "other device's selection propagated");
            check(a.desk.selectedDeviceId()==second, "active conversation interrupted");

            // Stop only this test's disposable loopback process. A failed save
            // must win over the old cloud choice until a new inventory succeeds.
            core.process.kill();
            check(core.process.waitForFinished(5000), "stop isolated account service");
            QSignalSpy notices(&a.desk, &Desk::notice);
            auto failures = [&] {
                return std::count_if(notices.cbegin(), notices.cend(), [](const auto &args) {
                    return args.first().toString().contains("未能同步");
                });
            };
            a.desk.selectDevice(second);
            await([&]{ return failures()>=1; }, "offline manual choice failed to settle");
            check(peer(a,first)["friendLast"].toBool() && a.desk.friendDestination(owner,targets)==second,
                  "old cloud choice replaced offline selection");
            a.desk.selectDevice(local);
            a.click(account);
            await([&]{ return failures()>=2; }, "reopened friend offline");
            check(a.desk.selectedDeviceId()==second && a.desk.friendDestination(owner,targets)==second,
                  "offline click ignored local choice");
            core.process.start(qEnvironmentVariable("PADESK_TEST_CORE"),QStringList{});
            check(core.process.waitForStarted(5000), "restart isolated account service");
            await([&]{
                QTcpSocket probe;
                probe.connectToHost(QHostAddress::LocalHost,QUrl(core.origin).port());
                return probe.waitForConnected(120);
            }, "account service online");
            a.desk.refresh();
            await([&]{ return a.desk.online() && remoteLast(a,first); }, "fresh inventory restored cloud preference");
            check(a.desk.selectedDeviceId()==second, "reconnect stole active chat");
            for (auto client : {&a,&b,&c,&d}) client->desk.clearError();
            a.click("deviceDetails");
            a.click("removeDevice");
            check(confirmation(a).contains("本账号的全部设备") && confirmation(a).contains("新的好友码"),
                  "missing account unlink warning");
            a.shot("friend-account-unlink");
            a.click("confirmAccept");
            await([&]{ return peer(a,second).isEmpty() && peer(b,second).isEmpty() &&
                   peer(d,master).isEmpty() && peer(d,local).isEmpty() && !a.desk.busy(); },
                  "unlink did not reach all account devices", 18000);
            check(peer(a,first)["directAllowed"].toBool() && !peer(b,first).isEmpty() &&
                  peer(d,first)["mine"].toBool(), "unlink disturbed unrelated devices");
            connect(d);
            check(!peer(a,second)["directAllowed"].toBool() && !peer(b,second)["directRequested"].toBool(),
                  "reconnect granted direct consent");
            b.desk.pinDevice(first,false);
            await([&]{ return !peer(a,first)["pinned"].toBool() && !b.desk.busy(); }, "unpin synchronized");
            b.desk.removeFriend(owner);
            await([&]{ return a.desk.devices().size()==1 && b.desk.devices().size()==1 &&
                  c.desk.devices().size()==1 && d.desk.devices().size()==1; }, "account-wide delete", 18000);
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void retractedReply() {
        try {
            LocalCore core; core.start();
            Client a(core.dir.path(), "owner", core.origin), b(core.dir.path(), "paired", core.origin);
            pair(core, a, b);
            a.edit("messageEditor", "第一行");
            a.key(Qt::Key_Return, Qt::ShiftModifier);
            a.commit("第二行");
            const auto original = QStringLiteral("第一行\n第二行");
            check(a.text("messageEditor") == original && a.desk.messages().isEmpty(), "Shift+Enter submitted a message");
            a.key(Qt::Key_Return);
            await([&]{ return !b.message(original).isEmpty(); }, "multiline input");
            const auto id = b.message(original)["id"].toString();
            b.click("textMenu_" + id);
            b.click("quoteMessage");
            const auto reply = QStringLiteral("该草稿不应因引用失效而丢失");
            b.edit("messageEditor", reply);
            a.click("textMenu_" + id);
            a.click("retractMessage");
            a.click("confirmCancel");
            check(!a.message(original).isEmpty(), "cancelled recall took effect");
            a.click("textMenu_" + id);
            a.click("retractMessage");
            a.click("confirmAccept");
            await([&]{ return row(b.desk.messages(),"id",id)["retracted"].toBool(); }, "recipient saw recall");
            b.click("sendMessage");
            check(!b.desk.errorText().isEmpty() && b.text("messageEditor") == reply &&
                  b.item("messageEditor")->hasActiveFocus() && b.message(reply).isEmpty(),
                  "unavailable quotation lost draft or sent without approval");
            b.esc();
            b.key(Qt::Key_Return);
            await([&]{ return !a.message(reply).isEmpty(); }, "explicit retry without quote");
            check(a.message(reply)["replyTo"].toString().isEmpty(), "retry kept stale quote");
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void localFeedback() {
        try {
            LocalCore core; core.start();
            Client a(core.dir.path(), "owner", core.origin), b(core.dir.path(), "paired", core.origin);
            pair(core, a, b);
            a.focus();
            a.size(1160, 800);
            QSignalSpy frames(a.w, &QQuickWindow::frameSwapped);
            QList<qint64> samples;
            for (int i = 0; i < 106; ++i) {
                const auto p = a.point("searchMessages");
                frames.clear();
                QElapsedTimer timer;
                timer.start();
                QTest::mouseClick(a.w, Qt::LeftButton, Qt::NoModifier, p);
                check(!frames.empty() || frames.wait(1000), "no rendered frame after search toggle");
                const auto us = timer.nsecsElapsed() / 1000;
                check(bool(a.find("messageQuery")) == (i % 2 == 0), "toggle ignored");
                if (i >= 6) samples << us;
            }
            std::sort(samples.begin(), samples.end());
            qInfo("Software/offscreen search toggle -> frame queued, n=100, P50 %.2f ms, P95 %.2f ms, max %.2f ms",
                samples[49]/1000., samples[94]/1000., samples.last()/1000.);
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void driveViewport() {
        try {
            LocalCore core; core.start(drive::sampleSize * 8);
            Client a(core.dir.path(), "owner", core.origin);
            a.submit(core,"qaowner","Work",core.code);
            check(a.desk.library().empty(), "drive loaded before opening");
            drive::open(a);
            drive::allSpaceForFiles(a);
            const auto urls = drive::makeFiles(core, 0, 8);
            check(!a.drop({QUrl("https://example.invalid/")}, "driveDropArea"), "drive accepted non-file");
            check(a.drop(urls, "driveDropArea"), "drive drop to cancel");
            a.click("confirmCancel");
            check(a.desk.transfers().empty(), "cancelled upload started");
            drive::submit(a, urls.mid(0,7));
            drive::hosted(a,7);
            for (const QSize s : {QSize(360,480), QSize(360,294), QSize(375,450), QSize(475,388), QSize(499,389),
                                  QSize(639,420), QSize(649,543), QSize(705,544), QSize(1008,660), QSize(1366,768)}) {
                a.size(s.width(),s.height());
                drive::visibleRows(a, QString("normal-%1x%2").arg(s.width()).arg(s.height()));
                if (s.width()==360) drive::decimalBalance(a,"57.3 KB","8.2 KB");
            }
            drive::close(a);
            a.size(540,441);
            for (int step = 0; step < 5; ++step) a.key(Qt::Key_Plus, Qt::ControlModifier);
            check(qAbs(a.w->property("zoomFactor").toDouble() - 1.5) < .01, "drive zoom to 150%");
            drive::open(a);
            drive::hosted(a,7);
            drive::visibleRows(a, "zoom-150");
            drive::close(a);
            a.key(Qt::Key_0, Qt::ControlModifier);
            a.key(Qt::Key_Minus, Qt::ControlModifier);
            check(qAbs(a.w->property("zoomFactor").toDouble() - .9) < .01, "drive zoom to 90%");
            drive::open(a);
            drive::hosted(a,7);
            drive::visibleRows(a, "zoom-90");
            drive::close(a);
            a.key(Qt::Key_0, Qt::ControlModifier);
            drive::open(a);
            drive::hosted(a,7);
            a.size(360,294);
            auto firstFile = drive::visibleRows(a,"single-360x294").first();
            a.click("driveDelete_"+firstFile);
            drive::preview(a,1,"drive-long-name-confirm-360x294");
            drive::cancel(a);
            check(!row(a.desk.library(),"id",firstFile).isEmpty(),"cancelled remove mutated drive");
            a.size(360,480);
            auto bar = a.item("driveScrollBar");
            const auto track = scene(bar);
            const auto grip = QPointF(track.center().x(), track.top()+track.height()*.15).toPoint();
            const auto pull = grip + QPoint(0,37);
            QTest::mouseMove(a.w,grip);
            QTest::mousePress(a.w,Qt::LeftButton,Qt::NoModifier,grip);
            QTest::mouseMove(a.w,pull,20);
            QTest::mouseRelease(a.w,Qt::LeftButton,Qt::NoModifier,pull);
            QTest::qWait(65);
            check(a.item("driveList")->property("contentY").toDouble() > 0, "scrollbar drag failed");
            drive::visibleRows(a,"scrollbar-release");
            for (int i = 0; i < 8 && !a.item("driveList")->property("atYEnd").toBool(); ++i) {
                a.wheel("driveList", -1);
                drive::visibleRows(a, "scroll-" + QString::number(i));
            }
            const auto finalId = a.desk.library().last().toMap()["id"].toString();
            check(drive::visibleRows(a,"last-360x480").last() == finalId, "last row unreachable");
            a.size(500,544);
            drive::visibleRows(a,"resized-after-scroll");
            a.size(360,480);
            for (int i = 0; i < 8 && !a.item("driveList")->property("atYEnd").toBool(); ++i)
                a.wheel("driveList", -1);
            a.click("driveRow_" + finalId);
            check(drive::visibleRows(a,"marked-360x480",true).contains(finalId), "marking hid selected row");
            a.size(360,294);
            check(drive::visibleRows(a,"marked-360x294",true).contains(finalId), "resize hid selected row");
            drive::selectionGuard(a,1);
            a.click("selectLoaded");
            drive::visibleRows(a,"all-360x294",true);
            drive::selectionGuard(a,7);
            a.click("deleteSelectedCloud");
            drive::preview(a,7,"drive-multi-confirm-360x294");
            auto *review=a.w->findChild<QObject *>("cleanupConfirmation");
            check(review && review->property("bodyText").toString().contains("57.3 KB（57,344 字节）"),
                  "selected cleanup must show exact byte count");
            drive::cancel(a);
            check(a.desk.library().size() == 7 && a.item("selectLoaded")->property("selected").toBool(),
                  "cancelled cleanup changed selection or library");
            drive::selectionGuard(a,7);
            a.click("selectLoaded");
            check(!a.find("deleteSelectedCloud") && a.find("findLibraryFile"), "clear selection left tools hidden");
            drive::scopeRestored(a);
            drive::submit(a, urls.mid(7));
            drive::hosted(a,8);
            check(a.desk.availableBytes() == 0 && a.desk.quotaExceeded() && !a.item("uploadDrive")->isEnabled() &&
                !a.item("uploadDriveFolder")->isEnabled() && a.find("quotaNotice"), "full drive still accepts upload");
            drive::visibleRows(a, "full-360x294");
            check(a.desk.usedBytes()==65536 && a.desk.usedText()=="65.5 KB" &&
                  a.find("已用 65.5 KB / 65.5 KB","text"),"full drive shows inconsistent units");
            a.size(360,480);
            const auto toRemove = drive::visibleRows(a,"full-360x480");
            check(toRemove.size() >= 2,"expected at least two rows");
            a.click("driveRow_" + toRemove[0]);
            a.click("driveRow_" + toRemove[1]);
            a.size(360,294);
            a.click("deleteSelectedCloud");
            drive::preview(a,2);
            drive::commit(a);
            drive::hosted(a,6);
            for (int i = 0; i < toRemove.size(); ++i)
                check(row(a.desk.library(),"id",toRemove[i]).isEmpty() == (i < 2), "wrong selected drive removal");
            check(a.desk.availableBytes() == 2 * drive::sampleSize && a.item("uploadDrive")->isEnabled(),
                  "cleanup did not release quota");
            for (const auto &url : urls) check(QFileInfo(url.toLocalFile()).size() == drive::sampleSize, "local source changed");
            drive::close(a);
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void driveReserve() {
        try {
            constexpr qint64 size = 12 * 1024 * 1024 + 123;
            LocalCore core; core.start(size);
            Client a(core.dir.path(), "owner", core.origin);
            a.submit(core,"qaowner","Work",core.code);
            drive::open(a);
            drive::allSpaceForFiles(a);
            const auto urls = drive::makeFiles(core,10,1,size);
            drive::submit(a,urls);
            drive::close(a);
            a.click("transferCenter");
            await([&]{ return !a.desk.transfers().empty(); }, "started single-file upload");
            const auto id = a.desk.transfers().first().toMap()["id"].toString();
            await([&]{ return a.transfer(id)["done"].toLongLong() > 0 && a.find("toggleTransfer_" + id); },
                  "upload progress and pause button", 30000);
            a.click("toggleTransfer_" + id);
            await([&]{ return a.transfer(id)["state"].toString() == "paused"; }, "drive upload pause from transfer panel");
            a.click("openLibrary");
            await([&]{ return a.find("driveList") && a.desk.driveReady() && !a.desk.loadingLibrary()
                && a.desk.reservedBytes() == size && !a.desk.library().isEmpty(); }, "drive reservation after pausing");
            check(a.desk.availableBytes() == 0 && a.desk.usedBytes() == 0 && !a.item("uploadDrive")->isEnabled(),
                  "reservation did not block second upload");
            check(a.desk.reservedText()=="12.6 MB" && a.desk.quotaText()=="12.6 MB",
                  "upload reservation is not displayed in decimal MB");
            a.click("driveFilter_3");
            for (const QSize s : {QSize(360,480), QSize(499,389), QSize(360,294)}) {
                a.size(s.width(),s.height());
                drive::visibleRows(a, QString("reserved-%1x%2").arg(s.width()).arg(s.height()));
                check(a.text("quotaNotice").contains("预留") && !a.item("quotaNotice")->property("truncated").toBool(),
                      "reservation or other quota information clipped");
            }
            a.click("cleanupOptions");
            a.click("cleanupUploads");
            drive::preview(a,1,"drive-reserved-confirm-360x294");
            drive::cancel(a);
            check(a.desk.reservedBytes() == size, "cancellation released reservation");
            a.click("cleanupOptions");
            a.click("cleanupUploads");
            drive::preview(a,1);
            drive::commit(a);
            await([&]{ return a.desk.reservedBytes() == 0 && a.desk.availableBytes() == size &&
                 a.desk.library().empty() && a.item("uploadDrive")->isEnabled(); }, "quota release after cleanup");
            check(QFileInfo(urls.first().toLocalFile()).size() == size, "local paused source changed");
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void drivePages() {
        try {
            LocalCore core; core.start();
            Client a(core.dir.path(), "owner", core.origin);
            a.submit(core,"qaowner","Work",core.code);
            drive::open(a);
            const auto urls = drive::makeFiles(core,0,45,16);
            drive::submit(a,urls);
            await([&]{ return a.desk.usedBytes() == 45 * 16; }, "45 files hosted", 90000);
            a.click("refreshDrive");
            drive::hosted(a,40);
            check(a.desk.hasMoreLibrary(), "first drive page not limited");
            const auto firstPage = a.desk.library();
            a.size(360,294);
            drive::visibleRows(a,"first-page-360x294");
            a.edit("findLibraryFile","NO_MATCH_QA");
            check(a.item("driveList")->property("count").toInt()==0,"filter on current page");
            a.fits("loadOlderDriveCompact");
            a.shot("drive-filter-no-match-360x294");
            a.click("loadOlderDriveCompact");
            drive::hosted(a,45);
            check(!a.desk.hasMoreLibrary(), "no more pages after loading last");
            QSet<QString> ids;
            for (auto &v : a.desk.library()) ids << v.toMap()["id"].toString();
            check(ids.size() == 45, "duplicate id across pages");
            a.edit("findLibraryFile","");
            drive::visibleRows(a,"last-page-360x294");
            // Scroll away from both edges before crossing all row-height
            // breakpoints. A transfer update must not restore a pixel offset
            // measured at the previous row height.
            a.size(360,480);
            a.wheel("driveList", -2);
            const auto anchor = drive::visibleRows(a,"scrolled-mid").first();
            check(anchor != a.desk.library().first().toMap()["id"].toString(), "scroll did not leave the first row");
            for (const QSize s : {QSize(360,650), QSize(900,660), QSize(649,543),
                                  QSize(649,544), QSize(648,544), QSize(360,294)}) {
                a.size(s.width(),s.height());
                const auto layout = QString("scrolled-%1x%2").arg(s.width()).arg(s.height());
                check(drive::visibleRows(a,layout).first() == anchor, "resize lost first visible file at " + layout);
                a.desk.transfersChanged();
                QTest::qWait(50);
                check(drive::visibleRows(a,layout+"-update").first() == anchor, "transfer update lost first file at " + layout);
            }
            a.size(360,480);
            a.click("refreshDrive");
            drive::hosted(a,40);
            a.fits("loadOlderDrive");
            a.click("cleanupOptions");
            a.click("cleanupDrive");
            drive::preview(a,45,"drive-preview-all-pages");
            drive::cancel(a);
            a.click("selectLoaded");
            drive::selectionGuard(a,40);
            a.click("deleteSelectedCloud");
            drive::preview(a,40,"drive-preview-loaded-only");
            drive::commit(a);
            drive::hosted(a,5);
            for (const auto &v : firstPage)
                check(row(a.desk.library(),"id",v.toMap()["id"].toString()).isEmpty(), "wrong page removed");
            check(!a.desk.hasMoreLibrary() && a.desk.usedBytes() == 5*16, "remaining page count or quota");
            await([&]{ return !a.find("关闭提示","hint"); }, "cleanup notice auto-dismissal", 4000);
            drive::visibleRows(a,"remaining-360x480");
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void historyPages() {
        try {
            LocalCore core; core.start();
            Client a(core.dir.path(), "owner", core.origin), b(core.dir.path(), "paired", core.origin);
            pair(core, a, b);
            b.signout();
            const QString first("首条历史消息 望远镜");
            a.send(first);
            await([&]{ return a.message(first)["state"] == "sent"; }, "first message delivered to loopback core");
            for (int i=1; i<45; ++i) {
                const QString payload = "第" + QString::number(i) + "条消息";
                check(a.desk.sendText(payload), "seed encrypted history");
                await([&]{ return a.message(payload)["state"] == "sent"; }, "seed delivery");
            }
            b.submit(core,"qaowner","Studio");
            await([&]{ return b.desk.messages().size() == 40 && b.desk.hasMoreMessages(); }, "first history page");
            check(b.message(first).isEmpty(), "old message fetched without request");
            b.size(360,294);
            b.click("searchMessages");
            b.edit("messageQuery","望远镜");
            b.key(Qt::Key_Return);
            await([&]{ return b.desk.messages().empty(); }, "filter recent pages");
            b.fits("searchOlder");
            b.shot("search-first-page");
            b.click("searchOlder");
            await([&]{ return !b.desk.hasMoreMessages() && b.desk.messages().size()==1 && !b.message(first).empty(); },
                  "find older message");
            check(!b.find("searchOlder"), "offered extra page at history start");
            b.shot("search-loaded-older");
            b.click("messageQuery");
            b.esc();
            await([&]{ return b.desk.messages().size()==45 && b.item("messageEditor")->hasActiveFocus(); }, "restore unfiltered chat");
            QSet<QString> unique;
            for (const auto &v : b.desk.messages()) unique << v.toMap()["id"].toString();
            check(unique.size()==45, "duplicate result after pagination");
            // Follow the newest message only if the user did not move up.
            b.size(360,480);
            auto *history=b.item("messageHistory");
            await([&]{return history->property("atYEnd").toBool();},"history follows after filtering");
            b.wheel("messageHistory",7);
            await([&]{return !history->property("atYEnd").toBool() && b.find("latestMessages");},
                  "manual upward scroll exposes latest control");
            QString anchor;
            for (const auto &v:b.desk.messages()) {
                auto *text=locate(history,v.toMap()["text"].toString(),"text");
                if (text && visiblePart(text).adjusted(-1,-1,1,1).contains(scene(text))) {
                    anchor=v.toMap()["text"].toString();
                    break;
                }
            }
            check(!anchor.isEmpty(),"no visible message anchor after wheel");
            const QString next("我带回了新的会议记录");
            a.send(next);
            await([&]{return !b.message(next).isEmpty();},"arrival while reading older messages");
            QTest::qWait(380);
            b.nextFrame("manual history anchor");
            auto *before=locate(history,anchor,"text");
            check(!history->property("atYEnd").toBool() && before && !visiblePart(before).isEmpty() &&
                  b.inView("latestMessages"),"arrival pulled the user out of older history");
            b.shot("history-preserve-anchor");
            b.click("latestMessages");
            await([&]{
                const auto *label=locate(history,next,"text");
                return label && history->property("atYEnd").toBool() && !b.find("latestMessages");
            },"back to latest message");
            panels::fits(locate(history,next,"text"),"latest message text after scroll");
            b.shot("history-back-to-latest");
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void ownerSshModes() {
#ifndef Q_OS_WIN
        QSKIP("Desktop SSH sheet is available only on Windows");
#else
        try {
            LocalCore core; core.start();
            // The production availability check looks for an app alias. Expose a
            // non-executable fixture only to this process, never an installed terminal.
            const auto previous = qgetenv("LOCALAPPDATA");
            const auto restore = qScopeGuard([&]{ qputenv("LOCALAPPDATA",previous); });
            const auto temp = core.dir.filePath("mock");
            check(QDir().mkpath(temp + "/Microsoft/WindowsApps"),"temporary app alias folder");
            writeFile(temp + "/Microsoft/WindowsApps/wt.exe","QA sentinel only");
            qputenv("LOCALAPPDATA",temp.toLocal8Bit());
            Client a(core.dir.path(),"owner",core.origin);
            a.submit(core,"qaowner","Work",core.code);
            check(a.desk.owner() && a.desk.sshAvailable(), "Windows OpenSSH client availability check");
            a.click("openAccount");
            a.click("openSshSheet");
            a.size(360,294);
            a.shot("narrow-ssh-core");
            for (const auto *name : {"sshUser","coreSshMode","customSshMode","launchSsh"}) a.fits(name);
            // The disposable loopback is never a trusted SSH endpoint, even
            // when the test build includes a private host key for another origin.
            check(!a.desk.coreSshAvailable() && !a.item("coreSshMode")->isEnabled() &&
                  a.find("sshHost") && a.find("sshPort") && !a.item("launchSsh")->isEnabled(),
                  "untrusted origin enabled the private terminal");
            a.edit("sshUser","    ");
            check(!a.item("launchSsh")->isEnabled(),"blank SSH user accepted");
            a.edit("sshUser","qa_user");
            check(!a.item("launchSsh")->isEnabled(),"SSH without a host must remain disabled");
            a.click("customSshMode");
            a.shot("narrow-ssh-direct");
            for (const auto *name : {"sshHost","sshUser","sshPort","coreSshMode","customSshMode","launchSsh"}) a.fits(name);
            check(a.text("sshPort") == "22" && a.text("launchSsh") == "打开系统终端" &&
                  !a.item("launchSsh")->isEnabled(), "custom host must be required");
            a.edit("sshHost","127.0.0.1");
            check(a.item("launchSsh")->isEnabled(),"loopback form disabled");
            a.edit("sshPort","");
            check(!a.item("launchSsh")->isEnabled(),"empty SSH port accepted");
            a.edit("sshPort","0");
            check(!a.item("launchSsh")->isEnabled(),"SSH port zero accepted");
            a.edit("sshPort","65535");
            check(a.item("launchSsh")->isEnabled(),"valid maximum port disabled");
            a.size(360,480);
            a.shot("narrow-ssh-edited");
            check(!a.item("coreSshMode")->isEnabled() && a.text("sshUser") == "qa_user",
                  "custom host fields must not enable PaCore mode");
            a.esc();
            check(!a.find("launchSsh"),"terminal sheet not closed");
            a.size(1160,800);
            a.click("openSshSheet");
            check(a.text("sshUser").isEmpty() && a.find("sshHost"),"old terminal identity persisted");
            a.click("customSshMode");
            check(a.text("sshHost").isEmpty() && a.text("sshPort")=="22","custom host or port retained after close");
            a.esc();
            a.esc();
            check(a.desk.authenticated() && a.desk.online(), "preview-only test changed login");
            a.key(Qt::Key_Minus,Qt::ControlModifier);
            a.click("openAccount");
            a.click("openSshSheet");
            a.click("customSshMode");
            a.size(360,294);
            QTest::qWait(110);
            a.shot("narrow-ssh-90");
            for (const auto *name : {"sshHost","sshUser","sshPort","coreSshMode","customSshMode","launchSsh"}) a.fits(name);
            a.esc();
            a.esc();
            a.key(Qt::Key_0,Qt::ControlModifier);
            a.size(1160,800);
            a.click("openAccount");
            a.click("openSshSheet");
            a.click("customSshMode");
            a.size(540,441);
            const auto capture = [&](const QString &name, qreal expected) {
                QTest::qWait(50);
                a.shot((a.w->width()/expected <= 400 ? "narrow-" : "modal-") + QString("ssh-") + name);
                check(qAbs(a.w->property("zoomFactor").toDouble()-expected)<.001,"unexpected in-app zoom " + name);
                for (const auto *id : {"sshHost","sshUser","sshPort","coreSshMode","customSshMode","launchSsh"}) a.fits(id);
                const auto center = scene(a.item("launchSsh")).center().x();
                check(qAbs(center - a.w->width()*.5) <= 1,"off-center SSH popup after zoom " + name);
            };
            const auto zoom = [&](int amount) {
                check(QMetaObject::invokeMethod(a.w,"changeZoom",Q_ARG(QVariant,amount)), "invoke UI zoom command");
            };
            capture("100",1.);
            zoom(50); capture("100-150",1.5);
            a.size(360,294); capture("150-fit",1.);
            a.size(540,441); capture("fit-150",1.5);
            zoom(-60); capture("150-90",.9);
            a.size(360,294); capture("90-small",.9);
            zoom(10); capture("90-100",1.);
            zoom(-10); capture("100-90",.9);
            a.esc();
            a.size(1160,800);
            a.click("openSshSheet");
            a.click("customSshMode");
            a.size(360,294);
            capture("reopen-90",.9);
            a.esc();
            a.esc();
            a.key(Qt::Key_0,Qt::ControlModifier);
            // Small fixed-scale host for the fallback form. Production Main.qml
            // always auto-fits, so this is a separate component test.
            auto *saved = a.w;
            a.engine.loadData(R"qml(
                import QtQuick
                import QtQuick.Controls.Basic
                ApplicationWindow {
                    visible: true
                    width: 320
                    height: 240
                    readonly property real zoomFactor: 1
                    AccountSheet {
                        id: testAccount
                        host: null
                    }
                    Component.onCompleted: Qt.callLater(() => testAccount.sshSheet.open())
                }
            )qml", QUrl("qrc:/qml/TestCompactAccount.qml"));
            check(a.engine.rootObjects().size()==2, "isolated 320x240 host");
            a.w = qobject_cast<QQuickWindow*>(a.engine.rootObjects().last());
            check(a.w,"compact host window");
            const auto restoreWindow = qScopeGuard([&]{ a.w->close(); a.w=saved; });
            a.size(320,240);
            await([&]{ return a.inView("customSshMode"); },"compact SSH mode switch");
            a.click("customSshMode");
            a.shot("narrow-ssh-320-fixed");
            for (const auto *name : {"sshHost","sshUser","sshPort","coreSshMode","customSshMode","launchSsh"}) a.fits(name);
            const auto host = scene(a.item("sshHost")), port = scene(a.item("sshPort"));
            check(qAbs(host.center().y()-port.center().y()) < 1 && host.right() < port.left(),
                  "tiny fixed-scale SSH fields should be side by side");
            a.esc();
        } catch (const std::exception &e) { QFAIL(e.what()); }
#endif
    }
    void narrowPanels() {
        try {
            LocalCore core; core.start();
            Client a(core.dir.path(),"owner",core.origin), b(core.dir.path(),"paired",core.origin);
            const QString name = "家中主机-Study-2026-日常视频会议-Office-1042";
            pair(core,a,b,name);
            const auto target = b.desk.deviceId();
            check(a.desk.selectedDevice()["name"] == name,"long name fixture");
            b.signout();
            await([&]{ return !a.find("关闭提示","hint"); }, "status toast disappears",4000);
            a.size(360,294);
            a.click("deviceSwitcher");
            a.fits("peer_"+target);
            a.fits("findDevice");
            panels::button(a,"添加好友或邀请成员");
            a.shot("narrow-chooser-360x294");
            a.edit("findDevice","1042");
            check(a.find("peer_"+target),"long-name suffix not searchable");
            a.click("peer_"+target);
            check(!a.find("findDevice") && a.desk.selectedDeviceId()==target,"select long peer");
            a.click("deviceSwitcher");
            panels::press(a,"添加好友或邀请成员");
            await([&]{ return !a.find("findDevice") && a.find("friendCode"); }, "invite from compact chooser");
            a.esc();
            a.click("conversationFiles");
            check(panels::conversation(a,"narrow-files-empty").empty(),"unexpected previous files");
            panels::button(a,"发送文件"); // Visibility only; never opens the native file picker.
            a.esc();
            a.size(1160,800);
            const auto files = drive::makeFiles(core,0,6);
            check(a.drop(files),"chat batch drop");
            a.staged(6);
            check(a.desk.transfers().empty() && a.desk.messages().empty(), "batch not staged locally");
            a.click("sendMessage");
            await([&]{
                const auto transfers = a.desk.transfers();
                if (transfers.size()!=6 || a.desk.messages().size()!=6) return false;
                for (const auto &v : transfers) if (v.toMap()["state"]!="hosted") return false;
                return true;
            },"six files committed",35000);
            await([&]{ return !a.find("关闭提示","hint"); }, "notification auto-dismissal",4000);
            a.size(360,294);
            a.click("transferCenter");
            check(a.item("transferList")->property("count").toInt()==6,"wrong transfer list");
            const auto order = a.desk.transfers();
            for (int i=0; i<6; ++i) {
                if (i) a.wheel("transferList",-1);
                const auto visible = panels::cards(a,"narrow-transfer-row-"+QString::number(i));
                check(visible.size()==1 && visible[0]==order[i].toMap()["id"].toString(),
                      "wheel did not advance one complete transfer row " + QString::number(i));
            }
            a.wheel("transferList",1);
            check(panels::cards(a,"narrow-transfer-up").first()==order[4].toMap()["id"].toString(),
                  "wheel up did not restore previous transfer");
            a.size(480,660);
            panels::cards(a,"narrow-transfer-after-grow");
            a.size(360,294);
            panels::cards(a,"narrow-transfer-after-shrink");
            panels::press(a,"未完成");
            check(a.item("transferList")->property("count").toInt()==0 && a.find("所有传输已结束","text"),
                  "completed transfers shown in unfinished filter");
            panels::press(a,"全部传输");
            for (const auto s : {QSize(360,480),QSize(399,358),QSize(414,503),QSize(424,504),QSize(480,660)}) {
                a.size(s.width(),s.height());
                panels::cards(a,QString("narrow-transfer-%1x%2").arg(s.width()).arg(s.height()));
            }
            a.size(360,294);
            a.click("openLibrary");
            await([&]{ return a.find("driveList") && !a.desk.loadingLibrary(); }, "drive via transfer records");
            drive::hosted(a,6);
            a.click("driveFilter_2");
            drive::visibleRows(a,"normal-360-chat-archives");
            drive::close(a);
            a.click("conversationFiles");
            for (const auto s : {QSize(360,294),QSize(360,480),QSize(390,413),QSize(390,414),QSize(480,600)}) {
                a.size(s.width(),s.height());
                check(!panels::conversation(a,QString("narrow-files-%1x%2").arg(s.width()).arg(s.height())).empty(),
                      "chat files missing");
            }
            a.size(360,294);
            panels::press(a,"图片");
            check(panels::conversation(a,"narrow-files-no-images").empty() && a.find("没有匹配文件","text"),
                  "wrong image filter");
            panels::press(a,"其他");
            panels::filter(a,"资料-002");
            const auto ids = panels::conversation(a,"narrow-files-match");
            const auto id = row(a.desk.messages(),"fileName",drive::fixtureName(2))["id"].toString();
            check(!id.isEmpty() && ids.size()==1 && ids.first()==id,"search chose wrong file");
            a.click("locate_"+id);
            await([&]{ return !a.find("locate_"+id) && a.inView("attachmentTitle_"+id); }, "locate original chat message");
            a.shot("compact-chat-located");
            check(a.desk.selectedDeviceId()==target,"file search changed peer");
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void noticeTransitions() {
        try {
            LocalCore core; core.start();
            Client a(core.dir.path(),"owner",core.origin);
            a.submit(core,"qaowner","Work",core.code);
            a.size(360,294);
            const auto transient = QStringLiteral("已更新");
            auto showTransient = [&]{
                check(QMetaObject::invokeMethod(a.w,"notify",Q_ARG(QVariant,transient)), "notify hook");
                QTest::qWait(20);
                auto *notice = a.item("deskNotice");
                check(!notice->property("isError").toBool() && locate(notice,transient,"text"),
                      "transient status did not appear before opening a sheet");
                a.fits("deskNotice");
            };
            showTransient();
            a.shot("notice-success-before");
            QElapsedTimer opening;
            opening.start();
            a.click("deviceSwitcher");
            check(a.inView("findDevice") && !a.find("deskNotice") && opening.elapsed()<1000,
                  "device chooser failed to dismiss previous success immediately");
            panels::button(a,"添加好友或邀请成员");
            a.shot("narrow-notice-chooser");
            panels::press(a,"添加好友或邀请成员");
            check(a.inView("friendCode"), "invitation button inaccessible after success");
            // A nonexistent code is submitted to this test's disposable server
            // only. The message must survive opening a new modal.
            a.edit("friendCode","INVALID-QA-CODE");
            a.click("acceptInvite");
            a.click("confirmAccept");
            await([&]{return !a.desk.errorText().isEmpty() && a.find("deskNotice");},"invitation error");
            const auto before = a.desk.errorText();
            check(a.item("deskNotice")->property("isError").toBool() &&
                  locate(a.item("deskNotice"),before,"text"), "error message missing");
            a.click("deviceSwitcher");
            check(a.inView("findDevice") && a.desk.errorText()==before && a.inView("deskNotice") &&
                  a.item("deskNotice")->property("isError").toBool() &&
                  locate(a.item("deskNotice"),before,"text"), "sheet hid a persistent error");
            a.shot("notice-error-over-sheet");
            auto *dismiss = locate(a.item("deskNotice"),"关闭提示","hint");
            panels::fits(dismiss,"dismiss persistent error");
            QTest::mouseClick(a.w,Qt::LeftButton,Qt::NoModifier,scene(dismiss).center().toPoint());
            QTest::qWait(30);
            check(a.desk.errorText().isEmpty() && !a.find("deskNotice") && a.inView("findDevice"),
                  "closing the error changed the active sheet");
            check(a.item("findDevice")->hasActiveFocus(),"closing error stole keyboard focus");
            a.key(Qt::Key_A);
            check(a.text("findDevice").compare("a",Qt::CaseInsensitive)==0,"typing after error required refocusing");
            a.key(Qt::Key_Tab);
            check(a.w->activeFocusItem() && !a.item("findDevice")->hasActiveFocus(), "chooser Tab navigation");
            a.key(Qt::Key_Backtab,Qt::ShiftModifier);
            check(a.item("findDevice")->hasActiveFocus(),"chooser Shift+Tab focus restoration");
            a.shot("narrow-notice-focus-restored");
            a.esc();
            check(!a.find("findDevice"), "chooser still open after dismissing error and Escape");
            // DriveSheet also has its own onAboutToShow handler. Verify the
            // base dismissal still runs before a fetch completes.
            showTransient();
            opening.restart();
            a.click("openDrive");
            a.shot("notice-drive-opened");
            check(a.find("driveList") && opening.elapsed()<1000, "drive sheet did not open promptly");
            check(!a.find("deskNotice"), "drive did not dismiss previous success");
            await([&]{return a.desk.driveReady() && !a.desk.loadingLibrary();},"drive remains functional");
            await([&]{return a.inView("driveList");},"drive list not fully shown");
            drive::close(a);
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void memberQuotas() {
        try {
            constexpr qint64 defaultOwner = 300000000, normal = 429496730;
            constexpr qint64 upper = 2147483648LL, total = defaultOwner+upper;
            LocalCore core; core.start(defaultOwner,normal,total);
            Client a(core.dir.path(),"owner",core.origin), b(core.dir.path(),"member",core.origin);
            a.submit(core,"qaowner","Work",core.code);
            b.submit(core,quota::memberName,"Home",a.invite(true));
            const auto owner = a.desk.accountId(), id = b.desk.accountId();
            check(a.desk.owner() && !b.desk.owner() && id!=owner,"isolated member and owner identities");
            b.click("openAccount");
            check(!b.find("manageMemberQuotas"),"member can open quota manager");
            b.esc();
            QSignalSpy denied(&b.desk,SIGNAL(memberQuotaSaved(QString)));
            check(denied.isValid(),"missing quota save signal");
            check(QMetaObject::invokeMethod(&b.desk,"loadQuotaMembers"),"missing loadQuotaMembers method");
            await([&]{return !quota::busy(b);},"member read denied");
            check(quota::members(b).isEmpty(),"quota directory disclosed to member");
            check(QMetaObject::invokeMethod(&b.desk,"setMemberQuota",Qt::DirectConnection,
                    id,qint64(upper),qint64(normal),false),"missing setMemberQuota method");
            await([&]{return !quota::busy(b);},"member update denied");
            check(denied.empty() && b.desk.quotaBytes()==normal && quota::members(b).isEmpty(),
                  "member modified own allowance without permission");
            QSignalSpy saved(&a.desk,SIGNAL(memberQuotaSaved(QString)));
            check(saved.isValid(),"missing owner quota signal");
            quota::open(a);
            quota::verify(a,owner,defaultOwner,defaultOwner,false);
            quota::verify(a,id,normal,normal,false);
            quota::pool(a,total,upper-normal);
            quota::layout(a,"narrow-quotas-360x294");
            a.size(360,480);
            a.click("refreshQuotas");
            quota::ready(a);
            quota::layout(a,"narrow-quotas-360x480");
            quota::edit(a,id,true);
            check(!a.item("quotaReset")->isEnabled() && !a.item("quotaPreview")->isEnabled(),
                  "unchanged default could be re-submitted");
            a.size(360,294);
            for (const auto *name : {"quotaGB","quotaMB","quotaValue","quotaReset","quotaPreview"}) a.fits(name);
            a.click("quotaGB");
            for (const auto &bad : {QString{},QString("-1"),QString("0.0000000001")}) {
                a.edit("quotaValue","");
                if (!bad.isEmpty()) a.commit(bad);
                check(!a.item("quotaPreview")->isEnabled(), "empty, negative, or sub-byte quota accepted");
            }
            quota::setAmount(a,upper+1);
            a.shot("narrow-quota-above-limit");
            quota::invalid(a,"one byte over available capacity");
            a.key(Qt::Key_Return);
            check(!a.find("confirmAccept") && saved.isEmpty(),"Enter bypassed invalid amount");
            quota::setAmount(a,upper);
            a.click("quotaMB");
            check(a.text("quotaValue")=="2147.483648","GB to MB lost bytes");
            a.click("quotaGB");
            check(a.text("quotaValue")=="2.147483648","MB to GB lost bytes");
            a.shot("narrow-quota-precise");
            a.click("quotaValue");
            quota::preview(a,id,upper,true);
            a.shot("narrow-quota-confirm");
            a.click("confirmCancel");
            check(saved.isEmpty() && a.text("quotaValue")=="2.147483648" && !a.find("confirmAccept"),
                  "cancel changed quota input or triggered save");
            quota::verify(a,id,normal,normal,false);
            quota::preview(a,id,upper);
            a.esc();
            check(saved.isEmpty() && a.inView("quotaValue") && !a.find("confirmAccept"),"Escape confirmed change");
            a.esc();
            check(!a.find("quotaValue") && a.inView("quotaMembersList"),"Escape failed to leave editor");
            a.click("refreshQuotas");
            quota::ready(a);
            quota::verify(a,id,normal,normal,false);
            quota::update(a,saved,id,upper);
            quota::pool(a,total,0);
            quota::verify(a,id,upper,normal,true);
            quota::verify(a,owner,defaultOwner,defaultOwner,false);
            quota::sync(b,upper);
            quota::update(a,saved,id,0);
            quota::sync(b,0);
            quota::pool(a,total,upper);
            quota::verify(a,id,0,normal,true);
            b.size(360,294);
            drive::open(b);
            b.shot("narrow-quota-member-zero");
            check(b.desk.availableBytes()==0 && b.desk.quotaExceeded() && !b.item("uploadDrive")->isEnabled() &&
                  !b.item("uploadDriveFolder")->isEnabled() && !b.item("driveDropArea")->isEnabled() &&
                  b.text("quotaNotice")=="未分配容量","zero quota allowed an upload or misleading cleanup");
            drive::close(b);
            // Give all unused bytes to the owner. The member default no longer fits.
            quota::update(a,saved,owner,total);
            quota::pool(a,total,0);
            quota::verify(a,owner,total,defaultOwner,true);
            quota::edit(a,id);
            quota::expectBlockedReset(a);
            a.shot("narrow-quota-reset-insufficient");
            a.esc();
            quota::update(a,saved,owner,defaultOwner,true);
            quota::update(a,saved,id,normal,true);
            quota::sync(b,normal);
            quota::verify(a,id,normal,normal,false);
            quota::verify(a,owner,defaultOwner,defaultOwner,false);
            quota::pool(a,total,upper-normal);
            check(saved.size()==5 && denied.isEmpty(),"missing or extra member quota writes");
            drive::open(b);
            check(b.item("uploadDrive")->isEnabled(),"member drive remains blocked after restore");
            drive::close(b);
            quota::close(a);
            a.size(1160,800);
            Client c(core.dir.path(),"third",core.origin);
            const auto longName=QString("zzz_")+QString(28,'w');
            c.submit(core,longName,"Travel",a.invite(true));
            quota::open(a,3);
            quota::pool(a,total,upper-2*normal);
            auto *list = a.item("quotaMembersList");
            const auto lastId = quota::members(a).last().toMap()["id"].toString();
            const auto lastRow = "quotaMember_"+lastId;
            check(list->property("atYBeginning").toBool() && !a.inView(lastRow),"third quota row initially visible");
            a.wheel("quotaMembersList",-1);
            await([&]{return a.inView(lastRow) && list->property("atYEnd").toBool();},"one wheel tick reaches last member");
            quota::layout(a,"narrow-quotas-last-row");
            a.wheel("quotaMembersList",1);
            await([&]{return list->property("atYBeginning").toBool();},"member scroll to top");
            const auto first = "quotaMember_"+quota::members(a).first().toMap()["id"].toString();
            for (int i=0;i<8 && !a.item(first)->hasActiveFocus();++i) a.key(Qt::Key_Tab);
            check(a.item(first)->hasActiveFocus(),"Tab did not reach first member");
            a.key(Qt::Key_Down);
            a.key(Qt::Key_Down);
            await([&]{return a.inView(lastRow) && a.item(lastRow)->hasActiveFocus();},"keyboard reaches last member");
            a.fits("refreshQuotas");
            a.key(Qt::Key_Return);
            check(a.text("quotaTarget")=="@"+quota::record(a,lastId)["username"].toString(),
                  "Enter opened the wrong member");
            a.esc();
            a.fits("refreshQuotas");
            quota::edit(a,c.desk.accountId());
            a.fits("quotaTarget");
            check(a.text("quotaTarget")=="@"+longName && !a.item("quotaTarget")->property("truncated").toBool(),
                  "long member identity lost");
            quota::setAmount(a,1000000);
            quota::preview(a,c.desk.accountId(),1000000);
            a.shot("narrow-quota-long-name");
            a.click("confirmCancel");
            a.esc();
            check(saved.size()==5,"navigating quota list modified another account");
            quota::close(a);
            a.signout();
            check(quota::members(a).isEmpty() && quota::field(a,"quotaCapacity").toLongLong()==0 &&
                  quota::field(a,"quotaUnassigned").toLongLong()==0,"admin quota state survived logout");
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void memberQuotaUsage() {
        try {
            constexpr qint64 normal = 8000000, ownerBytes = 40000000, total = 64000000, raised = 20000000;
            constexpr qint64 partial = 12*1024*1024+123, used = drive::sampleSize, floor = partial + used;
            LocalCore core; core.start(ownerBytes,normal,total);
            Client a(core.dir.path(),"owner",core.origin), b(core.dir.path(),"member",core.origin);
            a.submit(core,"qaowner","Work",core.code);
            b.submit(core,quota::memberName,"Home",a.invite(true));
            const auto id = b.desk.accountId();
            QSignalSpy saved(&a.desk,SIGNAL(memberQuotaSaved(QString)));
            check(saved.isValid(),"missing owner quota signal");
            quota::open(a);
            quota::update(a,saved,id,raised);
            quota::sync(b,raised);
            drive::open(b);
            auto complete = drive::makeFiles(core,80,1);
            auto uploading = drive::makeFiles(core,90,1,partial);
            drive::submit(b,complete);
            drive::hosted(b,1);
            drive::submit(b,uploading);
            drive::close(b);
            b.click("transferCenter");
            await([&]{return !row(b.desk.transfers(),"fileName",drive::fixtureName(90)).isEmpty();},"member upload queued");
            const auto task = row(b.desk.transfers(),"fileName",drive::fixtureName(90))["id"].toString();
            await([&]{return b.transfer(task)["done"].toLongLong()>0 && b.find("toggleTransfer_"+task);},
                  "active reserved bytes",30000);
            b.click("toggleTransfer_"+task);
            await([&]{return b.transfer(task)["state"]=="paused";},"member transfer paused");
            quota::refreshUsage(a,id,used,partial);
            quota::verify(a,id,raised,normal,true,used,partial);
            a.size(360,480);
            quota::layout(a,"narrow-quotas-usage");
            quota::edit(a,id);
            a.size(360,294);
            quota::setAmount(a,floor-1,quota::MB);
            a.shot("narrow-quota-below-usage");
            quota::invalid(a,"one byte below used plus reserved");
            quota::expectBlockedReset(a);
            check(saved.size()==1 && b.transfer(task)["state"]=="paused","invalid limit changed a pending transfer");
            quota::setAmount(a,floor,quota::MB);
            quota::preview(a,id,floor);
            quota::commit(a,saved,id,floor);
            quota::verify(a,id,floor,normal,true,used,partial);
            quota::pool(a,total,total-ownerBytes-floor);
            b.desk.refresh();
            await([&]{return b.desk.quotaBytes()==floor && b.desk.availableBytes()==0;},"reserved bytes consume allowance");
            b.click("toggleTransfer_"+task);
            await([&]{return b.transfer(task)["state"]=="hosted";},"reserved transfer resumes at exact limit",30000);
            b.click("openLibrary");
            drive::hosted(b,2);
            check(!b.item("uploadDrive")->isEnabled() && b.desk.usedBytes()==floor && b.desk.reservedBytes()==0,
                  "hosted bytes were double-counted or released");
            quota::refreshUsage(a,id,floor,0);
            quota::verify(a,id,floor,normal,true,floor);
            b.click("cleanupOptions");
            b.click("cleanupDrive");
            drive::preview(b,2);
            drive::commit(b);
            await([&]{return b.desk.library().isEmpty() && b.desk.usedBytes()==0 && b.item("uploadDrive")->isEnabled();},
                  "member cleanup releases used quota");
            drive::close(b);
            quota::refreshUsage(a,id,0,0);
            quota::update(a,saved,id,normal,true);
            quota::sync(b,normal);
            quota::verify(a,id,normal,normal,false);
            check(saved.size()==3 && QFileInfo(complete.first().toLocalFile()).size()==used &&
                  QFileInfo(uploading.first().toLocalFile()).size()==partial,"source files or update count changed");
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void memberQuotaConflict() {
        try {
            constexpr qint64 normal = 8000000, ownerBytes = 40000000, total = 64000000;
            LocalCore core; core.start(ownerBytes,normal,total);
            Client a(core.dir.path(),"owner",core.origin), c(core.dir.path(),"paired",core.origin);
            pair(core,a,c);
            Client member(core.dir.path(),"member",core.origin);
            member.submit(core,quota::memberName,"Home",a.invite(true));
            const auto id = member.desk.accountId();
            QSignalSpy stale(&a.desk,SIGNAL(memberQuotaSaved(QString)));
            QSignalSpy current(&c.desk,SIGNAL(memberQuotaSaved(QString)));
            check(stale.isValid() && current.isValid() && a.desk.accountId()==c.desk.accountId(),"two owner sessions");
            quota::open(a);
            quota::open(c);
            quota::verify(a,id,normal,normal,false);
            quota::verify(c,id,normal,normal,false);
            quota::edit(a,id);
            quota::setAmount(a,16000000,quota::MB);
            quota::preview(a,id,16000000);
            quota::update(c,current,id,20000000);
            check(current.size()==1 && a.inView("confirmAccept"),"second owner disturbed open preview");
            a.click("confirmAccept");
            await([&]{return !quota::busy(a) && !quota::field(a,"quotaManagerError").toString().isEmpty();},
                  "reject stale quota write");
            check(stale.isEmpty() && a.inView("quotaSaveError") && a.inView("quotaValue") &&
                  a.text("quotaValue")=="16","conflict lost input or reported success");
            a.shot("narrow-quota-conflict");
            quota::sync(member,20000000);
            a.esc();
            quota::layout(a,"narrow-quota-conflict-list");
            a.click("refreshQuotas");
            await([&]{return !quota::busy(a) && quota::record(a,id)["quota_bytes"].toLongLong()==20000000;},
                  "recover from conflict by refreshing");
            quota::verify(a,id,20000000,normal,true);
            quota::pool(a,total,4000000);
            quota::update(a,stale,id,16000000);
            quota::sync(member,16000000);
            check(stale.size()==1 && current.size()==1,"unexpected save after conflict recovery");
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }
    void session() {
        try {
            LocalCore core;
            core.start();
            Client a(core.dir.path(), "owner", core.origin);
            Client b(core.dir.path(), "paired", core.origin);
            pair(core, a, b);
            a.send("云端与本机 🚀");
            await([&]{ return !b.message("云端与本机 🚀").isEmpty(); }, "incoming message");
            const auto m = b.message("云端与本机 🚀")["id"].toString();
            b.click("textMenu_" + m);
            b.click("quoteMessage");
            b.send("received");
            await([&]{ return a.message("received")["replyTo"].toString() == m; }, "incoming quoted response");
            a.shot("paired");
        } catch (const std::exception &e) { QFAIL(e.what()); }
    }
};

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QSG_RENDER_LOOP", "basic");
    qputenv("QT_QUICK_BACKEND", "software");
    qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
    qputenv("QML_DISABLE_DISK_CACHE", "1");
#ifdef Q_OS_WIN
    qputenv("QT_QPA_FONTDIR", ".");
#endif
    QApplication app(argc, argv);
#ifdef Q_OS_WIN
    const auto fontRoot = qEnvironmentVariable("WINDIR") + "/Fonts/";
    for (const auto *font : {"msyh.ttc", "msyhbd.ttc", "segoeui.ttf", "seguisb.ttf", "seguiemj.ttf"})
        QFontDatabase::addApplicationFont(fontRoot + font);
    app.setFont(QFont("Microsoft YaHei UI"));
#endif
    app.setQuitOnLastWindowClosed(false);
    app.setOrganizationName("PaDeskTests");
    app.setApplicationName("PaDeskInteractionTest");
    QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
    output = QCoreApplication::applicationDirPath() + "/evidence-" +
             QString::number(qApp->primaryScreen()->devicePixelRatio(), 'f', 2);
    if (!QDir().mkpath(output) || !initCrypto()) return 2;
    QTemporaryDir temporary(output + "/settings-XXXXXX");
    if (!temporary.isValid()) return 3;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temporary.path());
    Interaction suite;
    return QTest::qExec(&suite, argc, argv);
}
#include "ui.moc"
