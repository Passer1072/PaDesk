#pragma once
#include "remoteprotocol.h"
#include "video.h"
#include <functional>
#include <memory>

namespace PaDesk::Screen {
class Source {
public:
    virtual ~Source() = default;
    // Called off the UI thread, one frame at a time. Null image means no visual update.
    virtual Result<QImage> next() = 0;
    virtual Result<AccessUnit> nextVideo(VideoEncoder &encoder, VideoProfile profile, bool keyframe) {
        auto frame = next();
        if (!frame) return Result<AccessUnit>::fail(frame.error);
        if (frame.value.isNull()) return {};
        return encoder.push(frame.value, profile, keyframe);
    }
    virtual void stop() = 0;
};
class Host {
public:
    virtual ~Host() = default;
    virtual bool begin(const QString &peer, bool control, std::function<void()> interrupt) = 0;
    virtual bool healthy() const = 0;
    virtual void showHomeRelay() {}
    virtual bool apply(const Input &input) = 0;
    virtual std::shared_ptr<Source> source() const = 0;
    virtual void close() = 0;
};
bool hostSupported();
std::unique_ptr<Host> createHost();
} // namespace PaDesk::Screen
