#include "SHA256.h"

#include <cstring>

namespace
{

// ---------------------------------------------------------------------------
// SHA-256 constants: first 32 bits of the fractional parts of the cube roots
// of the first 64 primes (FIPS 180-4, section 4.2.2), and the initial hash
// value from the square roots of the first 8 primes (section 5.3.3).
// ---------------------------------------------------------------------------
const std::uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

const std::uint32_t kInitialState[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

inline std::uint32_t rotr(std::uint32_t x, std::uint32_t n)
{
    return (x >> n) | (x << (32 - n));
}

inline std::uint32_t load32(const std::uint8_t *p)
{
    return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) |
           std::uint32_t(p[3]);
}

/// Process a single 64-byte block against the running state.
void compress(std::uint32_t state[8], const std::uint8_t block[64])
{
    std::uint32_t w[64];

    // Message schedule: first 16 words come straight from the block...
    for (int i = 0; i < 16; ++i)
        w[i] = load32(block + 4 * i);
    // ...the remaining 48 are mixed from earlier words.
    for (int i = 16; i < 64; ++i)
    {
        const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    std::uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    std::uint32_t e = state[4], f = state[5], g = state[6], h = state[7];

    // 64 rounds of compression.
    for (int i = 0; i < 64; ++i)
    {
        const std::uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        const std::uint32_t ch = (e & f) ^ (~e & g);
        const std::uint32_t temp1 = h + s1 + ch + K[i] + w[i];
        const std::uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const std::uint32_t temp2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

} // namespace

void SHA256::reset()
{
    std::memcpy(state_, kInitialState, sizeof state_);
    bufferLength_ = 0;
    totalLength_ = 0;
}

void SHA256::update(const void *data, std::size_t length)
{
    const auto *p = static_cast<const std::uint8_t *>(data);
    totalLength_ += length;

    if (bufferLength_ > 0)
    {
        const std::size_t room = BLOCK_SIZE - bufferLength_;
        const std::size_t take = length < room ? length : room;
        std::memcpy(buffer_ + bufferLength_, p, take);
        bufferLength_ += take;
        p += take;
        length -= take;
        if (bufferLength_ < BLOCK_SIZE)
            return;
        compress(state_, buffer_);
        bufferLength_ = 0;
    }
    while (length >= BLOCK_SIZE)
    {
        compress(state_, p);
        p += BLOCK_SIZE;
        length -= BLOCK_SIZE;
    }
    if (length > 0)
    {
        std::memcpy(buffer_, p, length);
        bufferLength_ = length;
    }
}

SHA256::Digest SHA256::finish()
{
    // Padding: 0x80, zeros up to 56 mod 64, then the 64-bit big-endian
    // message length in bits.
    const std::uint64_t bitLength = totalLength_ * 8;
    static const std::uint8_t kPadding[BLOCK_SIZE] = {0x80};
    const std::size_t padLength =
        bufferLength_ < 56 ? 56 - bufferLength_ : BLOCK_SIZE + 56 - bufferLength_;
    update(kPadding, padLength);

    std::uint8_t lengthBytes[8];
    for (int i = 0; i < 8; ++i)
        lengthBytes[i] = static_cast<std::uint8_t>(bitLength >> (56 - 8 * i));
    update(lengthBytes, sizeof lengthBytes);

    Digest out{};
    for (int i = 0; i < 8; ++i)
    {
        out[4 * i] = static_cast<std::uint8_t>(state_[i] >> 24);
        out[4 * i + 1] = static_cast<std::uint8_t>(state_[i] >> 16);
        out[4 * i + 2] = static_cast<std::uint8_t>(state_[i] >> 8);
        out[4 * i + 3] = static_cast<std::uint8_t>(state_[i]);
    }
    return out;
}

SHA256::Digest SHA256::digest(const void *data, std::size_t length)
{
    SHA256 context;
    context.update(data, length);
    return context.finish();
}

std::string SHA256::toHex(const Digest &digest)
{
    static const char kHex[] = "0123456789abcdef";
    std::string out(DIGEST_SIZE * 2, '0');
    for (std::size_t i = 0; i < DIGEST_SIZE; ++i)
    {
        out[2 * i] = kHex[digest[i] >> 4];
        out[2 * i + 1] = kHex[digest[i] & 0x0F];
    }
    return out;
}

std::string SHA256::hash(const std::string &input)
{
    return toHex(digest(input.data(), input.size()));
}

bool constantTimeEquals(const std::string &a, const std::string &b)
{
    // The length difference is kept at full width (it used to be folded
    // into one byte), and every index of the longer input is visited, so
    // the work done depends on the lengths alone.
    const std::size_t n = a.size() > b.size() ? a.size() : b.size();
    std::size_t diff = a.size() ^ b.size();
    for (std::size_t i = 0; i < n; ++i)
    {
        const auto x = i < a.size() ? static_cast<unsigned char>(a[i]) : 0U;
        const auto y = i < b.size() ? static_cast<unsigned char>(b[i]) : 0U;
        diff |= static_cast<std::size_t>(x ^ y);
    }
    return diff == 0;
}
