#pragma once
// SHA-1 / SHA-256 / HMAC-SHA256 digests, byte-for-byte the same as QCryptographicHash::hash and
// QMessageAuthenticationCode::hash.
//
// Why not just call Qt: Homebrew's QtCore (6.5+) hashes through OpenSSL 3+ (libcrypto), and every
// QCryptographicHash loads and unloads a provider. That costs milliseconds per digest, takes a lock every
// thread shares, and leaves the provider's method store bigger each time, so each digest is slower than the
// last. A long-running server spent nearly all its main thread there (Workspace::refreshProjects hashes each
// project path on every agent status change) and the window froze waiting for it; the code map's file
// hashing stalled behind the same lock. On macOS this uses CommonCrypto instead (part of libSystem,
// microseconds per digest). Everywhere else Qt's own implementation is used unchanged.

#include <QByteArray>
#include <QByteArrayView>
#include <QCryptographicHash>
#include <QMessageAuthenticationCode>

#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#include <CommonCrypto/CommonHMAC.h>
#include <algorithm>
#endif

namespace hashing {

#ifdef __APPLE__
namespace detail {
// CommonCrypto takes 32-bit lengths: feed anything larger in pieces.
template<typename Fn>
inline void chunked(QByteArrayView data, Fn &&update)
{
    constexpr qsizetype kChunk = qsizetype(1) << 30;
    for (qsizetype off = 0; off < data.size(); off += kChunk)
        update(data.data() + off, CC_LONG(std::min(kChunk, data.size() - off)));
}
} // namespace detail
#endif

inline QByteArray sha1(QByteArrayView data)
{
#ifdef __APPLE__
    CC_SHA1_CTX ctx;
    CC_SHA1_Init(&ctx);
    detail::chunked(data, [&](const char *p, CC_LONG n) { CC_SHA1_Update(&ctx, p, n); });
    QByteArray out(CC_SHA1_DIGEST_LENGTH, Qt::Uninitialized);
    CC_SHA1_Final(reinterpret_cast<unsigned char *>(out.data()), &ctx);
    return out;
#else
    return QCryptographicHash::hash(data, QCryptographicHash::Sha1);
#endif
}

inline QByteArray sha256(QByteArrayView data)
{
#ifdef __APPLE__
    CC_SHA256_CTX ctx;
    CC_SHA256_Init(&ctx);
    detail::chunked(data, [&](const char *p, CC_LONG n) { CC_SHA256_Update(&ctx, p, n); });
    QByteArray out(CC_SHA256_DIGEST_LENGTH, Qt::Uninitialized);
    CC_SHA256_Final(reinterpret_cast<unsigned char *>(out.data()), &ctx);
    return out;
#else
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256);
#endif
}

inline QByteArray hmacSha256(QByteArrayView message, QByteArrayView key)
{
#ifdef __APPLE__
    CCHmacContext ctx;
    CCHmacInit(&ctx, kCCHmacAlgSHA256, key.data(), size_t(key.size()));
    detail::chunked(message, [&](const char *p, CC_LONG n) { CCHmacUpdate(&ctx, p, n); });
    QByteArray out(CC_SHA256_DIGEST_LENGTH, Qt::Uninitialized);
    CCHmacFinal(&ctx, out.data());
    return out;
#else
    return QMessageAuthenticationCode::hash(message, key, QCryptographicHash::Sha256);
#endif
}

} // namespace hashing
