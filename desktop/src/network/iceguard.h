#pragma once
#include <QHostAddress>
#include <QStringList>

namespace PaDesk::Network {

// Accept only numeric, single-component UDP candidates. Browser mDNS names
// stay private: the masked peer may establish a peer-reflexive route instead.
// Loopback is allowed exclusively between instances using an isolated local core.
inline bool safeCandidate(const QString &candidate, bool loopback = false) {
    if (candidate.size() > 1024 || !candidate.startsWith("candidate:") ||
        candidate.contains(QChar::Null) || candidate.contains('\r') ||
        candidate.contains('\n') || candidate.contains('%')) return false;
    const auto words = candidate.split(' ', Qt::SkipEmptyParts);
    if (words.size() < 8 || words[1] != "1" || words[2].toLower() != "udp" ||
        words[6] != "typ" || (words[7] != "host" && words[7] != "srflx" &&
                             words[7] != "prflx")) return false;
    bool ok = false;
    const auto port = words[5].toUShort(&ok);
    if (!ok || port < 1024) return false;
    QHostAddress address(words[4]);
    if (address.isNull() || address.isLinkLocal() || address.isMulticast() ||
        address.isBroadcast() || !address.scopeId().isEmpty()) return false;
    if (loopback) return address == QHostAddress::LocalHost;
    if (address.isLoopback()) return false;
    if (address.protocol() == QAbstractSocket::IPv4Protocol) {
        const auto n = address.toIPv4Address();
        return words[4] == address.toString() && n >> 24 != 0 && n >> 28 < 14;
    }
    if (address.protocol() != QAbstractSocket::IPv6Protocol) return false;
    const auto v6 = address.toIPv6Address();
    for (int i = 0; i < 10; ++i) if (v6[i] != 0) return true;
    return !((v6[10] == 0 && v6[11] == 0) || (v6[10] == 255 && v6[11] == 255));
}

// Keep the negotiated media sections and credentials intact. Validate the
// resulting rtc::Description as well before handing any remote SDP to ICE.
inline QString filterCandidates(const QString &sdp, bool loopback = false) {
    if (sdp.isEmpty() || sdp.size() > 65536 || !sdp.startsWith("v=0") ||
        sdp.contains(QChar::Null)) return {};
    auto lines = sdp.split('\n');
    if (lines.size() > 512) return {};
    int count = 0;
    QString out;
    out.reserve(sdp.size());
    for (auto &line : lines) {
        if (line.endsWith('\r')) line.chop(1);
        if (line.isEmpty()) continue;
        if (line.size() > 2048 || line.contains('\r') || line != line.trimmed()) return {};
        if (line.startsWith("a=candidate:", Qt::CaseInsensitive)) {
            if (++count > 64) return {};
            if (!safeCandidate(line.mid(2), loopback)) continue;
        }
        out += line + "\r\n";
    }
    return out;
}

} // namespace PaDesk::Network
