#ifndef RENTAL_MANAGER_H
#define RENTAL_MANAGER_H

#include <string>
#include <vector>

#include "../basic_structures/AVLTree.h"
#include "../basic_structures/DoublyLinkedList.h"
#include "../basic_structures/HashTable.h"
#include "AuditLog.h"
#include "Car.h"
#include "Loyalty.h"
#include "MonthlyReport.h"
#include "Permissions.h"
#include "Pricing.h"
#include "Recurring.h"
#include "RentalHistory.h"
#include "User.h"
#include "WaitlistEntry.h"

/**
 * ============================================================
 *  FleetStats
 * ============================================================
 *  Aggregate snapshot of the whole system, computed on demand by
 *  RentalManager::computeStats(). Printed by the manager's
 *  "Fleet statistics" screen and reused by the CSV report exporter,
 *  so the on-screen numbers and the exported file can never drift
 *  apart.
 * ============================================================
 */
struct FleetStats
{
    std::size_t totalCars = 0;
    std::size_t availableCars = 0;
    std::size_t reservedCars = 0;
    std::size_t rentedCars = 0;
    std::size_t maintenanceCars = 0;
    std::size_t activeBookings = 0; // queued reservations fleet-wide

    double grossIncome = 0.0;      // sum of the per-car income ledgers
    double maintenanceSpend = 0.0; // sum of maintenance costs
    double netRevenue = 0.0;       // grossIncome - maintenanceSpend

    /// Percentage of the fleet currently earning or promised
    /// (rented + reserved), 0..100; 0 when the fleet is empty.
    double utilization = 0.0;

    /// Name of the highest-earning car, "" when the fleet is empty
    /// or nothing has earned yet.
    std::string topEarner;
};

/// One row of the manager's user directory (v3.15.0).
struct UserSummary
{
    std::string username;
    std::string role; // Customer | Staff | Manager
    bool blocked = false;
    int failedLogins = 0;
    double balance = 0.0;                   // customers only
    LoyaltyTier tier = LoyaltyTier::Bronze; // customers only
    int licenseExpiry = 0;                  // customers only, 0 = not recorded
};

/// Everything the desk shows after a return (v3.15.0): the priced
/// invoice plus the loyalty outcome, captured by returnCar().
struct InvoiceSummary
{
    std::string carName;
    std::string customer;
    int startDate = 0; // booked window (serial days)
    int endDate = 0;
    int returnDate = 0; // actual return day
    int lateDays = 0;
    double dailyRate = 0.0;
    PriceBreakdown quote; // base, rates, discount, penalty, total
    int pointsEarned = 0;
    LoyaltyTier tierAfter = LoyaltyTier::Bronze;
};

/// Result of the driving-license check applied to every new
/// booking (v3.12.0). Customers without a recorded expiry are
/// always allowed (NotRecorded) - legacy data keeps booking.
enum class LicenseState
{
    NotRecorded,
    Valid,
    ExpiresDuringRental
};

/**
 * ============================================================
 *  LoadReport   (v3.15.0)
 * ============================================================
 *  What loadData() had to do to turn the files on disk into a
 *  consistent state. Before v3.15.0 a single malformed number threw
 *  std::invalid_argument out of the loader and the program died at
 *  every start; now rows whose identity is broken are skipped,
 *  damaged counters fall back to safe defaults, and every decision
 *  lands here so the console can say so instead of failing silently.
 *
 *  Because the next save rewrites the files WITHOUT the skipped
 *  rows, the loader first copies the untouched originals into
 *  `preservedCopy` (data/backups/load-repair-<timestamp>/) — nothing
 *  is ever lost without a copy.
 * ============================================================
 */
struct LoadReport
{
    std::size_t rowsSkipped = 0;       // rows that could not be loaded at all
    std::size_t fieldsRepaired = 0;    // fields replaced by a safe default
    std::vector<std::string> messages; // "users.csv:7: duplicate username 'ali' - row skipped"
    std::string preservedCopy;         // where the originals were copied ("" = not needed)

    bool clean() const { return rowsSkipped == 0 && fieldsRepaired == 0; }
};

