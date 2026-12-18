    bool trickle = false, hasRemote = false, gatheringDone = false, sentEnd = false, batchQueued = false;
    QStringList localMids, remoteMids;
    QJsonArray localIce, remoteIce;
    QSet<QString> localSeen, remoteSeen;

    static QStringList midsOf(const rtc::Description &description) {
        QStringList mids;
        for (int index = 0; index < description.mediaCount(); ++index) {
            const auto mid = std::visit([](const auto *track) {
                return track ? QString::fromStdString(track->mid()) : QString{};
            }, description.media(index));
            if (mid.isEmpty() || mid.size() > 64 || mids.contains(mid)) return {};
            mids.append(mid);
        }
        return mids;
    }
    void flushLocal() {
        if (!owner || !described || open || sentEnd) return;
        while (!localIce.isEmpty() || (gatheringDone && !sentEnd)) {
            QJsonArray batch;
            while (!localIce.isEmpty() && batch.size() < 16) {
                auto value = localIce.takeAt(0).toObject();
                const auto mid = value["sdpMid"].toString();
                const int index = int(localMids.indexOf(mid));
                if (index < 0) return owner->fail();
                value["sdpMLineIndex"] = index;
                batch.append(value);
            }
            sentEnd = gatheringDone && localIce.isEmpty();
            emit owner->localCandidates({{"candidates", batch}, {"complete", sentEnd}});
            if (!owner) return;
        }
    }
    void queueLocal() {
        if (!described || !owner || sentEnd || batchQueued || open) return;
        batchQueued = true;
        QTimer::singleShot(gatheringDone ? 0 : 12, owner, [weak = weak_from_this()] {
            const auto wire = weak.lock();
            if (!wire || !wire->owner) return;
            wire->batchQueued = false;
            wire->flushLocal();
        });
    }
    void observeGathering() {
        const auto weak = weak_from_this();
        if (trickle) {
            peer->onLocalDescription([weak](rtc::Description description) {
                post(weak, [raw = QString::fromStdString(description.generateSdp()), mids = midsOf(description)](Wire &wire) {
                    if (wire.described) return;
                    const auto sdp = Network::filterCandidates(raw, wire.local);
                    if (!validSdp(sdp, wire.video) || mids.size() != (wire.video ? 2 : 1)) return wire.owner->fail();
                    wire.localMids = mids;
                    wire.described = true;
                    emit wire.owner->localDescription(sdp);
                    wire.queueLocal();
                });
            });
            peer->onLocalCandidate([weak](rtc::Candidate candidate) {
                post(weak, [raw = QString::fromStdString(candidate.candidate()),
                            mid = QString::fromStdString(candidate.mid())](Wire &wire) {
                    if (wire.open || wire.sentEnd || !Network::safeCandidate(raw, wire.local)) return;
                    const auto key = mid + "\n" + raw;
                    if (wire.localSeen.contains(key)) return;
                    if (wire.localSeen.size() >= 64) return wire.owner->fail();
                    wire.localSeen.insert(key);
                    wire.localIce.append(QJsonObject{{"candidate", raw}, {"sdpMid", mid}});
                    wire.queueLocal();
                });
            });
        }
        peer->onGatheringStateChange([weak](rtc::PeerConnection::GatheringState state) {
            if (state != rtc::PeerConnection::GatheringState::Complete) return;
            post(weak, [](Wire &wire) {
                wire.gatheringDone = true;
                if (wire.trickle) return wire.queueLocal();
                if (wire.described) return;
                wire.described = true;
                const auto description = wire.peer->localDescription();
                if (!description) return wire.owner->fail();
                const auto sdp = Network::filterCandidates(QString::fromStdString(description->generateSdp()), wire.local);
                if (!validSdp(sdp, wire.video)) return wire.owner->fail();
#ifdef PADESK_SYNTHETIC_LINK
                if (!Measurement::exactDescription(sdp, wire.owner->m_measureLocal)) return wire.owner->fail();
#endif
                emit wire.owner->localDescription(sdp);
            });
        });
    }
    bool applyRemote(const QString &sdp) {
        if (hasRemote || !peer) return false;
#ifdef PADESK_SYNTHETIC_LINK
        if (!owner || !Measurement::exactDescription(sdp, owner->m_measurePeer)) return false;
#endif
        rtc::Description description(sdp.toStdString(), viewer ?
            rtc::Description::Type::Answer : rtc::Description::Type::Offer);
        const auto pin = description.fingerprint();
        if (description.mediaCount() != (video ? 2 : 1) || description.hasAudioOrVideo() != video ||
            !description.hasApplication() || !description.application() || description.application()->isRemoved() ||
            !description.application()->sctpPort() || !pin ||
            pin->algorithm < rtc::CertificateFingerprint::Algorithm::Sha256 ||
            !description.iceUfrag() || description.iceUfrag()->size() < 4 || description.iceUfrag()->size() > 256 ||
            !description.icePwd() || description.icePwd()->size() < 22 || description.icePwd()->size() > 256)
            return false;
        remoteMids = midsOf(description);
        if (remoteMids.size() != description.mediaCount()) return false;
        peer->setRemoteDescription(std::move(description));
        hasRemote = true;
        return flushRemote();
    }
    bool flushRemote() {
        if (!owner || !hasRemote || open) return true;
        for (const auto &entry : std::as_const(remoteIce)) {
            const auto value = entry.toObject();
            const auto mid = value["sdpMid"].toString();
            const auto line = value["sdpMLineIndex"].toInt(-1);
            if (line < 0 || line >= remoteMids.size() || remoteMids[line] != mid) return false;
            rtc::Candidate candidate(value["candidate"].toString().toStdString(), mid.toStdString());
            if (candidate.transportType() != rtc::Candidate::TransportType::Udp ||
                (!candidate.isResolved() && !candidate.resolve(rtc::Candidate::ResolveMode::Simple))) continue;
            peer->addRemoteCandidate(std::move(candidate));
        }
        remoteIce = {};
        return true;
    }
    bool ingestIce(const QJsonObject &payload) {
        if (!trickle || open) return true;
        auto values = payload["candidates"].toArray();
        if (!payload["candidates"].isArray() || !payload["complete"].isBool() || values.size() > 16) return false;
        for (const auto &v : values) {
            const auto item = v.toObject();
            const auto mid = item["sdpMid"].toString();
            const auto raw = item["candidate"].toString();
            const auto key = mid + "\n" + raw;
            if (remoteSeen.contains(key) || !Network::safeCandidate(raw, local)) continue;
            if (mid.isEmpty() || mid.size() > 64 || remoteSeen.size() >= 64) return false;
            remoteSeen.insert(key);
            remoteIce.append(item);
        }
        return flushRemote();
    }
