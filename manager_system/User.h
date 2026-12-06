#ifndef USER_H
#define USER_H

#include <string>

#include "SHA256.h"

/**
 * ============================================================
 *  User / Customer / Staff / Manager
 * ============================================================
 *  Role hierarchy of the rental system.
 *
 *  Security model:
 *  - Passwords are NEVER stored in plain text. Each user gets a
 *    random 16-byte salt drawn from the OS CSPRNG; the stored value
 *    is PBKDF2-HMAC-SHA256(password, salt) (RFC 8018, built on the
 *    repo's own SHA-256 primitive), so identical passwords still
 *    produce different digests and every offline guess costs the
 *    full iteration count.
 *  - (v3.15.0) Stored hashes are self-describing:
 *        pbkdf2_sha256$600000$<64 hex chars>
 *    New hashes use 600,000 iterations — OWASP's 2023 guidance for
 *    PBKDF2-HMAC-SHA256. A legacy bare 64-hex digest (v3.4-v3.14) is
 *    read as 100,000 iterations and transparently re-hashed at the
 *    current count on the next successful login (needsRehash()).
 *  - After 3 failed login attempts the account is blocked and
 *    must be re-enabled by a Manager (or reset offline with
 *    `car_rental --reset-password <user>`).
 *
 *  Class roles:
 *    Customer -> has a monetary balance (rental charges and
 *                late penalties accumulate here).
 *    Staff    -> front-desk operations (deliver / return /
 *                maintenance). Behavior enforced by the CLI.
 *    Manager  -> fleet and account administration.
 * ============================================================
 */
class User
{
  public:
    User(const std::string &username, const std::string &role);
    virtual ~User() = default;

    // Users are owned by the HashTable; copying is disabled.
    User(const User &) = delete;
    User &operator=(const User &) = delete;

    const std::string &username() const { return username_; }
    virtual std::string role() const = 0; // polymorphic role tag
    bool isBlocked() const { return blocked_; }

    /* ---------------- Password handling ---------------- */

    /// Hash + store a new password with a fresh CSPRNG salt at the
    /// current iteration count.
    void setPassword(const std::string &plainPassword);

    /// The stored form for a password at the CURRENT iteration count:
    /// "pbkdf2_sha256$<iterations>$<hex>". Static so the CSV fixture
    /// tests can build rows exactly the way setPassword does.
    static std::string deriveHash(const std::string &salt, const std::string &plainPassword);

    /// Raw PBKDF2-HMAC-SHA256(password, salt, iterations), one 32-byte
    /// block, hex encoded — the primitive the known-answer tests pin.
    static std::string pbkdf2Hex(const std::string &salt, const std::string &plainPassword,
                                 int iterations);

    /// Production PBKDF2 iteration count (OWASP 2023, PBKDF2-HMAC-SHA256).
    static constexpr int DEFAULT_ITERATIONS = 600000;

    /// Iteration count new hashes are created with (DEFAULT_ITERATIONS
    /// unless a test lowered it).
    static int currentIterations();

    /// Test hook: lower the PBKDF2 iteration count so the suite's many
    /// login attempts stay fast under the sanitizers. Clamped to
    /// [1, 600000]; production code never calls it.
    static void setIterationsForTesting(int iterations);

    /// Constant-time comparison against the stored digest, using the
    /// iteration count recorded in it (legacy digests: 100,000).
    bool verifyPassword(const std::string &plainPassword) const;

    /// True when the stored hash is a legacy digest or uses a different
    /// iteration count than currentIterations() — the facade re-hashes
    /// on the next successful login. (v3.15.0)
    bool needsRehash() const;

    /* ---------------- Persistence (CSV round-trip) ---------------- */

    std::string salt() const { return salt_; }
    std::string passwordHash() const { return passwordHash_; }