/**
 * ============================================================
 *  RentalManager
 * ============================================================
 *  Facade that owns every entity of the system and exposes the
 *  business operations to the CLI.
 *
 *  Container layout (who owns what):
 *
 *    HashTable<string, User*>  userIndex_   OWNS all users
 *    AVLTree<string, Car*>     carIndex_    OWNS all cars
 *    DoublyLinkedList<string>  carOrder_    insertion-order names
 *        (kept so "view fleet" can show cars in the exact order
 *         the manager added them; the AVL index additionally
 *         offers a name-sorted view)
 *
 *    Car      owns its Reservation* queue
 *    Reservation points to Customer/Car but owns neither
 *
 *  This guarantees every heap allocation is released exactly
 *  once — the original implementation leaked cars, users,
 *  reservations and maintenance records, and dereferenced a
 *  null user pointer on login of unknown usernames (segfault).
 *
 *  Persistence: the whole state round-trips through CSV files in
 *  ./data (users.csv, cars.csv, reservations.csv, audit_log.csv,
 *  waitlist.csv). Customer rows in users.csv also carry the three
 *  loyalty counters since v2.7.0; pre-2.7.0 files still load.
 * ============================================================
 */
class RentalManager
{
  public:
    RentalManager();
    ~RentalManager();

    // The manager owns everything; copying is meaningless.
    RentalManager(const RentalManager &) = delete;
    RentalManager &operator=(const RentalManager &) = delete;

    /* ---------------- Account management ---------------- */

    /// Self-registration is limited to Customer accounts. Returns false
    /// when the username is taken or breaks the username rules, or the
    /// password breaks the password policy (see Validation.h: 8..128
    /// characters since v3.15.0). `errorOut` says which rule failed.
    bool registerCustomer(const std::string &username, const std::string &password,
                          std::string &errorOut);
    bool registerCustomer(const std::string &username, const std::string &password);

    /// Manager-only: create Staff or extra Manager accounts (same
    /// username and password rules as self-registration).
    bool registerStaffAccount(const std::string &username, const std::string &password,
                              const std::string &role /* Staff | Manager */, std::string &errorOut);
    bool registerStaffAccount(const std::string &username, const std::string &password,
                              const std::string &role /* Staff | Manager */);

    /// Null-safe login (the original crashed here on unknown usernames).
    /// Blocks the account automatically after 3 failed attempts.
    bool login(const std::string &username, const std::string &password);

    void logout();
    bool isLoggedIn() const;
    std::string currentUserRole() const;
    std::string currentUsername() const;

    /// Manager-only. Refuses an unknown user, the caller's own account
    /// and the last active Manager (v3.15.0) - either would lock the
    /// desk out of its own administration. `errorOut` says why.
    bool blockUser(const std::string &username, std::string &errorOut);
    bool blockUser(const std::string &username);   // returns false if refused
    bool unblockUser(const std::string &username); // returns false if absent
    bool userExists(const std::string &username) const;
    bool isUserBlocked(const std::string &username) const;

    /// (v3.15.0) The logged-in user changes their own password. The
    /// current password must verify (a wrong one counts as a failed
    /// login attempt toward the 3-strike lock), the new one must pass
    /// the policy and differ from the current. Audited as
    /// `password.changed`.
    bool changePassword(const std::string &currentPassword, const std::string &newPassword,
                        std::string &errorOut);

    /// (v3.15.0) Manager-only (MANAGE_USERS): give ANOTHER account a new
    /// password and lift its lock - the recovery path for a forgotten
    /// password, which used to require editing users.csv by hand.
    /// Audited as `password.reset`.
    bool resetUserPassword(const std::string &username, const std::string &newPassword,
                           std::string &errorOut);

    /// (v3.15.0) Offline recovery behind `car_rental --reset-password`:
    /// same as resetUserPassword but only allowed with NO active
    /// session - whoever can run the binary on the data folder could
    /// edit users.csv anyway. Rescues a desk whose last manager is
    /// locked out. Audited as `password.recovered`.
    bool recoverAccount(const std::string &username, const std::string &newPassword,
                        std::string &errorOut);

    /// (v3.15.0) Manager-only (MANAGE_USERS): every account with its
    /// role, lock state and - for customers - balance, tier and license,
    /// managers first, then staff, then customers, each username-sorted.
    std::vector<UserSummary> userDirectory() const;

    /* ---------------- Fleet management ---------------- */

