// Extra interaction checks for compact sheets. Resolve anonymous QML controls by
// their displayed content and type; input still goes through QQuickWindow.
namespace panels {
void fits(QQuickItem *item,const QString &name) {
    check(item && visiblePart(item).adjusted(-1,-1,1,1).contains(scene(item)), "clipped control " + name);
}
QQuickItem *button(Client &a,const QString &text) {
    auto *item = a.find(text,"text");
    while (item && !item->property("glyph").isValid()) item=item->parentItem();
    fits(item,text);
    return item;
}
void press(Client &a,const QString &text) {
    check(!a.find("launchSsh") && (text == "全部传输" || text == "未完成" || text == "图片" ||
          text == "其他" || text == "添加好友或邀请成员"),"unsupported label action");
    auto *control = button(a,text);
    a.focus();
    operations << a.label + "/button/" + text;
    QTest::mouseClick(a.w,Qt::LeftButton,Qt::NoModifier,scene(control).center().toPoint());
    QTest::qWait(35);
}
void filter(Client &a,const QString &term) {
    auto *field = a.find("查找文件","placeholderText");
    fits(field,"file search");
    a.focus();
    QTest::mouseClick(a.w,Qt::LeftButton,Qt::NoModifier,scene(field).center().toPoint());
    QTest::qWait(25);
    check(field->hasActiveFocus(),"file search focus");
    a.key(Qt::Key_A,Qt::ControlModifier);
    if (term.isEmpty()) a.key(Qt::Key_Backspace);
    else a.commit(term);
    check(field->property("text") == term,"file search input");
}
QStringList cards(Client &a,const QString &shot) {
    auto *list = a.item("transferList");
    a.shot(shot);
    a.fits("transferList");
    a.fits("openLibrary");
    button(a,"全部传输");
    button(a,"未完成");
    QList<QPair<qreal,QString>> rows;
    for (const auto &v : a.desk.transfers()) {
        const auto m = v.toMap();
        const auto name = m["fileName"].toString();
        auto *label = locate(list,name,"text");
        if (!label || visiblePart(label).isEmpty()) continue;
        auto *card = label;
        while (card && !card->property("task").isValid()) card = card->parentItem();
        fits(card,shot + " card");
        fits(label,shot + " label");
        auto *remove = locate(card,"删除核心存储副本","hint");
        auto *reveal = locate(card,"在文件夹中显示","hint");
        fits(remove,shot + " delete");
        fits(reveal,shot + " reveal");
        check(scene(label).right() <= scene(reveal).left()+1 && scene(reveal).right() <= scene(remove).left()+1,
              "transfer actions overlap label or each other");
        rows.append({scene(card).top(),m["id"].toString()});
    }
    std::sort(rows.begin(),rows.end());
    QStringList visible;
    for (const auto &row : rows) visible << row.second;
    check(!visible.isEmpty(),shot + " no transfer cards");
    return visible;
}
QStringList conversation(Client &a,const QString &shot) {
    a.shot(shot);
    fits(a.find("查找文件","placeholderText"),"conversation search");
    for (const auto &name : {"图片","视频","其他"}) button(a,name);
    QStringList visible;
    for (const auto &v : a.desk.messages()) {
        auto m = v.toMap();
        auto *entry = a.find("locate_" + m["id"].toString());
        if (!entry || visiblePart(entry).height() <= .5) continue;
        fits(entry,shot + " file");
        fits(locate(entry,m["fileName"].toString(),"text"),shot + " file name");
        visible << m["id"].toString();
    }
    return visible;
}
} // namespace panels
