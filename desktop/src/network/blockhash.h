#pragma once
#include <QByteArray>
#include <QByteArrayView>
#include <QCryptographicHash>

namespace PaDesk::Network {

// SHA-256, always 32 bytes. A provider failure after the first byte is fatal:
// hashing only the unread suffix with another backend would be incorrect.
class BlockHash final {
public:
    enum class Backend { Automatic, Portable };
    explicit BlockHash(Backend preferred = Backend::Automatic);
    ~BlockHash();
    BlockHash(const BlockHash &) = delete;
    BlockHash &operator=(const BlockHash &) = delete;
    [[nodiscard]] bool addData(QByteArrayView input);
    [[nodiscard]] QByteArray finish();
    void reset();
    [[nodiscard]] static QByteArray digest(QByteArrayView input);
private:
    QCryptographicHash m_portable{QCryptographicHash::Sha256};
    void *m_handle = nullptr;
    Backend m_preferred;
    bool m_finished = false;
};

} // namespace PaDesk::Network