    /// Takes ownership of the car (it is deleted when refused). Returns
    /// false on a duplicate name or when the name, brand or daily rate
    /// break the rules in Validation.h; `errorOut` says why.
    bool addCar(Car *car, std::string &errorOut);
    bool addCar(Car *car);

    Car *searchCar(const std::string &name);

    /// Read-only lookup for const callers such as the REST router,
    /// which works on a `const RentalManager &` so the network layer
    /// cannot mutate state even by accident (v3.15.0).
    const Car *findCar(const std::string &name) const;
    std::vector<Car *> findCarsByBrand(const std::string &brand) const;

    /// Cars that can be booked right now (status Available or
    /// Reserved), in the manager's insertion order.
    std::vector<Car *> findBookableCars() const;

    /// Cars renting for minPrice..maxPrice per day (both inclusive),
    /// sorted by daily rate ascending — the customer's "what fits my
    /// budget" query.
    std::vector<Car *> findCarsInPriceRange(double minPrice, double maxPrice) const;

    std::size_t fleetSize() const { return carOrder_.size(); }

    /// Cars in insertion order (manager's perspective).
    void forEachCar(const std::function<void(Car *)> &fn) const;

    /// Cars sorted by name via the AVL in-order traversal.
    void forEachCarSorted(const std::function<void(Car *)> &fn) const;

    /// Whole fleet ordered by daily rate ascending (name breaks ties),
    /// without disturbing the insertion-order view.
    void forEachCarByPrice(const std::function<void(Car *)> &fn) const;

    /// Case-insensitive keyword search across car names AND brands
    /// ("peugeot" finds every Peugeot, "206" finds the Peugeot 206).
    /// Matches come back in the manager's insertion order; an empty
    /// keyword matches nothing, so a blank prompt never dumps the fleet.
    std::vector<Car *> searchFleet(const std::string &keyword) const;

    /// Cars that can be booked for [start..end] RIGHT NOW: bookable
    /// status AND no queued booking overlaps the range, in the
    /// manager's insertion order. Invalid ranges match nothing —
    /// the caller is told why the fleet looks empty.  (v2.6.0)
    std::vector<Car *> findAvailableCars(int start, int end) const;

    bool sendToMaintenance(const std::string &carName);
    bool finishMaintenance(const std::string &carName);

    /// (v3.15.0) Manager-only (MANAGE_FLEET): change a car's daily rate.
    /// Invoices are priced at return time, so queued and running rentals
    /// are billed at the new rate. Audited as `car.repriced`.
    bool updateCarPrice(const std::string &carName, double newRate, std::string &errorOut);

    /// (v3.15.0) Manager-only (MANAGE_FLEET): take a car out of the
    /// fleet for good. Refused while it is rented or still has queued
    /// bookings; waitlisted wishes for it are withdrawn (their count is
    /// in `withdrawnWishesOut`). Completed rentals stay in the history
    /// ledger, so monthly reports keep the car's revenue. Audited as
    /// `car.retired`.
    bool retireCar(const std::string &carName, std::string &errorOut,
                   std::size_t &withdrawnWishesOut);

    /* ---------------- Customer operations ---------------- */

    /// Double-booking-safe reservation for the logged-in customer.
    /// Returns false when the car is unknown, under maintenance, the
    /// range is invalid, or the dates overlap another booking.
    bool makeReservation(const std::string &carName, int startDate, int endDate,
                         std::string &errorOut);

    /// Book a RECURRING series (v3.0.0): `times` occurrences of the
    /// same car and duration, pickups spaced by `plan` (weekly /
    /// biweekly / monthly). The whole series is created atomically —
    /// when ANY occurrence would overlap an existing booking (or the
    /// series would collide with itself), nothing is booked and
    /// errorOut says why. On success `seriesIdOut` carries the series
    /// tag every occurrence shares (also stamped on the audit trail),
    /// so the customer can cancel the rest in one action.
    bool makeRecurringReservation(const std::string &carName, int startDate, int endDate,
                                  RecurrencePlan plan, int times, int &seriesIdOut,
                                  std::string &errorOut);

    /// Cancel every still-queued booking the LOGGED-IN customer holds
    /// in series `seriesId`, across the whole fleet (v3.0.0). An
    /// occurrence already handed over (rented) or already returned
    /// is untouched — you cannot un-drive a car. Returns the number
    /// of bookings removed; zero means there was nothing to cancel
    /// (unknown series, nothing left queued, or not the caller's).
    int cancelRecurringSeries(int seriesId, std::string &errorOut);

