#pragma once
#include "network/iceguard.h"
#include <QHostAddress>
#include <rtc/peerconnection.hpp>
namespace PaDesk::Measurement {
inline bool allowed(const QString &ip) {
    const QHostAddress address(ip);
    return address.protocol() == QAbstractSocket::IPv4Protocol && address.toString() == ip &&
        (address == QHostAddress::LocalHost || address.isInSubnet(QHostAddress("10.0.0.0"), 8) ||
         address.isInSubnet(QHostAddress("172.16.0.0"), 12) || address.isInSubnet(QHostAddress("192.168.0.0"), 16));
}
inline bool validPair(const QString &local, const QString &remote) {
    if (!allowed(local) || !allowed(remote)) return false;
    if (local == "127.0.0.1" || remote == "127.0.0.1") return local == remote;
    return local != remote;
}
inline bool exactDescription(const QString &sdp, const QString &expected) {
    if (!allowed(expected)) return false;
    int candidates = 0;
    for (const auto &line : sdp.split('\n')) {
        if (!line.startsWith("a=candidate:", Qt::CaseInsensitive)) continue;
        const auto raw = line.trimmed().mid(2);
        const auto fields = raw.split(' ', Qt::SkipEmptyParts);
        if (!Network::safeCandidate(raw, expected == "127.0.0.1") ||
            fields[4] != expected || fields[7] != "host" || fields.contains("raddr") ||
            fields.contains("rport") || ++candidates > 4) return false;
    }
    return candidates > 0;
}
inline bool routeMatches(const std::shared_ptr<rtc::PeerConnection> &peer, const QString &local, const QString &other) {
    try {
        rtc::Candidate here, there;
        if (!peer || !peer->getSelectedCandidatePair(&here, &there)) return false;
        auto equal = [](rtc::Candidate &candidate, const QString &ip) {
            if (candidate.transportType() != rtc::Candidate::TransportType::Udp ||
                candidate.type() != rtc::Candidate::Type::Host) return false;
            if (!candidate.isResolved() && !candidate.resolve(rtc::Candidate::ResolveMode::Simple)) return false;
            return candidate.address().value_or("") == ip.toStdString();
        };
        return equal(here, local) && equal(there, other);
    } catch (...) { return false; }
}
} // namespace PaDesk::Measurement