    /// Rebuild internal state from a saved users.csv row.
    void restoreCredentials(const std::string &salt, const std::string &hash, bool blocked,
                            int failedLogins)
    {
        salt_ = salt;
        passwordHash_ = hash;
        blocked_ = blocked;
        failedLogins_ = failedLogins;
    }

    /* ---------------- Account state ---------------- */

    void block() { blocked_ = true; }
    void unblock()
    {
        blocked_ = false;
        failedLogins_ = 0;
    }

    int failedLogins() const { return failedLogins_; }
    void registerFailedLogin()
    {
        ++failedLogins_;
        if (failedLogins_ >= 3)
            blocked_ = true;
    }
    void resetFailedLogins() { failedLogins_ = 0; }

  protected:
    std::string username_;
    std::string role_;
    std::string salt_;
    std::string passwordHash_;
    bool blocked_;
    int failedLogins_;
};

class Customer : public User
{
  public:
    Customer(const std::string &username)
        : User(username, "Customer"), balance_(0.0), loyaltyPoints_(0), lifetimePoints_(0),
          completedRentals_(0)
    {
    }

    std::string role() const override { return "Customer"; }

    /// Amount the customer still owes (rentals + late penalties).
    double balance() const { return balance_; }
    void charge(double amount) { balance_ += amount; }
    void payBalance() { balance_ = 0.0; }
    void setBalance(double amount) { balance_ = amount; }

    /// Apply a loyalty redemption credit to the bill (clamped at 0,
    /// so a rounding hiccup can never make the balance negative).
    void creditBill(double amount)
    {
        balance_ -= amount;
        if (balance_ < 0.0)
            balance_ = 0.0;
    }

    /* ---------------- Loyalty program (v2.7.0) ----------------
     *  Rules live in Loyalty.h; this record only stores the three
     *  counters. The tier is always derived from lifetimePoints_.
     */

    /// Points available for redemption (lifetime minus redeemed).
    int loyaltyPoints() const { return loyaltyPoints_; }
    /// Never decremented — decides the tier.
    int lifetimePoints() const { return lifetimePoints_; }
    /// Returns processed for this customer so far.
    int completedRentals() const { return completedRentals_; }

    /// Earn path (facade, after a completed rental): credit points.
    /// Non-positive requests are ignored, so a zero invoice is a no-op.
    void awardLoyaltyPoints(int points)
    {
        if (points <= 0)
            return;
        loyaltyPoints_ += points;
        lifetimePoints_ += points;
    }

    /// Redeem path (facade, after validation): spend points.
    void deductLoyaltyPoints(int points) { loyaltyPoints_ -= points; }

    /// Bookkeeping for the completed-rentals counter.
    void recordCompletedRental() { ++completedRentals_; }

    /// Restore a saved users.csv row. Legacy rows (pre-2.7.0) carry
    /// no loyalty columns and default to all-zero.
    void restoreLoyalty(int points, int lifetime, int completedRentals)
    {
        loyaltyPoints_ = points;
        lifetimePoints_ = lifetime;
        completedRentals_ = completedRentals;
    }

    /* ---------------- Driving license (v3.12.0) ----------------
     *  Expiry as a date serial; 0 = never recorded. A RECORDED
     *  expiry is enforced at booking time (expired, or expiring
     *  before the planned return, refuses the booking). Customers
     *  without a recorded expiry keep the legacy, unchecked
     *  behaviour - old data files keep working unchanged.
     */
    int licenseExpiry() const { return licenseExpiry_; }
    void setLicenseExpiry(int serial) { licenseExpiry_ = serial; }

  private:
    double balance_;
    int loyaltyPoints_;
    int lifetimePoints_;
    int completedRentals_;
    int licenseExpiry_ = 0;
};

class Staff : public User
{
  public:
    Staff(const std::string &username) : User(username, "Staff") {}
    std::string role() const override { return "Staff"; }
};

class Manager : public User
{
  public:
    Manager(const std::string &username) : User(username, "Manager") {}
    std::string role() const override { return "Manager"; }
};

#endif // USER_H
