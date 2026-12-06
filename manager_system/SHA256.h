#ifndef SHA256_H
#define SHA256_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

/**
 * ============================================================
 *  SHA256
 * ============================================================
 *  A compact, dependency-free implementation of the SHA-256
 *  message digest (FIPS 180-4), the primitive under the
 *  PBKDF2-HMAC-SHA256 password hashing in User.cpp.
 *
 *  The original project "hashed" passwords with a Caesar
 *  cipher (+3 on every character) — trivially reversible.
 *  This implementation provides real one-way hashing, and each
 *  user additionally gets a random SALT so two users with the
 *  same password produce different digests.
 *
 *  Two interfaces (v3.15.0):
 *    - the one-shot hex helper the project always had:
 *          SHA256::hash("abc")  // -> "ba7816bf...f20015ad"
 *    - a streaming context over raw bytes (update/finish), which
 *      lets HMAC precompute its key pads once and lets PBKDF2 run
 *      without a single allocation per iteration. Contexts are
 *      plain values: copying one snapshots the running state.
 * ============================================================
 */
class SHA256
{
  public:
    static constexpr std::size_t DIGEST_SIZE = 32;
    static constexpr std::size_t BLOCK_SIZE = 64;
    using Digest = std::array<std::uint8_t, DIGEST_SIZE>;

    SHA256() { reset(); }

    /// Start over with the FIPS 180-4 initial state.
    void reset();

    /// Absorb `length` bytes.
    void update(const void *data, std::size_t length);

    /// Pad, finish and return the digest. The context must be reset()
    /// before it is used again.
    Digest finish();

    /// One-shot digest of raw bytes.
    static Digest digest(const void *data, std::size_t length);

    /// Lowercase hex form of a digest (64 characters).
    static std::string toHex(const Digest &digest);

    /// Returns the 64-character lowercase hex digest of `input`.
    static std::string hash(const std::string &input);

  private:
    std::uint32_t state_[8];
    std::uint8_t buffer_[BLOCK_SIZE];
    std::size_t bufferLength_;
    std::uint64_t totalLength_;
};

/// Equality whose running time depends only on the LENGTHS of the
/// inputs, never on where the first differing byte sits — for
/// password digests and API tokens. (v3.15.0: the previous copy in
/// User.cpp folded the length difference into one byte, so lengths
/// 256 apart compared as equal; the REST token check now shares this
/// single implementation.)
bool constantTimeEquals(const std::string &a, const std::string &b);

#endif // SHA256_H
