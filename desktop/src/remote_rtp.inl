// Included by remotetransport.cpp after libdatachannel's media headers.
// Keep the authenticated control and JPEG lanes for an in-session fallback.
namespace {
struct VideoSpec {
    std::string mid = "screen";
    int payload = 102;
    int level = 51;
    std::string profile = "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e033";
    bool nack = false;
};
std::optional<VideoSpec> negotiateVideo(const QString &sdp, bool offer) {
    const rtc::Description remote(sdp.toStdString(),
        offer ? rtc::Description::Type::Offer : rtc::Description::Type::Answer);
    if (remote.mediaCount() != 2 || !remote.hasApplication()) return {};
    for (int i = 0; i != remote.mediaCount(); ++i) {
        const auto entry = remote.media(i);
        const auto *media = std::get_if<const rtc::Description::Media *>(&entry);
        if (!media || !*media) continue;
        const auto *video = *media;
        if (video->isRemoved() || video->type() != "video" ||
            video->direction() != (offer ? rtc::Description::Direction::RecvOnly : rtc::Description::Direction::SendOnly))
            return {};
        const auto mid = QString::fromStdString(video->mid());
        static const QRegularExpression valid(QStringLiteral(R"(^[a-zA-Z0-9_-]{1,32}$)"));
        if (!valid.match(mid).hasMatch()) return {};
        // iOS may advertise several baseline payloads in ascending level
        // order. Select the highest compatible level actually advertised,
        // not the first H.264 entry, and preserve its own payload and NACK.
        std::optional<VideoSpec> best;
        for (int pt : video->payloadTypes()) {
            const auto *map = video->rtpMap(pt);
            if (!map || pt < 96 || pt > 127 || map->clockRate != 90000 ||
                QString::fromStdString(map->format).toUpper() != "H264") continue;
            for (const auto &line : map->fmtps) {
                const auto params = QString::fromStdString(line).toLower().remove(' ').split(';');
                if (!params.contains("packetization-mode=1")) continue;
                for (const auto &p : params) {
                    if (!p.startsWith("profile-level-id=42") || p.size() != 23) continue;
                    bool validHex = false;
                    const auto hex = p.right(6);
                    hex.toUInt(&validHex, 16);
                    if (!validHex) continue;
                    const int level = hex.right(2).toInt(nullptr, 16);
                    if (!Screen::VideoProfile::supportsLevel(level) || (best && best->level >= level)) continue;
                    const auto profile = QString("level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=") + hex;
                    best = VideoSpec{video->mid(), pt, level, profile.toStdString(),
                                     map->hasFeedback("nack") || video->hasFeedback("nack")};
                }
            }
        }
        return best;
    }
    return {};
}
} // namespace

struct RemoteTransport::WireVideo {
    std::shared_ptr<rtc::Track> track;
    std::shared_ptr<H264Ingress> ingress;
    std::shared_ptr<rtc::RtpPacketizationConfig> packetInfo;
    int level = 51;
    void close() {
        if (track) { track->resetCallbacks(); track->close(); track.reset(); }
        packetInfo.reset();
        ingress.reset();
    }
};