    /// (v3.15.0) Cancel ONE still-queued booking of the logged-in
    /// customer (before, only whole recurring series could be
    /// cancelled, although the reminder screen promised otherwise). The
    /// booking that is out right now cannot be cancelled. The freed
    /// window is offered to the waitlist at once. Audited as
    /// `reservation.cancelled`.
    bool cancelReservation(int reservationId, std::string &errorOut);

    /// All bookings of the logged-in customer across the whole fleet.
    std::vector<Reservation *> myReservations() const;

    /// (v3.1.0) The logged-in customer's queued pickups that land
    /// within `horizonDays` of `today`, soonest first — the raw
    /// material of the reminder screens. The booking that is out
    /// right now (delivered, not yet returned) never reminds; its
    /// later series occurrences do. Non-customers hold no pickups.
    std::vector<PickupReminder> upcomingPickups(int horizonDays, int today) const;

    /// (v3.15.0) The front desk's view of the same reminders: every
    /// queued pickup fleet-wide within `horizonDays` of `today`,
    /// soonest first (car name breaks ties). The booking that is out
    /// right now is excluded. Gated by HANDLE_DELIVERIES; the REST
    /// /pickups endpoint uses it - before, it called the customer-only
    /// view without a session and always answered an empty list.
    std::vector<PickupReminder> upcomingPickupsFleet(int horizonDays, int today) const;

    /// (v3.2.0) Move one of the logged-in customer's still-queued
    /// bookings to a new window: the booking is lifted out of the
    /// schedule first so its old slot cannot stand in the way of
    /// its own new dates, and a refusal leaves it untouched. The
    /// pickup must not have happened yet and the new pickup must
    /// land today or later; the booking that is OUT right now
    /// cannot move — it was already handed over. The id and the
    /// arrival order stay, only the dates change, and the move is
    /// stamped on the audit trail as `reservation.moved`.
    bool rescheduleReservation(int reservationId, int newStart, int newEnd, int today,
                               std::string &errorOut);

    /// (v3.2.0) Move every still-queued occurrence of a series at
    /// once: the next pickup lands on `newNextStart` and the rest
    /// keep their plan spacing (one shared shift). Atomic — when
    /// ANY shifted occurrence would clash, NOTHING moves and
    /// errorOut says which one. An occurrence already handed over
    /// stays put; the remaining ones move relative to the earliest
    /// one still queued. Returns the number of bookings moved;
    /// zero with the reason in `errorOut`.
    int rescheduleSeries(int seriesId, int newNextStart, int today, std::string &errorOut);

    /// Extend the customer's active rental by 1..365 days. Fails when
    /// the car is not currently rented by them, when the extension
    /// would overlap another customer's booking (v3.15.0: a booking
    /// months later no longer blocks a one-day extension), or when the
    /// license would expire first. Audited as `rental.renewed`.
    bool renewRental(const std::string &carName, int extraDays, std::string &errorOut);

    /// Longest single extension renewRental() accepts.
    static constexpr int MAX_RENEWAL_DAYS = 365;

    /// Pay off the logged-in customer's balance. Returns the paid amount
    /// (-1 when the user is not a customer).
    double payBill();

    double currentCustomerBalance() const;

    /* ---------------- Waitlist (v2.6.0) ---------------- */

    /// File the logged-in customer into the car's waitlist for
    /// [startDate..endDate]. Refused when the car is unknown, the
    /// range is invalid, the car is directly bookable for the range
    /// ("make a reservation instead") or the customer already waits
    /// for an overlapping range on the same car.
    bool joinWaitlist(const std::string &carName, int startDate, int endDate,
                      std::string &errorOut);

    /// Withdraw every wish the logged-in customer filed for this
    /// car. False when there is nothing to withdraw.
    bool leaveWaitlist(const std::string &carName, std::string &errorOut);

    /// The logged-in customer's wishes across the whole fleet,
    /// earliest desired pickup first.
    std::vector<WaitlistEntry *> myWaitlist() const;

