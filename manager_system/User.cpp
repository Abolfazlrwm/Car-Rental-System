#include "User.h"

#include <cstdlib>
#include <cstring>
#include <random>

User::User(const std::string &username, const std::string &role)
    : username_(username), role_(role), blocked_(false), failedLogins_(0)
{
}

namespace
{

// PBKDF2 iteration count for new hashes: OWASP's 2023 guidance for
// PBKDF2-HMAC-SHA256. The v3.15.0 HMAC precomputes its key pads and runs
// allocation-free, so 600k iterations cost less wall time than the 100k
// of the previous implementation did.
constexpr int kDefaultIterations = User::DEFAULT_ITERATIONS;

// Bare 64-hex digests written by v3.4.0-v3.14.x used this count.
constexpr int kLegacyIterations = 100000;

// Upper bound accepted from a stored hash: keeps a tampered users.csv from
// turning one login into a multi-minute computation.
constexpr int kMaxStoredIterations = 10000000;

const char kHashPrefix[] = "pbkdf2_sha256$";

/// Live iteration count; the test suite lowers it (see
/// User::setIterationsForTesting) so its many login attempts stay fast
/// under the sanitizers. Production code never calls the setter.
int g_pbkdf2Iterations = kDefaultIterations;

/// Random 16-byte salt from std::random_device — the standard library's
/// entropy source, backed by the OS CSPRNG on every toolchain that can
/// build this project (rand_s on Windows, getrandom / arc4random /
/// crypto.getRandomValues elsewhere). Each call yields 32 random bits;
/// all four bytes are used.
std::string randomSaltHex()
{
    static const char *hexDigits = "0123456789abcdef";
    std::random_device device;
    std::string salt;
    salt.reserve(32);
    for (int word = 0; word < 4; ++word)
    {
        const auto bits = static_cast<std::uint32_t>(device());
        for (int shift = 0; shift < 32; shift += 8)
        {
            const auto byte = static_cast<unsigned char>(bits >> shift);
            salt += hexDigits[byte >> 4];
            salt += hexDigits[byte & 0x0F];
        }
    }
    return salt;
}

/// HMAC-SHA256 (RFC 2104) with the key pads absorbed ONCE: the inner and
/// outer contexts are snapshots taken after hashing (K xor ipad) and
/// (K xor opad), so each MAC costs two compressions of its own data
/// instead of re-hashing the padded key every time.
struct HmacSha256
{
    SHA256 inner;
    SHA256 outer;

    explicit HmacSha256(const std::string &key)
    {
        std::uint8_t block[SHA256::BLOCK_SIZE] = {0};
        if (key.size() > SHA256::BLOCK_SIZE)
        {
            const SHA256::Digest hashed = SHA256::digest(key.data(), key.size());
            std::memcpy(block, hashed.data(), hashed.size());
        }
        else
        {
            std::memcpy(block, key.data(), key.size());
        }
        std::uint8_t ipad[SHA256::BLOCK_SIZE];
        std::uint8_t opad[SHA256::BLOCK_SIZE];
        for (std::size_t i = 0; i < SHA256::BLOCK_SIZE; ++i)
        {
            ipad[i] = static_cast<std::uint8_t>(block[i] ^ 0x36);
            opad[i] = static_cast<std::uint8_t>(block[i] ^ 0x5c);
        }
        inner.update(ipad, sizeof ipad);
        outer.update(opad, sizeof opad);
    }

    SHA256::Digest mac(const void *message, std::size_t length) const
    {
        SHA256 in = inner;
        in.update(message, length);
        const SHA256::Digest innerDigest = in.finish();
        SHA256 out = outer;
        out.update(innerDigest.data(), innerDigest.size());
        return out.finish();
    }
};

/// Split a stored hash into (iterations, hex digest). Legacy bare digests
/// map to kLegacyIterations. False for a malformed versioned record.
bool parseStoredHash(const std::string &stored, int &iterationsOut, std::string &hexOut)
{
    const std::size_t prefixLength = sizeof(kHashPrefix) - 1;
    if (stored.compare(0, prefixLength, kHashPrefix) != 0)
    {
        iterationsOut = kLegacyIterations;
        hexOut = stored;
        return true;
    }
    const std::size_t dollar = stored.find('$', prefixLength);
    if (dollar == std::string::npos || dollar == prefixLength || dollar - prefixLength > 9)
        return false;
    long value = 0;
    for (std::size_t i = prefixLength; i < dollar; ++i)
    {
        if (stored[i] < '0' || stored[i] > '9')
            return false;
        value = value * 10 + (stored[i] - '0');
    }
    if (value < 1 || value > kMaxStoredIterations)
        return false;
    iterationsOut = static_cast<int>(value);
    hexOut = stored.substr(dollar + 1);
    return true;
}

} // namespace

std::string User::pbkdf2Hex(const std::string &salt, const std::string &plainPassword,
                            int iterations)
{
    // U1 = HMAC(P, S || INT(1)); Ui = HMAC(P, Ui-1); T = U1 ^ ... ^ Uc.
    const HmacSha256 prf(plainPassword);
    std::string first = salt;
    first.append("\x00\x00\x00\x01", 4);
    SHA256::Digest u = prf.mac(first.data(), first.size());
    SHA256::Digest accumulator = u;
    for (int i = 1; i < iterations; ++i)
    {
        u = prf.mac(u.data(), u.size());
        for (std::size_t j = 0; j < accumulator.size(); ++j)
            accumulator[j] ^= u[j];
    }
    return SHA256::toHex(accumulator);
}

void User::setPassword(const std::string &plainPassword)
{
    salt_ = randomSaltHex();
    passwordHash_ = deriveHash(salt_, plainPassword);
}

std::string User::deriveHash(const std::string &salt, const std::string &plainPassword)
{
    return std::string(kHashPrefix) + std::to_string(g_pbkdf2Iterations) + "$" +
           pbkdf2Hex(salt, plainPassword, g_pbkdf2Iterations);
}

int User::currentIterations()
{
    return g_pbkdf2Iterations;
}

void User::setIterationsForTesting(int iterations)
{
    if (iterations >= 1 && iterations <= kDefaultIterations)
        g_pbkdf2Iterations = iterations;
}

bool User::verifyPassword(const std::string &plainPassword) const
{
    int iterations = 0;
    std::string expected;
    if (!parseStoredHash(passwordHash_, iterations, expected))
        return false;
    return constantTimeEquals(pbkdf2Hex(salt_, plainPassword, iterations), expected);
}

bool User::needsRehash() const
{
    int iterations = 0;
    std::string expected;
    if (!parseStoredHash(passwordHash_, iterations, expected))
        return true;
    const bool versioned = passwordHash_.compare(0, sizeof(kHashPrefix) - 1, kHashPrefix) == 0;
    return !versioned || iterations != g_pbkdf2Iterations;
}
