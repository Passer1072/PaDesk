// Exercise the public QML contract with a private PaCore per test. Amounts
// always stay integer bytes, including decimal unit conversion in the test.
namespace quota {
constexpr qint64 GB = 1000000000, MB = 1000000;
const QString memberName = QStringLiteral("qa_member_2026");
QString amount(qint64 bytes, qint64 unit = GB) {
    QString result = QString::number(bytes / unit);
    if (bytes % unit) {
        auto frac = QString::number(bytes % unit).rightJustified(unit == GB ? 9 : unit == MB ? 6 : 3,'0');
        while (frac.endsWith('0')) frac.chop(1);
        result += "." + frac;
    }
    return result;
}
QString label(qint64 bytes) {
    if (bytes>=GB) return amount(bytes,GB)+" GB";
    if (bytes>=MB) return amount(bytes,MB)+" MB";
    if (bytes>=1000) return amount(bytes,1000)+" KB";
    return QString::number(bytes)+" B";
}
QVariant field(Client &a, const char *key) {
    auto v = a.desk.property(key);
    check(v.isValid(),QString("missing QML quota property ") + key);
    return v;
}
bool busy(Client &a) { return field(a,"quotaManagerBusy").toBool(); }
QVariantList members(Client &a) { return field(a,"quotaMembers").toList(); }
QVariantMap record(Client &a, const QString &id) { return row(members(a),"id",id); }
void verify(Client &a, const QString &id, qint64 bytes, qint64 expectedDefault, bool customized,
            qint64 used = 0, qint64 reserved = 0) {
    const auto m = record(a,id);
    for (auto key : {"id","username","role","quota_bytes","used_bytes","reserved_bytes","custom_quota","default_bytes"})
        check(m.contains(key),QString("missing quota field ") + key);
    const bool owner = id == a.desk.accountId();
    check(m["role"].toString() == (owner ? "owner" : "member"), "incorrect quota role");
    check(m["username"].toString() == (owner ? "qaowner" : memberName),"wrong account in quota list");
    check(m["quota_bytes"].toLongLong()==bytes && m["default_bytes"].toLongLong()==expectedDefault &&
          m["custom_quota"].toBool()==customized,"wrong assigned/default quota or override flag");
    check(m["used_bytes"].toLongLong()==used && m["reserved_bytes"].toLongLong()==reserved,
          "committed or reserved amounts differ from actual files");
}
void pool(Client &a, qint64 capacity, qint64 remaining) {
    qint64 allocated = 0;
    QSet<QString> identities;
    for (const auto &v : members(a)) {
        const auto m = v.toMap();
        identities << m["id"].toString();
        allocated += m["quota_bytes"].toLongLong();
    }
    check(identities.size()==members(a).size() && !identities.contains(""), "duplicate or empty quota identity");
    check(field(a,"quotaCapacity").toLongLong()==capacity && field(a,"quotaUnassigned").toLongLong()==remaining
          && remaining+allocated==capacity, "quota pool mismatch");
}
void ready(Client &a,int count = 2) {
    await([&]{return !busy(a) && a.find("quotaMembersList") && members(a).size()==count;},
          "member quota records");
    check(field(a,"quotaManagerError").toString().isEmpty(),"quota list error");
    QTest::qWait(35);
}
void open(Client &a, int count=2) {
    a.size(1160,800);
    a.click("openAccount");
    a.size(360,294);
    a.fits("manageMemberQuotas");
    a.click("manageMemberQuotas");
    ready(a,count);
}
void close(Client &a) {
    a.esc();
    await([&]{return !a.find("quotaMembersList");},"quota sheet close");
    if (a.find("manageMemberQuotas")) a.esc();
    check(a.inView("openAccount"),"account panel blocked workspace");
}
void layout(Client &a,const QString &name) {
    a.nextFrame(name);
    const auto image = a.shot(name);
    for (auto key : {"quotaCapacity","quotaUnassigned","refreshQuotas","quotaMembersList"}) a.fits(key);
    a.checkIcon("refreshQuotas",image);
    for (const auto *k : {"quotaCapacity","quotaUnassigned"}) {
        check(a.text(k)==label(field(a,k).toLongLong()) && !a.item(k)->property("truncated").toBool(),
              QString("incorrect or clipped amount: ")+k);
    }
    int visible = 0;
    for (const auto &v : members(a)) {
        const auto id = v.toMap()["id"].toString();
        auto *card = a.find("quotaMember_"+id);
        if (!card || visiblePart(card).height()<=.5) continue;
        a.fits("quotaMember_"+id);
        a.fits("quotaEdit_"+id);
        a.checkIcon("quotaEdit_"+id,image);
        const auto m = v.toMap();
        a.fits("quotaName_"+id);
        check(a.text("quotaName_"+id)==m["username"].toString(),"quota username changed");
        for (const auto &[metric,key] : {std::pair{"quotaUsed_","used_bytes"},
                std::pair{"quotaReserved_","reserved_bytes"},std::pair{"quotaLimit_","quota_bytes"}}) {
            a.fits(metric+id);
            check(a.text(metric+id)==label(m[key].toLongLong()) &&
                  !a.item(metric+id)->property("truncated").toBool(), QString("wrong or truncated amount: ")+metric);
        }
        check(scene(card).adjusted(-1,-1,1,1).contains(scene(a.item("quotaEdit_"+id))),
              "member edit action outside its row");
        ++visible;
    }
    check(visible>0,"no complete quota row");
}
void edit(Client &a, const QString &id, bool button = false) {
    const auto key = (button ? "quotaEdit_" : "quotaMember_") + id;
    for (int i=0; i<4 && !a.inView(key); ++i) {
        auto *list = a.item("quotaMembersList");
        a.wheel("quotaMembersList",list->property("atYEnd").toBool() ? 1 : -1);
    }
    a.fits(key);
    a.click(key);
    await([&]{return a.inView("quotaValue");},"quota editor appears");
    for (auto entry : {"quotaValue","quotaGB","quotaMB","quotaPreview","quotaReset"}) a.fits(entry);
}
void setAmount(Client &a, qint64 bytes, qint64 unit = GB) {
    a.click(unit == GB ? "quotaGB" : "quotaMB");
    a.edit("quotaValue",amount(bytes,unit));
}
void invalid(Client &a, const QString &why) {
    check(!a.item("quotaPreview")->isEnabled(),why + " preview enabled");
    check(a.inView("quotaValidationError") && !a.text("quotaValidationError").isEmpty(),why + " reason missing");
    check(!a.find("confirmAccept"),why + " produced confirmation");
}
void preview(Client &a,const QString &id,qint64 bytes,bool keyboard = false,bool reset = false) {
    if (keyboard) a.key(Qt::Key_Return);
    else a.click(reset ? "quotaReset" : "quotaPreview");
    await([&]{return a.inView("confirmAccept") && a.inView("confirmCancel");},"quota confirmation actions");
    auto *sheet = a.w->findChild<QObject*>("quotaConfirmation");
    check(sheet && sheet->property("visible").toBool(),"wrong quota confirmation");
    const auto username = record(a,id)["username"].toString();
    const auto text = sheet->property("title").toString() + " " + sheet->property("bodyText").toString();
    check(!username.isEmpty() && text.contains(username),"confirmation missing account name");
    auto digits = QString::number(bytes);
    for (int i = int(digits.size()) - 3; i>0; i-=3) digits.insert(i,',');
    const auto before = record(a,id)["quota_bytes"].toLongLong();
    const auto available = before+field(a,"quotaUnassigned").toLongLong()-bytes;
    check(text.contains("\n"+label(before)+" → "+label(bytes)+"\n"+digits+" 字节 · 剩余可分 "+label(available)),
          "confirmation lost an exact byte amount or misreported the remaining capacity");
}
void commit(Client &a,QSignalSpy &saved,const QString &id,qint64 bytes, bool reset = false) {
    const auto before = saved.size();
    a.click("confirmAccept");
    await([&]{
        const auto m = record(a,id);
        return saved.size()>before && !busy(a) && !a.find("quotaValue") && a.find("quotaMembersList") &&
               m.contains("quota_bytes") && m["quota_bytes"].toLongLong()==bytes &&
               m["custom_quota"].toBool()!=reset;
    },"quota commit and list refresh");
    check(saved.size()==before+1 && saved.last().first().toString()==id,"duplicate or misdirected quota save");
    if (id==a.desk.accountId())
        await([&]{ return a.desk.quotaBytes()==bytes; },"owner drive quota after self adjustment");
    // Asynchronous model reset can precede the item-view polish pass.
    await([&]{ return a.inView("quotaMembersList") && a.inView("refreshQuotas"); },
          "complete refreshed quota list and actions",1000);
    check(field(a,"quotaManagerError").toString().isEmpty(),"server reported quota save error");
}
void update(Client &a,QSignalSpy &saved,const QString &id,qint64 bytes,bool reset = false) {
    edit(a,id);
    if (!reset) setAmount(a,bytes);
    preview(a,id,bytes,false,reset);
    commit(a,saved,id,bytes,reset);
}
void sync(Client &a,qint64 bytes) {
    a.click("coreStatus");
    await([&]{return a.desk.quotaBytes()==bytes;},"member sees the new quota");
}
void refreshUsage(Client &a,const QString &id,qint64 used,qint64 reserved) {
    a.click("refreshQuotas");
    await([&]{
        const auto m=record(a,id);
        return !busy(a) && m.contains("used_bytes") && m.contains("reserved_bytes") &&
               m["used_bytes"].toLongLong()==used && m["reserved_bytes"].toLongLong()==reserved;
    },"quota usage refresh");
}
void expectBlockedReset(Client &a) {
    a.click("quotaReset");
    check(!a.find("confirmAccept") && a.inView("quotaValidationError") &&
          !a.text("quotaValidationError").isEmpty(), "unsafe reset offered");
}
} // namespace quota