    /// Front-desk action (HANDLE_DELIVERIES permission): book the
    /// best-fitting waitlisted wish of a car right now. Fails when
    /// no queued wish fits the schedule yet. `customerOut` names the
    /// customer who got the booking (v3.15.0 - the console used to
    /// print whoever held the car's EARLIEST booking instead).
    bool serveWaitlist(const std::string &carName, std::string &errorOut, std::string &customerOut);
    bool serveWaitlist(const std::string &carName, std::string &errorOut);

    /// Customers currently waiting fleet-wide (stats + dashboard).
    std::size_t totalWaitlisted() const;

    /* ---------------- Loyalty program (v2.7.0) ----------------
     *  Rules live in Loyalty.h; the facade owns the three moments
     *  that touch state: points are EARNED when a return closes a
     *  rental, SPENT when a customer redeems them against their
     *  bill, and COUNTED here for the manager's program overview.
     */

    /// The logged-in customer's standing (zero profile for
    /// staff / manager sessions and before login).
    LoyaltyProfile myLoyalty() const;

    /// Turn points into a bill credit: 10 points = 1.00, minimum
    /// 50, whole currency only, never more than the outstanding
    /// bill (points are spent, not cashed out). Returns the credited
    /// amount, or -1.0 with the reason in `errorOut`.
    double redeemPoints(int points, std::string &errorOut);

    /// The rank-up notice of the MOST RECENT processed return:
    /// "parisa crossed into Silver", empty when that return did
    /// not cross a threshold. Promotions also land in the audit
    /// trail as `loyalty.rankup` entries.          (v2.9.0)
    std::string lastLoyaltyRankUp() const { return lastRankUp_; }

    /// The full invoice of the MOST RECENT processed return (v3.15.0),
    /// for the staff screen - the desk used to see only "Return
    /// processed" without the amount it had just charged.
    const InvoiceSummary &lastInvoice() const { return lastInvoice_; }

    /// The discount note of the MOST RECENT processed return:
    /// "27.00 off (3% long rental)", empty when nothing was
    /// discounted (short one-off rental at Bronze). The amount
    /// also lands in the audit trail as `discount.applied`.
    ///                                     (v3.0.0)
    std::string lastDiscountNote() const { return lastDiscountNote_; }

    /// The append-only ledger of completed rentals — every
    /// processed return appends one record with the full invoice
    /// breakdown. Round-trips through data/rental_history.csv.
    ///                                     (v3.0.0)
    const RentalHistory &history() const { return history_; }

    /// The manager's monthly report for `year`-`month` (1..12):
    /// rentals completed, revenue booked, discounts and late fees,
    /// per-car revenue, returns per day. Gated by VIEW_ANALYTICS
    /// like the rest of the dashboards; an invalid month reads as
    /// all-zero.                              (v3.0.0)
    MonthlyReport monthlyReport(int year, int month) const;

    /// Write the monthly report to `path` as CSV (summary, per-car
    /// and per-day sections). Missing parent directories are
    /// created. Permission: EXPORT_REPORTS.  (v3.0.0)
    bool exportMonthlyReport(int year, int month, const std::string &path,
                             std::string &errorOut) const;

    /// Program snapshot for the manager screen: members per tier,
    /// outstanding points and their credit liability, top member.
    /// Gated by VIEW_ANALYTICS, like the rest of the dashboards.
    LoyaltyOverview loyaltyOverview() const;

    /// The same snapshot WITHOUT the permission gate — the pure
    /// computation behind loyaltyOverview(). The JSON report builds
    /// its loyalty section from this the way computeStats feeds the
    /// stats block, so the file and the manager screen can never
    /// drift apart. Export callers are permission-checked upstream
    /// by the CLI menu that offers the report.        (v2.8.0)
    LoyaltyOverview computeLoyaltyOverview() const;

    /// Every customer in username order (deterministic — the
    /// HashTable walk order is not), for the report's per-member
    /// loyalty rows. Staff and manager sessions are skipped.
    void forEachCustomerSorted(const std::function<void(const Customer *)> &fn) const;

    /* ---------------- Compliance & fleet service (v3.12.0) ---------------- */

    /// Pure license check shared by every booking path: a recorded
    /// expiry BEFORE the planned return refuses the booking.
    static LicenseState checkLicense(int expirySerial, int endDate);

