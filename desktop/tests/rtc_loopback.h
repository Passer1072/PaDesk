#pragma once
#ifdef PADESK_HAS_RTC
#include "rtcbridge.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <rtc/peerconnection.hpp>

namespace PaDesk {
// In-process test peer. No external STUN service, PaCore credentials or network requests.
class RtcLoopback final {
    struct Receiver {
        std::shared_ptr<rtc::PeerConnection> peer;
        std::shared_ptr<rtc::DataChannel> channel;
        QString path;
        QByteArray hash, data;
        qint64 expected = 0;
        int offers = 0;
        bool badReply = false;
        void receive(rtc::message_variant message) {
            if (std::holds_alternative<std::string>(message)) {
                const auto bytes = QByteArray::fromStdString(std::get<std::string>(message));
                const auto head = QJsonDocument::fromJson(bytes).object();
                if (head["op"] == "PUT") {
                    data.clear();
                    hash = head["sha"].toString().toLatin1();
                    path = head["path"].toString();
                    expected = head["size"].toInteger();
                } else if (head["op"] == "GET" && head["path"] == path && head["size"] == 0) {
                    if (badReply) { channel->send(std::string(R"({"status":200,"size":99999999})")); return; }
                    channel->send(compact({{"status", 200}, {"size", data.size()},
                                            {"sha", QString::fromLatin1(hash)}}).toStdString());
                    for (qsizetype pos = 0; pos < data.size(); pos += 16384) {
                        const auto len = qMin<qsizetype>(16384, data.size() - pos);
                        channel->send(reinterpret_cast<const rtc::byte *>(data.constData() + pos), size_t(len));
                    }
                }
            } else {
                const auto &bytes = std::get<rtc::binary>(message);
                if (bytes.empty() || bytes.size() > 16384) { channel->close(); return; }
                data.append(reinterpret_cast<const char *>(bytes.data()), qsizetype(bytes.size()));
                if (data.size() == expected && sha256(data).toHex() == hash)
                    channel->send(std::string(R"({"status":200,"size":0,"sha":""})"));
            }
        }
        void close() {
            if (channel) { channel->resetCallbacks(); channel->close(); }
            if (peer) { peer->resetCallbacks(); peer->close(); }
        }
    };
    std::shared_ptr<Receiver> receiver = std::make_shared<Receiver>();
    RtcBridge bridge;
public:
    RtcLoopback() : bridge(nullptr, [this](const QJsonObject &offer, Api::Callback answer) {
        ++receiver->offers;
        try {
            rtc::Configuration config;
            config.disableAutoNegotiation = true;
            config.bindAddress = "127.0.0.1";
            config.maxMessageSize = 16384;
            receiver->peer = std::make_shared<rtc::PeerConnection>(config);
            const std::weak_ptr<Receiver> weak = receiver;
            receiver->peer->onDataChannel([weak](std::shared_ptr<rtc::DataChannel> channel) {
                const auto active = weak.lock();
                if (!active || channel->label() != "pacore-files-v1") return;
                active->channel = channel;
                channel->onMessage([weak](rtc::message_variant message) {
                    QMetaObject::invokeMethod(qApp, [weak, message = std::move(message)]() mutable {
                        if (const auto endpoint = weak.lock()) endpoint->receive(std::move(message));
                    }, Qt::QueuedConnection);
                });
            });
            receiver->peer->onGatheringStateChange([weak, answer](rtc::PeerConnection::GatheringState state) {
                if (state != rtc::PeerConnection::GatheringState::Complete) return;
                QMetaObject::invokeMethod(qApp, [weak, answer] {
                    if (const auto active = weak.lock()) {
                        const auto sdp = active->peer->localDescription();
                        if (!sdp) return;
                        answer({200, {}, {}, {}, {{"type", "answer"},
                            {"sdp", QString::fromStdString(std::string(*sdp))}}});
                    }
                }, Qt::QueuedConnection);
            });
            receiver->peer->setRemoteDescription(rtc::Description(offer["sdp"].toString().toStdString(),
                                                                    rtc::Description::Type::Offer));
            receiver->peer->setLocalDescription(rtc::Description::Type::Answer);
        } catch (const std::exception &) {
            answer({503, {}, {}, QStringLiteral("Local channel setup failed"), {}});
        }
    }, true) {}
    ~RtcLoopback() { bridge.clear(); receiver->close(); }
    void put(const QString &path, const QByteArray &bytes, Api::Callback done) {
        bridge.enqueue("PUT", path, bytes, sha256(bytes).toHex(), std::move(done));
    }
    void get(const QString &path, Api::Callback done) {
        bridge.enqueue("GET", path, {}, {}, std::move(done));
    }
    void malformed() { receiver->badReply = true; }
    int offers() const { return receiver->offers; }
};
} // namespace PaDesk
#endif
