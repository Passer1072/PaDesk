#include "blockhash.h"
#include <algorithm>
#include <limits>
#ifdef Q_OS_WIN
#include <windows.h>
#include <bcrypt.h>
#endif

namespace PaDesk::Network {
#ifdef Q_OS_WIN
namespace {
// CNG takes a PUCHAR even for input-only buffers.
PUCHAR inputBytes(QByteArrayView data) {
    return reinterpret_cast<PUCHAR>(const_cast<char *>(data.data()));
}
constexpr auto maxInput = std::numeric_limits<ULONG>::max();
} // namespace
#endif

BlockHash::BlockHash(Backend preferred) : m_preferred(preferred) { reset(); }
BlockHash::~BlockHash() {
#ifdef Q_OS_WIN
    if (m_handle) BCryptDestroyHash(m_handle);
#endif
}

void BlockHash::reset() {
    m_finished = false;
    m_portable.reset();
#ifdef Q_OS_WIN
    if (m_handle) BCryptDestroyHash(m_handle);
    m_handle = nullptr;
    if (m_preferred == Backend::Automatic) {
        BCRYPT_HASH_HANDLE native{};
        if (BCRYPT_SUCCESS(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&native,nullptr,0,nullptr,0,0)))
            m_handle = native;
    }
#else
    Q_UNUSED(m_preferred)
    Q_UNUSED(m_handle)
#endif
}

bool BlockHash::addData(QByteArrayView input) {
    if (m_finished) return false;
#ifdef Q_OS_WIN
    if (m_handle) {
        while (!input.isEmpty()) {
            const auto count = ULONG(std::min<quint64>(quint64(input.size()),maxInput));
            if (!BCRYPT_SUCCESS(BCryptHashData(m_handle,inputBytes(input),count,0))) {
                m_finished = true;
                return false;
            }
            input = input.sliced(count);
        }
        return true;
    }
#endif
    m_portable.addData(input);
    return true;
}

QByteArray BlockHash::finish() {
    if (m_finished) return {};
    m_finished = true;
#ifdef Q_OS_WIN
    if (m_handle) {
        QByteArray result(32,Qt::Uninitialized);
        if (!BCRYPT_SUCCESS(BCryptFinishHash(m_handle,reinterpret_cast<PUCHAR>(result.data()),32,0)))
            return {};
        return result;
    }
#endif
    return m_portable.result();
}

QByteArray BlockHash::digest(QByteArrayView input) {
#ifdef Q_OS_WIN
    if (quint64(input.size()) <= maxInput) {
        QByteArray result(32,Qt::Uninitialized);
        if (BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,inputBytes(input),
                                        ULONG(input.size()),reinterpret_cast<PUCHAR>(result.data()),32)))
            return result;
    }
#endif
    // One-shot callers still own the entire input, so a full retry is safe.
    return QCryptographicHash::hash(input,QCryptographicHash::Sha256);
}

} // namespace PaDesk::Network