    /// Manager-only (MANAGE_USERS): record or replace a customer's
    /// license expiry. Audited as `license.recorded`.
    bool setCustomerLicenseExpiry(const std::string &username, int expirySerial,
                                  std::string &errorOut);

    /// Customers whose recorded license is expired or expires within
    /// `horizonDays` of `today`, soonest expiry first.
    std::vector<const Customer *> customersWithExpiringLicenses(int today, int horizonDays) const;

    /// Front-desk action (SEND_MAINTENANCE): advance a car's odometer
    /// and optionally mark the service done in the same step. Audited
    /// as `service.odometer` / `service.done`.
    bool recordOdometer(const std::string &carName, int km, bool markServiced,
                        std::string &errorOut);

    /// Cars with at least one odometer reading, most urgent first:
    /// overdue before due, smaller kmToService first.
    std::vector<Car *> serviceDueFleet() const;

    /// Copy the CSV state files into `backupDir` (created on demand).
    /// Returns false when no data file could be copied. Audited as
    /// `data.backup`.
    bool backupDataFiles(const std::string &dataDir, const std::string &backupDir,
                         std::string &errorOut) const;

    /* ---------------- Staff operations ---------------- */

    /// Hand the car over to the customer holding the earliest booking.
    bool deliverCar(const std::string &carName, std::string &errorOut);

    /// Process a return: computes duration charge + late penalty in one
    /// place (the original added income TWICE — once on booking, once on
    /// return — inflating every report).
    bool returnCar(const std::string &carName, int actualReturnDay, std::string &errorOut);

    bool recordMaintenance(const std::string &carName, const std::string &date,
                           const std::string &description, double cost, std::string &errorOut);

    /// Per-car revenue + maintenance costs + grand totals.
    void printIncomeReport() const;

    /* ---------------- Reporting ---------------- */

    /// One-pass snapshot of fleet composition, bookings and money.
    /// Never throws, never depends on login state.
    FleetStats computeStats() const;

    /// Write the whole fleet to `path` as CSV (header + one row per
    /// car, sorted by name). Missing parent directories are created;
    /// returns false when the file cannot be opened for writing.
    bool exportFleetReport(const std::string &path) const;

    /// Write every live reservation to `path` as CSV, ordered by start
    /// date (reservation id breaks ties — the per-car heaps are not
    /// ordered views). Missing parent directories are created.
    bool exportBookingReport(const std::string &path) const;

    /// Write the loyalty program to `path` as CSV: header + one
    /// username-sorted row per customer (derived tier, spendable vs
    /// lifetime points, completed rentals, distance to the next
    /// rank). Missing parent directories are created.
    /// Permission: EXPORT_REPORTS.                  (v2.9.0)
    bool exportLoyaltyReport(const std::string &path) const;

    /* ---------------- Audit trail (v2.5.0) ---------------- */

    /// Append-only trail of privileged actions, permission denials
    /// and login events (oldest first). The facade records the
    /// entries itself — feature code cannot forget to log — and
    /// the trail round-trips through data/audit_log.csv. Raw access
    /// for the programmatic lane (exports, REST, autosave).
    const AuditLog &auditLog() const { return auditLog_; }

    /// The newest `n` entries for an interactive viewer - gated by
    /// VIEW_AUDIT_LOG (v3.15.0: the permission existed in the matrix
    /// but nothing checked it). Empty, and audited, when denied.
    std::vector<AuditEntry> recentAuditEntries(std::size_t n) const;

    /* ---------------- Permissions (v2.5.0) ---------------- */

    /// Does the LOGGED-IN user hold `p`? False when nobody is
    /// logged in — the matrix governs interactive sessions.
    bool hasPermission(Permission p) const;

    /* ---------------- Persistence ---------------- */

    /// Write every state file under `dataDir`: users, cars,
    /// reservations, waitlist, maintenance, audit_log and
    /// rental_history (.csv). Each file is replaced atomically (temp
    /// file + rename) and every write is verified, so a crash or a
    /// full disk can no longer leave a truncated file behind; false —
    /// with the reason in `errorOut` — when any file failed.
    bool saveData(const std::string &dataDir, std::string &errorOut) const;
    bool saveData(const std::string &dataDir = "data") const;

    /// Load a previously saved state (users -> cars -> reservations ->
    /// waitlist -> maintenance). Returns false when users.csv does not
    /// exist yet. Never throws on malformed content: see LoadReport.
    bool loadData(const std::string &dataDir = "data");

    /// What the most recent loadData() skipped or repaired.
    const LoadReport &lastLoadReport() const { return loadReport_; }

    /// One-time demo fleet + accounts so a fresh clone is instantly usable.
    void seedDemoData();

    bool hasDataOnDisk(const std::string &dataDir = "data") const;

  private:
    // ---- containers & ownership ----
    HashTable<std::string, User *> userIndex_;
    AVLTree<std::string, Car *> carIndex_;
    DoublyLinkedList<std::string> carOrder_;

    User *currentUser_;
    int reservationCounter_;
    int waitlistCounter_; // global join order, survives save/load
    int seriesCounter_;   // recurring series tag, survives save/load (v3.0.0)

    // Audit writes also happen from const methods (exports, save),
    // so the trail is a mutable side-ledger.
    mutable AuditLog auditLog_;

    // Rank-up notice of the most recent processed return, cleared
    // on every return that does not cross a threshold. (v2.9.0)
    std::string lastRankUp_;

    // Discount note of the most recent processed return, cleared
    // on every return that earns no discount.      (v3.0.0)
    std::string lastDiscountNote_;

    // Append-only ledger of completed rentals (v3.0.0). Feeds the
    // manager's monthly report; round-trips through
    // data/rental_history.csv.
    RentalHistory history_;

    // Outcome of the most recent loadData() (v3.15.0).
    LoadReport loadReport_;

    // Invoice of the most recent processed return (v3.15.0).
    InvoiceSummary lastInvoice_;

    // ---- internal helpers ----
    Customer *asCustomer() const; // logged-in user as Customer (or null)
    void clearAll();

    /// Record one audit entry stamped with today's ISO date and the
    /// logged-in username ("?" when no session is active).
    void audit(const std::string &action, const std::string &detail, bool allowed = true) const;

    /// Permission gate for manager-exclusive calls: passes through
    /// when no session is active (programmatic use: scripts, tests,
    /// seeding), otherwise checks the role matrix and records a
    /// denial in the audit trail. Returns true when allowed.
    bool permitted(Permission p, const std::string &action) const;

    /// Turn a waitlisted wish into a real booking (new reservation
    /// id, heap insert). Returns the booking so the caller can
    /// audit it; the wish itself is consumed and freed.
    Reservation *bookWaitlistEntry(Car *car, WaitlistEntry *entry);

    /// Create ONE validated booking (id, heap insert) — the shared
    /// tail of makeReservation() and makeRecurringReservation(),
    /// so both paths audit and schedule identically.
    Reservation *createBooking(Customer *customer, Car *car, int startDate, int endDate);

    /// Human-readable refusal for a booking whose license does not
    /// outlast the planned return (v3.12.0).
    static std::string licenseRefusalText(const Customer &customer, int endDate);

    /// Auto-book the best-fitting wish after a car freed up (a
    /// return was processed, maintenance finished). Silent no-op
    /// when nothing fits or the car is under maintenance.
    void tryPromoteWaitlist(Car *car);

    // Classic polynomial rolling hash (base 31) used for username indexing.
    static std::size_t stringHash(const std::string &key);

    /// Managers whose accounts are not blocked.
    std::size_t activeManagerCount() const;

    /// Shared tail of resetUserPassword() / recoverAccount().
    bool setNewPassword(User *user, const std::string &newPassword, const std::string &action,
                        const std::string &note, std::string &errorOut);

    /// After bookings were removed from a car: Available / Reserved
    /// follow the queue again (a car that is out stays Rented).
    static void refreshAfterRemoval(Car *car);

    /* ---- persistence helpers (v3.15.0) ---- */
    void loadUsers(const std::string &path);
    void loadCars(const std::string &path);
    void loadReservations(const std::string &path);
    void loadWaitlist(const std::string &path);
    void loadMaintenance(const std::string &path);
    void reconcileCarStatuses();
    void noteLoadProblem(const std::string &file, std::size_t line, const std::string &what,
                         bool rowSkipped);
};

/// The state files under data/, in save order. Shared by saveData(),
/// the backup command and the browser build's storage mirror.
extern const char *const kStateFiles[7];

#endif // RENTAL_MANAGER_H
