#include "RentalManager.h"
#include "I18n.h"

#include "AtomicFile.h"
#include "Csv.h"
#include "Date.h"
#include "Validation.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>

const char *const kStateFiles[7] = {"users.csv",         "cars.csv",        "reservations.csv",
                                    "waitlist.csv",      "maintenance.csv", "audit_log.csv",
                                    "rental_history.csv"};

/* ============================================================
 *  Construction / destruction
 * ============================================================ */

RentalManager::RentalManager()
    : userIndex_(&RentalManager::stringHash, /*ownsValues=*/true), carIndex_(/*ownsValues=*/true),
      currentUser_(nullptr), reservationCounter_(0), waitlistCounter_(0), seriesCounter_(0)
{
}

RentalManager::~RentalManager()
{
    clearAll();
}

void RentalManager::clearAll()
{
    // HashTable deletes users, AVL deletes cars, and each Car's
    // destructor deletes its reservations -> every allocation is
    // freed exactly once.
    carIndex_.clear();
    userIndex_.clear();
    carOrder_.clear();
    history_.clear();
    auditLog_.clear();
    currentUser_ = nullptr;
    reservationCounter_ = 0;
    waitlistCounter_ = 0;
    seriesCounter_ = 0;
    lastRankUp_.clear();
    lastDiscountNote_.clear();
}

/* ============================================================
 *  Helpers
 * ============================================================ */

std::size_t RentalManager::stringHash(const std::string &key)
{
    // Classic polynomial rolling hash: h = h*31 + c  (as used in Java).
    std::size_t h = 0;
    for (unsigned char c : key)
        h = h * 31 + c;
    return h;
}

Customer *RentalManager::asCustomer() const
{
    if (!currentUser_ || currentUser_->role() != "Customer")
        return nullptr;
    return static_cast<Customer *>(currentUser_);
}

/* ============================================================
 *  Audit trail
 * ============================================================ */

void RentalManager::audit(const std::string &action, const std::string &detail, bool allowed) const
{
    auditLog_.record(Date::toISO(Date::todaySerial()),
                     currentUser_ ? currentUser_->username() : std::string("?"), action, detail,
                     allowed);
}

std::vector<AuditEntry> RentalManager::recentAuditEntries(std::size_t n) const
{
    if (!permitted(Permission::VIEW_AUDIT_LOG, "audit.view"))
        return {};
    return auditLog_.recent(n);
}

bool RentalManager::hasPermission(Permission p) const
{
    return currentUser_ && roleHasPermission(currentUser_->role(), p);
}

bool RentalManager::permitted(Permission p, const std::string &action) const
{
    // Programmatic calls with no interactive session (scripts, tests,
    // demo seeding) keep working — the matrix governs logged-in users.
    if (!currentUser_ || roleHasPermission(currentUser_->role(), p))
        return true;
    audit(action, std::string("denied: needs ") + permissionName(p), false);
    return false;
}

/// Lowercased copy used by the keyword search (ASCII only — car names
/// and brands are Latin by contract, see docs/DATA_FORMATS.md).
static std::string toLowerCopy(const std::string &text)
{
    std::string out = text;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

/* ============================================================
 *  Account management
 * ============================================================ */

bool RentalManager::registerCustomer(const std::string &username, const std::string &password,
                                     std::string &errorOut)
{
    if (!validation::isValidUsername(username, errorOut) ||
        !validation::isValidPassword(password, errorOut))
        return false;
    if (userIndex_.contains(username))
    {
        errorOut = "Username already taken.";
        return false;
    }

    Customer *user = new Customer(username);
    user->setPassword(password);
    userIndex_.insert(username, user);
    audit("customer.registered", username);
    return true;
}

bool RentalManager::registerCustomer(const std::string &username, const std::string &password)
{
    std::string ignored;
    return registerCustomer(username, password, ignored);
}

bool RentalManager::registerStaffAccount(const std::string &username, const std::string &password,
                                         const std::string &role, std::string &errorOut)
{
    if (!permitted(Permission::MANAGE_USERS, "user.created"))
    {
        errorOut = "Only managers can create staff accounts.";
        return false;
    }
    if (role != "Staff" && role != "Manager")
    {
        errorOut = "Role must be Staff or Manager.";
        return false;
    }
    if (!validation::isValidUsername(username, errorOut) ||
        !validation::isValidPassword(password, errorOut))
        return false;
    if (userIndex_.contains(username))
    {
        errorOut = "Username already taken.";
        return false;
    }

    User *user = (role == "Staff") ? static_cast<User *>(new Staff(username))
                                   : static_cast<User *>(new Manager(username));
    user->setPassword(password);
    userIndex_.insert(username, user);
    audit("user.created", role + " " + username);
    return true;
}

bool RentalManager::registerStaffAccount(const std::string &username, const std::string &password,
                                         const std::string &role)
{
    std::string ignored;
    return registerStaffAccount(username, password, role, ignored);
}

bool RentalManager::login(const std::string &username, const std::string &password)
{
    User **slot = userIndex_.find(username);
    if (!slot) // FIX: original dereferenced null here and segfaulted
    {
        // (v3.15.0) Spend the same PBKDF2 work a real account costs, so
        // the response time does not reveal which usernames exist.
        (void)User::deriveHash("0000000000000000000000000000dead", password);
        audit("login.failed", username + " (unknown user)", false);
        return false;
    }

    User *user = *slot;
    if (user->isBlocked())
    {
        audit("login.denied", username + " (account blocked)", false);
        return false;
    }

    if (!user->verifyPassword(password))
    {
        user->registerFailedLogin(); // 3 strikes -> account blocked
        audit("login.failed", username, false);
        if (user->isBlocked())
            audit("account.autoblock", username + " after 3 failed logins", false);
        return false;
    }

    user->resetFailedLogins();
    currentUser_ = user;
    audit("login.ok", user->role());

    // (v3.15.0) Legacy digests (100,000 iterations, v3.4-v3.14) and any
    // hash below the current count are upgraded while the plain password
    // is at hand - the only moment that is possible.
    if (user->needsRehash())
    {
        user->setPassword(password);
        audit("password.upgraded", user->username() + " -> " +
                                       std::to_string(User::currentIterations()) +
                                       " PBKDF2 iterations");
    }
    return true;
}

void RentalManager::logout()
{
    currentUser_ = nullptr;
}

bool RentalManager::isLoggedIn() const
{
    return currentUser_ != nullptr;
}

std::string RentalManager::currentUserRole() const
{
    return currentUser_ ? currentUser_->role() : "";
}

std::string RentalManager::currentUsername() const
{
    return currentUser_ ? currentUser_->username() : "";
}

std::size_t RentalManager::activeManagerCount() const
{
    std::size_t managers = 0;
    userIndex_.forEach(
        [&](const std::string &, User *u)
        {
            if (u->role() == "Manager" && !u->isBlocked())
                ++managers;
        });
    return managers;
}

bool RentalManager::blockUser(const std::string &username, std::string &errorOut)
{
    if (!permitted(Permission::MANAGE_USERS, "user.blocked"))
    {
        errorOut = "Only managers can block accounts.";
        return false;
    }
    User **slot = userIndex_.find(username);
    if (!slot)
    {
        errorOut = "No such user.";
        return false;
    }
    if (*slot == currentUser_)
    {
        errorOut = "You cannot block your own account.";
        return false;
    }
    if ((*slot)->role() == "Manager" && !(*slot)->isBlocked() && activeManagerCount() <= 1)
    {
        errorOut = "Refused: that is the last active manager account.";
        return false;
    }
    (*slot)->block();
    audit("user.blocked", username);
    return true;
}

bool RentalManager::blockUser(const std::string &username)
{
    std::string ignored;
    return blockUser(username, ignored);
}

bool RentalManager::unblockUser(const std::string &username)
{
    if (!permitted(Permission::MANAGE_USERS, "user.unblocked"))
        return false;
    User **slot = userIndex_.find(username);
    if (!slot)
        return false;
    (*slot)->unblock();
    audit("user.unblocked", username);
    return true;
}

bool RentalManager::userExists(const std::string &username) const
{
    return userIndex_.contains(username);
}

bool RentalManager::isUserBlocked(const std::string &username) const
{
    User *const *slot = userIndex_.find(username);
    return slot && (*slot)->isBlocked();
}

/* ============================================================
 *  Passwords & the user directory (v3.15.0)
 * ============================================================ */

bool RentalManager::changePassword(const std::string &currentPassword,
                                   const std::string &newPassword, std::string &errorOut)
{
    User *user = currentUser_;
    if (!user)
    {
        errorOut = "Log in first.";
        return false;
    }
    if (!user->verifyPassword(currentPassword))
    {
        // Same brute-force guard as the login screen: an unattended
        // session must not become an unlimited password oracle.
        user->registerFailedLogin();
        audit("password.change", "wrong current password", false);
        if (user->isBlocked())
        {
            audit("account.autoblock", user->username() + " after 3 failed attempts", false);
            currentUser_ = nullptr;
            errorOut =
                "Wrong current password - the account is now locked; a manager can unlock it.";
            return false;
        }
        errorOut = "The current password is wrong.";
        return false;
    }
    if (!validation::isValidPassword(newPassword, errorOut))
        return false;
    if (newPassword == currentPassword)
    {
        errorOut = "The new password must differ from the current one.";
        return false;
    }
    user->resetFailedLogins();
    user->setPassword(newPassword);
    audit("password.changed", user->username());
    return true;
}

bool RentalManager::setNewPassword(User *user, const std::string &newPassword,
                                   const std::string &action, const std::string &note,
                                   std::string &errorOut)
{
    if (!validation::isValidPassword(newPassword, errorOut))
        return false;
    user->setPassword(newPassword);
    const bool wasBlocked = user->isBlocked();
    user->unblock(); // also clears the failed-login counter
    audit(action, user->username() + note + (wasBlocked ? " (account unlocked)" : ""));
    return true;
}

bool RentalManager::resetUserPassword(const std::string &username, const std::string &newPassword,
                                      std::string &errorOut)
{
    if (!permitted(Permission::MANAGE_USERS, "password.reset"))
    {
        errorOut = "Only managers can reset passwords.";
        return false;
    }
    User **slot = userIndex_.find(username);
    if (!slot)
    {
        errorOut = "No such user.";
        return false;
    }
    if (*slot == currentUser_)
    {
        errorOut = "Use 'Change my password' for your own account.";
        return false;
    }
    return setNewPassword(*slot, newPassword, "password.reset", "", errorOut);
}

bool RentalManager::recoverAccount(const std::string &username, const std::string &newPassword,
                                   std::string &errorOut)
{
    if (currentUser_)
    {
        errorOut = "Recovery runs offline only - log out first.";
        return false;
    }
    User **slot = userIndex_.find(username);
    if (!slot)
    {
        errorOut = "No such user.";
        return false;
    }
    return setNewPassword(*slot, newPassword, "password.recovered", " (offline --reset-password)",
                          errorOut);
}

std::vector<UserSummary> RentalManager::userDirectory() const
{
    std::vector<UserSummary> rows;
    if (!permitted(Permission::MANAGE_USERS, "user.directory"))
        return rows;
    userIndex_.forEach(
        [&](const std::string &, User *u)
        {
            UserSummary row;
            row.username = u->username();
            row.role = u->role();
            row.blocked = u->isBlocked();
            row.failedLogins = u->failedLogins();
            if (u->role() == "Customer")
            {
                const Customer *c = static_cast<const Customer *>(u);
                row.balance = c->balance();
                row.tier = tierForLifetimePoints(c->lifetimePoints());
                row.licenseExpiry = c->licenseExpiry();
            }
            rows.push_back(row);
        });
    auto rank = [](const std::string &role)
    {
        return role == "Manager" ? 0 : role == "Staff" ? 1 : 2;
    };
    std::sort(rows.begin(), rows.end(),
              [&](const UserSummary &a, const UserSummary &b)
              {
                  if (rank(a.role) != rank(b.role))
                      return rank(a.role) < rank(b.role);
                  return a.username < b.username;
              });
    return rows;
}

/* ============================================================
 *  Fleet management
 * ============================================================ */

bool RentalManager::addCar(Car *car, std::string &errorOut)
{
    if (!car)
    {
        errorOut = "No car given.";
        return false;
    }
    if (!permitted(Permission::MANAGE_FLEET, "car.added"))
    {
        errorOut = "Only managers can add cars.";
        delete car; // ownership was handed over - refuse without leaking
        return false;
    }
    const bool valid = validation::isValidLabel(car->name(), "Car name", errorOut) &&
                       validation::isValidLabel(car->brand(), "Brand", errorOut) &&
                       validation::isValidDailyRate(car->pricePerDay(), errorOut);
    if (valid && carIndex_.contains(car->name()))
        errorOut = "A car with this name already exists.";
    if (!valid || carIndex_.contains(car->name()))
    {
        delete car; // refuse without leaking
        return false;
    }
    carIndex_.insert(car->name(), car);
    carOrder_.pushBack(car->name());
    audit("car.added", car->name());
    return true;
}

bool RentalManager::addCar(Car *car)
{
    std::string ignored;
    return addCar(car, ignored);
}

Car *RentalManager::searchCar(const std::string &name)
{
    Car **slot = carIndex_.find(name);
    return slot ? *slot : nullptr;
}

const Car *RentalManager::findCar(const std::string &name) const
{
    Car *const *slot = carIndex_.find(name);
    return slot ? *slot : nullptr;
}

std::vector<Car *> RentalManager::findCarsByBrand(const std::string &brand) const
{
    std::vector<Car *> matches;
    carIndex_.inOrderForEach(
        [&](const std::string &, Car *car)
        {
            if (car->brand() == brand)
                matches.push_back(car);
        });
    return matches;
}

void RentalManager::forEachCar(const std::function<void(Car *)> &fn) const
{
    carOrder_.forEach(
        [&](const std::string &name)
        {
            const Car *const *slot = carIndex_.find(name);
            if (slot)
                fn(const_cast<Car *>(*slot));
        });
}

void RentalManager::forEachCarSorted(const std::function<void(Car *)> &fn) const
{
    carIndex_.inOrderForEach([&](const std::string &, Car *car) { fn(car); });
}

std::vector<Car *> RentalManager::findBookableCars() const
{
    std::vector<Car *> out;
    forEachCar(
        [&](Car *car)
        {
            if (car->isAvailableForBooking())
                out.push_back(car);
        });
    return out;
}

std::vector<Car *> RentalManager::findCarsInPriceRange(double minPrice, double maxPrice) const
{
    std::vector<Car *> out;
    carIndex_.inOrderForEach(
        [&](const std::string &, Car *car)
        {
            double rate = car->pricePerDay();
            if (rate >= minPrice && rate <= maxPrice)
                out.push_back(car);
        });
    std::sort(out.begin(), out.end(),
              [](const Car *a, const Car *b)
              {
                  if (a->pricePerDay() != b->pricePerDay())
                      return a->pricePerDay() < b->pricePerDay();
                  return a->name() < b->name();
              });
    return out;
}

void RentalManager::forEachCarByPrice(const std::function<void(Car *)> &fn) const
{
    std::vector<Car *> fleet;
    carIndex_.inOrderForEach([&](const std::string &, Car *car) { fleet.push_back(car); });
    std::sort(fleet.begin(), fleet.end(),
              [](const Car *a, const Car *b)
              {
                  if (a->pricePerDay() != b->pricePerDay())
                      return a->pricePerDay() < b->pricePerDay();
                  return a->name() < b->name();
              });
    for (Car *car : fleet)
        fn(car);
}

std::vector<Car *> RentalManager::searchFleet(const std::string &keyword) const
{
    std::vector<Car *> matches;
    const std::string needle = toLowerCopy(keyword);
    if (needle.empty())
        return matches;

    forEachCar(
        [&](Car *car)
        {
            if (toLowerCopy(car->name()).find(needle) != std::string::npos ||
                toLowerCopy(car->brand()).find(needle) != std::string::npos)
                matches.push_back(car);
        });
    return matches;
}

std::vector<Car *> RentalManager::findAvailableCars(int start, int end) const
{
    std::vector<Car *> out;
    if (start < Date::MIN_SERIAL || start > end)
        return out; // invalid window matches nothing

    forEachCar(
        [&](Car *car)
        {
            if (car->isAvailableForBooking() && !car->hasOverlap(start, end))
                out.push_back(car);
        });
    return out;
}

void RentalManager::refreshAfterRemoval(Car *car)
{
    if (car->status() == CarStatus::Available || car->status() == CarStatus::Reserved)
        car->refreshStatus();
}

bool RentalManager::updateCarPrice(const std::string &carName, double newRate,
                                   std::string &errorOut)
{
    if (!permitted(Permission::MANAGE_FLEET, "car.repriced"))
    {
        errorOut = "Only managers can change daily rates.";
        return false;
    }
    Car *car = searchCar(carName);
    if (!car)
    {
        errorOut = "Car not found.";
        return false;
    }
    if (!validation::isValidDailyRate(newRate, errorOut))
        return false;
    std::ostringstream detail;
    detail << carName << " " << std::fixed << std::setprecision(2) << car->pricePerDay() << " -> "
           << newRate;
    car->setPricePerDay(newRate);
    audit("car.repriced", detail.str());
    return true;
}

bool RentalManager::retireCar(const std::string &carName, std::string &errorOut,
                              std::size_t &withdrawnWishesOut)
{
    withdrawnWishesOut = 0;
    if (!permitted(Permission::MANAGE_FLEET, "car.retired"))
    {
        errorOut = "Only managers can retire cars.";
        return false;
    }
    Car *car = searchCar(carName);
    if (!car)
    {
        errorOut = "Car not found.";
        return false;
    }
    if (car->status() == CarStatus::Rented)
    {
        errorOut = "The car is out with a customer - process the return first.";
        return false;
    }
    if (car->hasReservations())
    {
        errorOut = "The car still has " + std::to_string(car->reservationCount()) +
                   " queued booking(s) - they must be cancelled or moved first.";
        return false;
    }
    // Wishes for a car that leaves the fleet can never be served. Collect
    // the waiting customers FIRST: taking one customer's entries frees
    // all of them, so iterating the entries themselves would touch
    // freed memory when a customer waits with two wishes.
    std::vector<std::string> waiting;
    car->forEachWaitlistEntry(
        [&](WaitlistEntry *e)
        {
            const std::string &name = e->customer()->username();
            if (std::find(waiting.begin(), waiting.end(), name) == waiting.end())
                waiting.push_back(name);
        });
    for (const std::string &name : waiting)
    {
        for (WaitlistEntry *taken : car->takeWaitlistEntriesFor(name))
        {
            ++withdrawnWishesOut;
            delete taken;
        }
    }
    const std::string name = car->name(); // the AVL erase deletes the car
    carOrder_.removeValue(name);
    carIndex_.erase(name);
    audit("car.retired", name + (withdrawnWishesOut ? " (" + std::to_string(withdrawnWishesOut) +
                                                          " waitlist wish(es) withdrawn)"
                                                    : ""));
    return true;
}

bool RentalManager::sendToMaintenance(const std::string &carName)
{
    if (!permitted(Permission::SEND_MAINTENANCE, "maintenance.sent"))
        return false;
    Car *car = searchCar(carName);
    if (!car)
        return false;
    if (car->status() == CarStatus::Rented)
        return false; // cannot service a car that is out with a customer

    car->setStatus(CarStatus::Maintenance);
    audit("maintenance.sent", carName);
    return true;
}

bool RentalManager::finishMaintenance(const std::string &carName)
{
    if (!permitted(Permission::SEND_MAINTENANCE, "maintenance.finished"))
        return false;
    Car *car = searchCar(carName);
    if (!car || car->status() != CarStatus::Maintenance)
        return false;

    car->setStatus(CarStatus::Available);
    car->refreshStatus(); // back to Reserved if bookings are queued
    audit("maintenance.finished", carName);
    tryPromoteWaitlist(car); // a serviced car may free a wished range
    return true;
}

/* ============================================================
 *  Customer operations
 * ============================================================ */

Reservation *RentalManager::createBooking(Customer *customer, Car *car, int startDate, int endDate)
{
    const int newId = ++reservationCounter_; // unique id == arrival order
    Reservation *r = new Reservation(customer, car, newId, newId, startDate, endDate);
    car->reserve(r);
    return r;
}

bool RentalManager::makeReservation(const std::string &carName, int startDate, int endDate,
                                    std::string &errorOut)
{
    Customer *customer = asCustomer();
    if (!customer)
    {
        errorOut = "Only logged-in customers can reserve.";
        return false;
    }

    Car *car = searchCar(carName);
    if (!car)
    {
        errorOut = "Car not found.";
        return false;
    }
    if (car->status() == CarStatus::Maintenance)
    {
        errorOut = "Car is under maintenance.";
        return false;
    }
    if (startDate < Date::MIN_SERIAL || startDate > endDate)
    {
        errorOut = "Invalid date range (need start >= 1970-01-01 and start <= end).";
        return false;
    }
    if (car->hasOverlap(startDate, endDate)) // double-booking guard
    {
        errorOut = "Dates overlap an existing reservation.";
        return false;
    }

    // (v3.12.0) The recorded license must outlast the planned return.
    const LicenseState lic = checkLicense(customer->licenseExpiry(), endDate);
    if (lic != LicenseState::Valid && lic != LicenseState::NotRecorded)
    {
        errorOut = licenseRefusalText(*customer, endDate);
        audit("license.blocked", customer->username() + " " + carName);
        return false;
    }

    createBooking(customer, car, startDate, endDate);
    audit("reservation.made", carName + " " + Date::toISO(startDate) + ".." + Date::toISO(endDate));
    return true;
}

/* ============================================================
 *  Recurring series (v3.0.0)
 * ============================================================ */

bool RentalManager::makeRecurringReservation(const std::string &carName, int startDate, int endDate,
                                             RecurrencePlan plan, int times, int &seriesIdOut,
                                             std::string &errorOut)
{
    seriesIdOut = 0;
    Customer *customer = asCustomer();
    if (!customer)
    {
        errorOut = "Only logged-in customers can reserve.";
        return false;
    }

    Car *car = searchCar(carName);
    if (!car)
    {
        errorOut = "Car not found.";
        return false;
    }
    if (car->status() == CarStatus::Maintenance)
    {
        errorOut = "Car is under maintenance.";
        return false;
    }
    if (startDate < Date::MIN_SERIAL || startDate > endDate)
    {
        errorOut = "Invalid date range (need start >= 1970-01-01 and start <= end).";
        return false;
    }

    // Every pickup day of the series — also rejects a series that
    // would collide with itself (duration longer than the plan step).
    std::vector<int> starts;
    if (!buildSeriesStarts(plan, startDate, endDate - startDate + 1, times, starts))
    {
        errorOut = "Series is not bookable: need " + std::to_string(MIN_SERIES_OCCURRENCES) + ".." +
                   std::to_string(MAX_SERIES_OCCURRENCES) +
                   " bookings and each occurrence must fit inside the "
                   "plan step.";
        return false;
    }

    // Atomic creation: every occurrence must clear the schedule
    // BEFORE the first booking is made.
    const int durationDays = endDate - startDate + 1;

    // (v3.12.0) The license must outlast the LAST occurrence.
    const int seriesEnd = starts.back() + durationDays - 1;
    const LicenseState lic = checkLicense(customer->licenseExpiry(), seriesEnd);
    if (lic != LicenseState::Valid && lic != LicenseState::NotRecorded)
    {
        errorOut = licenseRefusalText(*customer, seriesEnd);
        audit("license.blocked", customer->username() + " " + carName);
        return false;
    }

    for (std::size_t i = 0; i < starts.size(); ++i)
    {
        const int end = starts[i] + durationDays - 1;
        if (car->hasOverlap(starts[i], end))
        {
            errorOut = "Occurrence " + std::to_string(static_cast<int>(i) + 1) + " (" +
                       Date::toISO(starts[i]) + ".." + Date::toISO(end) +
                       ") overlaps an existing reservation - nothing booked.";
            return false;
        }
    }

    const int seriesId = ++seriesCounter_;
    for (const int start : starts)
    {
        Reservation *r = createBooking(customer, car, start, start + durationDays - 1);
        r->setSeriesId(seriesId);
    }

    audit("recurring.created", carName + " " + toString(plan) + " x" + std::to_string(times) + " " +
                                   Date::toISO(startDate) + ".." + Date::toISO(endDate) +
                                   " series #" + std::to_string(seriesId));
    seriesIdOut = seriesId;
    return true;
}

int RentalManager::cancelRecurringSeries(int seriesId, std::string &errorOut)
{
    Customer *customer = asCustomer();
    if (!customer)
    {
        errorOut = "Only logged-in customers can cancel a series.";
        return 0;
    }
    if (seriesId < 1)
    {
        errorOut = "Invalid series id.";
        return 0;
    }

    // Walk the whole fleet: an occurrence is any queued booking that
    // carries this series tag AND belongs to the caller. The one
    // exception: on a RENTED car the current reservation is already
    // being served — cancelling it would strand a car that is out
    // with the customer, so it stays (and keeps its series tag).
    int removed = 0;
    forEachCar(
        [&](Car *car)
        {
            Reservation *served =
                (car->status() == CarStatus::Rented) ? car->currentReservation() : nullptr;
            const std::vector<Reservation *> mine = car->reservationsOf(customer->username());
            for (Reservation *r : mine)
            {
                if (r == served)
                    continue;
                if (r->seriesId() == seriesId)
                {
                    // dropReservation removes it from the heap
                    // AND frees it — do not delete again.
                    car->dropReservation(r);
                    ++removed;
                }
            }
            // (v3.15.0) A car whose last booking went away used to stay
            // RESERVED with an empty queue (and inflate utilization).
            refreshAfterRemoval(car);
        });

    if (removed == 0)
    {
        errorOut = "No upcoming bookings from series #" + std::to_string(seriesId) +
                   " - already served, already cancelled, or not yours.";
        return 0;
    }

    audit("recurring.cancelled", "series #" + std::to_string(seriesId) + ": " +
                                     std::to_string(removed) + " booking(s) removed");
    return removed;
}

bool RentalManager::cancelReservation(int reservationId, std::string &errorOut)
{
    Customer *customer = asCustomer();
    if (!customer)
    {
        errorOut = "Only logged-in customers can cancel a booking.";
        return false;
    }
    Car *owner = nullptr;
    Reservation *target = nullptr;
    forEachCar(
        [&](Car *car)
        {
            Reservation *served =
                (car->status() == CarStatus::Rented) ? car->currentReservation() : nullptr;
            for (Reservation *r : car->reservationsOf(customer->username()))
                if (r != served && r->id() == reservationId)
                {
                    owner = car;
                    target = r;
                }
        });
    if (!target)
    {
        errorOut = "No queued booking with that id - already handed over, already "
                   "cancelled, or not yours.";
        return false;
    }
    const std::string detail =
        owner->name() + " " + Date::toISO(target->startDate()) + ".." +
        Date::toISO(target->endDate()) +
        (target->seriesId() > 0 ? " (series #" + std::to_string(target->seriesId()) + ")" : "");
    owner->dropReservation(target); // removes AND frees it
    refreshAfterRemoval(owner);
    audit("reservation.cancelled", detail);
    tryPromoteWaitlist(owner); // the freed window may satisfy a wish
    return true;
}

std::vector<Reservation *> RentalManager::myReservations() const
{
    std::vector<Reservation *> result;
    if (!currentUser_)
        return result;

    // The AVL in-order walk gives a stable, name-sorted listing.
    carIndex_.inOrderForEach(
        [&](const std::string &, Car *car)
        {
            for (Reservation *r : car->reservationsOf(currentUser_->username()))
                result.push_back(r);
        });

    std::sort(result.begin(), result.end(), [](const Reservation *a, const Reservation *b)
              { return a->startDate() < b->startDate(); });
    return result;
}

std::vector<PickupReminder> RentalManager::upcomingPickups(int horizonDays, int today) const
{
    std::vector<PickupReminder> result;
    if (!asCustomer())
        return result; // reminders are a customer screen

    // The AVL in-order walk gives a stable, name-sorted walk; the
    // pure ordering in Recurring.h re-sorts by pickup day anyway.
    carIndex_.inOrderForEach(
        [&](const std::string &name, Car *car)
        {
            for (Reservation *r : car->reservationsOf(currentUser_->username()))
            {
                // The booking that is out right now was already handed
                // over — it is not "upcoming". Its later series
                // occurrences still remind.
                if (car->status() == CarStatus::Rented && car->currentReservation() == r)
                    continue;
                if (!isUpcomingPickup(r->startDate(), today, horizonDays))
                    continue;
                PickupReminder rem;
                rem.carName = name;
                rem.reservationId = r->id();
                rem.seriesId = r->seriesId();
                rem.start = r->startDate();
                rem.daysAway = r->startDate() - today;
                result.push_back(rem);
            }
        });

    sortReminders(result);
    return result;
}

std::vector<PickupReminder> RentalManager::upcomingPickupsFleet(int horizonDays, int today) const
{
    std::vector<PickupReminder> result;
    if (!permitted(Permission::HANDLE_DELIVERIES, "pickups.fleet"))
        return result;
    forEachCar(
        [&](Car *car)
        {
            const Reservation *served =
                car->status() == CarStatus::Rented ? car->currentReservation() : nullptr;
            car->forEachReservation(
                [&](const Reservation *r)
                {
                    if (r == served || !isUpcomingPickup(r->startDate(), today, horizonDays))
                        return;
                    PickupReminder rem;
                    rem.carName = car->name();
                    rem.reservationId = r->id();
                    rem.seriesId = r->seriesId();
                    rem.start = r->startDate();
                    rem.daysAway = r->startDate() - today;
                    result.push_back(rem);
                });
        });
    sortReminders(result);
    return result;
}

/* ============================================================
 *  Change-of-plans moves (v3.2.0)
 * ============================================================ */

bool RentalManager::rescheduleReservation(int reservationId, int newStart, int newEnd, int today,
                                          std::string &errorOut)
{
    Customer *customer = asCustomer();
    if (!customer)
    {
        errorOut = "Only logged-in customers can move a booking.";
        return false;
    }
    if (reservationId < 1)
    {
        errorOut = "Invalid booking id.";
        return false;
    }
    if (newStart < Date::MIN_SERIAL || !isValidMoveRange(newStart, newEnd, today))
    {
        errorOut = "Invalid new dates (need start <= end, today or later).";
        return false;
    }

    // Find the booking across the whole fleet: it must belong to
    // the caller and still be queued — the booking that is out
    // right now was handed over and cannot move.
    Car *owner = nullptr;
    Reservation *target = nullptr;
    forEachCar(
        [&](Car *car)
        {
            Reservation *served =
                (car->status() == CarStatus::Rented) ? car->currentReservation() : nullptr;
            for (Reservation *r : car->reservationsOf(customer->username()))
                if (r != served && r->id() == reservationId)
                {
                    owner = car;
                    target = r;
                }
        });
    if (!target)
    {
        errorOut = "No queued booking with that id - already handed "
                   "over, already cancelled, or not yours.";
        return false;
    }
    if (!isMovablePickup(target->startDate(), today))
    {
        errorOut = "That pickup day has passed - talk to the desk.";
        return false;
    }
    // (v3.15.0) A move is a new commitment: the recorded license must
    // outlast the NEW return day, exactly like a fresh booking. Before,
    // booking short and moving past the expiry bypassed the check.
    const LicenseState lic = checkLicense(customer->licenseExpiry(), newEnd);
    if (lic != LicenseState::Valid && lic != LicenseState::NotRecorded)
    {
        errorOut = licenseRefusalText(*customer, newEnd);
        audit("license.blocked", customer->username() + " " + owner->name());
        return false;
    }

    // Lift the booking out first: its OLD slot must not stand in
    // the way of its own new dates. A refusal restores it untouched.
    owner->takeReservation(target);
    if (owner->hasOverlap(newStart, newEnd))
    {
        owner->reinsertReservation(target);
        errorOut = "New dates overlap an existing reservation - booking unchanged.";
        return false;
    }

    const int oldStart = target->startDate();
    const int oldEnd = target->endDate();
    target->setRange(newStart, newEnd);
    owner->reinsertReservation(target);
    audit("reservation.moved", owner->name() + " " + Date::toISO(oldStart) + ".." +
                                   Date::toISO(oldEnd) + " -> " + Date::toISO(newStart) + ".." +
                                   Date::toISO(newEnd));
    return true;
}

int RentalManager::rescheduleSeries(int seriesId, int newNextStart, int today,
                                    std::string &errorOut)
{
    Customer *customer = asCustomer();
    if (!customer)
    {
        errorOut = "Only logged-in customers can move a series.";
        return 0;
    }
    if (seriesId < 1)
    {
        errorOut = "Invalid series id.";
        return 0;
    }
    if (newNextStart < Date::MIN_SERIAL || !isMovablePickup(newNextStart, today))
    {
        errorOut = "Invalid new date (need today or later).";
        return 0;
    }

    // Every still-queued occurrence of the series, across the
    // fleet: the one being served stays put — you cannot un-drive
    // a car — and the rest move relative to the earliest one left.
    struct Occurrence
    {
        Car *car;
        Reservation *r;
    };
    std::vector<Occurrence> occs;
    forEachCar(
        [&](Car *car)
        {
            Reservation *served =
                (car->status() == CarStatus::Rented) ? car->currentReservation() : nullptr;
            for (Reservation *r : car->reservationsOf(customer->username()))
                if (r != served && r->seriesId() == seriesId)
                    occs.push_back({car, r});
        });
    if (occs.empty())
    {
        errorOut = "No upcoming bookings from series #" + std::to_string(seriesId) +
                   " - already served, already cancelled, or not yours.";
        return 0;
    }

    // The earliest queued pickup is the anchor the customer moved.
    std::sort(occs.begin(), occs.end(), [](const Occurrence &a, const Occurrence &b)
              { return a.r->startDate() < b.r->startDate(); });
    if (!isMovablePickup(occs.front().r->startDate(), today))
    {
        errorOut = "That pickup day has passed - talk to the desk.";
        return 0;
    }

    const int delta = newNextStart - occs.front().r->startDate();
    if (delta == 0)
    {
        errorOut = "The next pickup already sits on that date.";
        return 0;
    }

    // (v3.15.0) The license must outlast the LAST shifted occurrence,
    // the same rule series creation applies.
    int shiftedEnd = 0;
    for (const Occurrence &o : occs)
        shiftedEnd = std::max(shiftedEnd, o.r->endDate() + delta);
    if (shiftedEnd > Date::MAX_SERIAL)
    {
        errorOut = "That move runs past the last supported date (9999-12-31).";
        return 0;
    }
    const LicenseState lic = checkLicense(customer->licenseExpiry(), shiftedEnd);
    if (lic != LicenseState::Valid && lic != LicenseState::NotRecorded)
    {
        errorOut = licenseRefusalText(*customer, shiftedEnd);
        audit("license.blocked", customer->username() + " series #" + std::to_string(seriesId));
        return 0;
    }

    // Atomic move, same discipline as series creation: lift every
    // occurrence out BEFORE checking, and when any shifted window
    // clashes, put every one of them back untouched.
    for (Occurrence &o : occs)
        o.car->takeReservation(o.r);

    for (std::size_t i = 0; i < occs.size(); ++i)
    {
        const int s = occs[i].r->startDate() + delta;
        const int e = occs[i].r->endDate() + delta;
        if (occs[i].car->hasOverlap(s, e))
        {
            for (Occurrence &o : occs)
                o.car->reinsertReservation(o.r);
            errorOut = "Occurrence " + std::to_string(static_cast<int>(i) + 1) + " (" +
                       Date::toISO(s) + ".." + Date::toISO(e) +
                       ") overlaps an existing reservation - series "
                       "unchanged.";
            return 0;
        }
    }

    for (Occurrence &o : occs)
    {
        o.r->setRange(o.r->startDate() + delta, o.r->endDate() + delta);
        o.car->reinsertReservation(o.r);
    }

    const std::string sign = delta > 0 ? "+" : "";
    audit("recurring.moved", "series #" + std::to_string(seriesId) + ": " +
                                 std::to_string(occs.size()) + " booking(s) shifted " + sign +
                                 std::to_string(delta) + " day(s) -> " +
                                 Date::toISO(occs.front().r->startDate()) + ".." +
                                 Date::toISO(occs.front().r->endDate()));
    return static_cast<int>(occs.size());
}

bool RentalManager::renewRental(const std::string &carName, int extraDays, std::string &errorOut)
{
    Customer *customer = asCustomer();
    if (!customer)
    {
        errorOut = "Only logged-in customers can renew a rental.";
        return false;
    }
    if (extraDays < 1 || extraDays > MAX_RENEWAL_DAYS)
    {
        errorOut = "A renewal adds 1 to " + std::to_string(MAX_RENEWAL_DAYS) + " days.";
        return false;
    }

    Car *car = searchCar(carName);
    if (!car || car->status() != CarStatus::Rented)
    {
        errorOut = "Car is not currently rented.";
        return false;
    }

    Reservation *current = car->currentReservation();
    if (!current || current->customer() != customer)
    {
        errorOut = "This rental does not belong to you.";
        return false;
    }

    const int extendedEnd = current->endDate() + extraDays;
    if (extendedEnd > Date::MAX_SERIAL)
    {
        errorOut = "That renewal runs past the last supported date (9999-12-31).";
        return false;
    }

    // (v3.15.0) Only a booking INSIDE the extension window blocks it.
    // Before, any other queued booking refused the renewal - a booking
    // two months out blocked a one-day extension.
    const Reservation *clash = nullptr;
    car->forEachReservation(
        [&](const Reservation *r)
        {
            if (r != current && !clash &&
                Reservation::rangesOverlap(current->endDate() + 1, extendedEnd, r->startDate(),
                                           r->endDate()))
                clash = r;
        });
    if (clash)
    {
        errorOut = "Cannot renew: the car is booked from " + Date::toISO(clash->startDate()) +
                   " - the latest possible return is " + Date::toISO(clash->startDate() - 1) + ".";
        return false;
    }

    // (v3.12.0) The extension must also stay inside the license.
    const LicenseState lic = checkLicense(customer->licenseExpiry(), extendedEnd);
    if (lic != LicenseState::Valid && lic != LicenseState::NotRecorded)
    {
        errorOut = licenseRefusalText(*customer, extendedEnd);
        audit("license.blocked", customer->username() + " " + carName);
        return false;
    }

    // FIX: the original printed "extended" but never touched the dates.
    current->extendEndDate(extraDays);
    audit("rental.renewed",
          carName + " +" + std::to_string(extraDays) + " day(s) -> " + Date::toISO(extendedEnd));
    return true;
}

/* ============================================================
 *  Compliance & fleet service (v3.12.0)
 * ============================================================ */

LicenseState RentalManager::checkLicense(int expirySerial, int endDate)
{
    if (expirySerial <= 0)
        return LicenseState::NotRecorded;
    if (expirySerial < endDate)
        return LicenseState::ExpiresDuringRental;
    return LicenseState::Valid;
}

std::string RentalManager::licenseRefusalText(const Customer &customer, int endDate)
{
    const int expiry = customer.licenseExpiry();
    if (expiry >= Date::todaySerial())
        return "Booking refused: license expires on " + Date::toISO(expiry) +
               ", before the planned return on " + Date::toISO(endDate) + ".";
    return "Booking refused: license expired on " + Date::toISO(expiry) + ".";
}

bool RentalManager::setCustomerLicenseExpiry(const std::string &username, int expirySerial,
                                             std::string &errorOut)
{
    if (!permitted(Permission::MANAGE_USERS, "license.record"))
    {
        errorOut = "Only managers can record license expiries.";
        return false;
    }
    User *const *slot = userIndex_.find(username);
    if (!slot || (*slot)->role() != "Customer")
    {
        errorOut = "No such customer.";
        return false;
    }
    static_cast<Customer *>(*slot)->setLicenseExpiry(expirySerial);
    audit("license.recorded", username + " " + Date::toISO(expirySerial));
    return true;
}

std::vector<const Customer *> RentalManager::customersWithExpiringLicenses(int today,
                                                                           int horizonDays) const
{
    std::vector<const Customer *> out;
    if (!permitted(Permission::MANAGE_USERS, "license.review"))
        return out; // personal data: manager eyes only
    forEachCustomerSorted(
        [&](const Customer *c)
        {
            const int expiry = c->licenseExpiry();
            if (expiry > 0 && expiry <= today + horizonDays)
                out.push_back(c);
        });
    std::stable_sort(out.begin(), out.end(), [](const Customer *a, const Customer *b)
                     { return a->licenseExpiry() < b->licenseExpiry(); });
    return out;
}

bool RentalManager::recordOdometer(const std::string &carName, int km, bool markServiced,
                                   std::string &errorOut)
{
    if (!permitted(Permission::SEND_MAINTENANCE, "service.odometer"))
    {
        errorOut = "Only staff and managers can record odometer readings.";
        return false;
    }
    Car *car = searchCar(carName);
    if (!car)
    {
        errorOut = "Car not found.";
        return false;
    }
    if (!car->recordOdometer(km))
    {
        errorOut =
            "Odometer cannot go backwards (current: " + std::to_string(car->odometerKm()) + " km).";
        return false;
    }
    if (markServiced)
        car->markServiced();
    audit(markServiced ? "service.done" : "service.odometer",
          carName + " " + std::to_string(km) + " km");
    return true;
}

std::vector<Car *> RentalManager::serviceDueFleet() const
{
    std::vector<Car *> out;
    forEachCar(
        [&](Car *car)
        {
            if (car->odometerKm() > 0)
                out.push_back(car);
        });
    std::sort(out.begin(), out.end(),
              [](const Car *a, const Car *b) { return a->kmToService() < b->kmToService(); });
    return out;
}

bool RentalManager::backupDataFiles(const std::string &dataDir, const std::string &backupDir,
                                    std::string &errorOut) const
{
    if (!permitted(Permission::MANAGE_DATA, "data.backup"))
    {
        errorOut = "Only managers can back up the data files.";
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(backupDir, ec);
    if (ec)
    {
        errorOut = "Cannot create " + backupDir + ": " + ec.message();
        return false;
    }
    int copied = 0;
    std::string failed;
    for (const char *name : kStateFiles)
    {
        const std::filesystem::path from = std::filesystem::path(dataDir) / name;
        std::error_code existsEc;
        if (!std::filesystem::exists(from, existsEc))
            continue;
        std::error_code copyEc;
        std::filesystem::copy_file(from, std::filesystem::path(backupDir) / name,
                                   std::filesystem::copy_options::overwrite_existing, copyEc);
        if (copyEc)
            failed += (failed.empty() ? "" : ", ") + std::string(name);
        else
            ++copied;
    }
    if (!failed.empty())
    {
        // A backup that silently skips files is worse than none.
        errorOut = "Backup incomplete - could not copy: " + failed + ".";
        audit("data.backup", backupDir + " (incomplete: " + failed + ")", false);
        return false;
    }
    if (copied == 0)
    {
        errorOut = "No data files found in " + dataDir + ".";
        return false;
    }
    audit("data.backup", backupDir + " (" + std::to_string(copied) + " files)");
    return true;
}

double RentalManager::payBill()
{
    Customer *customer = asCustomer();
    if (!customer)
        return -1.0;
    double amount = customer->balance();
    customer->payBalance();
    if (amount > 0.0)
    {
        // (v3.15.0) Money movements belong in the trail too.
        std::ostringstream paid;
        paid << std::fixed << std::setprecision(2) << amount;
        audit("bill.paid", customer->username() + " " + paid.str());
    }
    return amount;
}

double RentalManager::currentCustomerBalance() const
{
    Customer *customer = asCustomer();
    return customer ? customer->balance() : 0.0;
}

/* ============================================================
 *  Waitlist (v2.6.0)
 * ============================================================ */

bool RentalManager::joinWaitlist(const std::string &carName, int startDate, int endDate,
                                 std::string &errorOut)
{
    Customer *customer = asCustomer();
    if (!customer)
    {
        errorOut = "Only logged-in customers can join a waitlist.";
        return false;
    }

    Car *car = searchCar(carName);
    if (!car)
    {
        errorOut = "Car not found.";
        return false;
    }
    if (startDate < Date::MIN_SERIAL || startDate > endDate)
    {
        errorOut = "Invalid date range (need start >= 1970-01-01 and start <= end).";
        return false;
    }
    // Directly bookable? Then the customer does not need to wait —
    // pointing that out beats silently queueing them.
    if (car->isAvailableForBooking() && !car->hasOverlap(startDate, endDate))
    {
        errorOut = "The car is bookable for that range - make a reservation instead.";
        return false;
    }
    // (v3.15.0) A wish auto-books later, so it must satisfy the same
    // license rule a direct booking would.
    const LicenseState lic = checkLicense(customer->licenseExpiry(), endDate);
    if (lic != LicenseState::Valid && lic != LicenseState::NotRecorded)
    {
        errorOut = licenseRefusalText(*customer, endDate);
        audit("license.blocked", customer->username() + " " + carName + " (waitlist)");
        return false;
    }
    // One open wish per customer and car: overlapping duplicates
    // would be auto-booked twice once the window frees up.
    bool duplicate = false;
    car->forEachWaitlistEntry(
        [&](const WaitlistEntry *e)
        {
            if (e->customer() == customer &&
                Reservation::rangesOverlap(startDate, endDate, e->startDate(), e->endDate()))
                duplicate = true;
        });
    if (duplicate)
    {
        errorOut = "You are already waiting for this car in that range.";
        return false;
    }

    WaitlistEntry *wish = new WaitlistEntry(customer, car, ++waitlistCounter_, startDate, endDate);
    car->enqueueWaitlistEntry(wish);
    audit("waitlist.joined", carName + " " + Date::toISO(startDate) + ".." + Date::toISO(endDate));
    return true;
}

bool RentalManager::leaveWaitlist(const std::string &carName, std::string &errorOut)
{
    Customer *customer = asCustomer();
    if (!customer)
    {
        errorOut = "Only logged-in customers can leave a waitlist.";
        return false;
    }

    Car *car = searchCar(carName);
    if (!car)
    {
        errorOut = "Car not found.";
        return false;
    }

    std::vector<WaitlistEntry *> removed = car->takeWaitlistEntriesFor(customer->username());
    if (removed.empty())
    {
        errorOut = "You are not on the waitlist of this car.";
        return false;
    }
    for (const WaitlistEntry *e : removed)
        delete e;
    audit("waitlist.left", carName);
    return true;
}

std::vector<WaitlistEntry *> RentalManager::myWaitlist() const
{
    std::vector<WaitlistEntry *> result;
    if (!currentUser_)
        return result;

    // AVL in-order walk: same stable, name-sorted listing as
    // myReservations(); each car contributes its own heap entries.
    carIndex_.inOrderForEach(
        [&](const std::string &, Car *car)
        {
            car->forEachWaitlistEntry(
                [&](WaitlistEntry *e)
                {
                    if (e->customer() == currentUser_)
                        result.push_back(e);
                });
        });

    std::sort(result.begin(), result.end(),
              [](const WaitlistEntry *a, const WaitlistEntry *b)
              {
                  if (a->startDate() != b->startDate())
                      return a->startDate() < b->startDate();
                  return a->joinOrder() < b->joinOrder();
              });
    return result;
}

bool RentalManager::serveWaitlist(const std::string &carName, std::string &errorOut,
                                  std::string &customerOut)
{
    customerOut.clear();
    if (!permitted(Permission::HANDLE_DELIVERIES, "waitlist.served"))
    {
        errorOut = "Only staff and managers can serve the waitlist.";
        return false;
    }

    Car *car = searchCar(carName);
    if (!car)
    {
        errorOut = "Car not found.";
        return false;
    }
    if (car->status() == CarStatus::Maintenance)
    {
        errorOut = "Finish maintenance before serving the waitlist.";
        return false;
    }

    WaitlistEntry *wish = car->takeBestWaitlistEntry(
        [](const WaitlistEntry *e)
        {
            const LicenseState lic = checkLicense(e->customer()->licenseExpiry(), e->endDate());
            return lic == LicenseState::Valid || lic == LicenseState::NotRecorded;
        });
    if (!wish)
    {
        errorOut = "No waitlisted wish fits the car's schedule right now.";
        return false;
    }

    Reservation *booking = bookWaitlistEntry(car, wish);
    customerOut = booking->customer()->username();
    audit("waitlist.served", carName + " -> " + customerOut + " " +
                                 Date::toISO(booking->startDate()) + ".." +
                                 Date::toISO(booking->endDate()));
    return true;
}

bool RentalManager::serveWaitlist(const std::string &carName, std::string &errorOut)
{
    std::string ignored;
    return serveWaitlist(carName, errorOut, ignored);
}

std::size_t RentalManager::totalWaitlisted() const
{
    std::size_t total = 0;
    forEachCar([&](Car *car) { total += car->waitlistCount(); });
    return total;
}

/* ============================================================
 *  Loyalty program (v2.7.0)
 * ============================================================ */

LoyaltyProfile RentalManager::myLoyalty() const
{
    LoyaltyProfile profile;
    const Customer *customer = asCustomer();
    if (customer)
    {
        profile.points = customer->loyaltyPoints();
        profile.lifetimePoints = customer->lifetimePoints();
        profile.completedRentals = customer->completedRentals();
    }
    return profile;
}

double RentalManager::redeemPoints(int points, std::string &errorOut)
{
    Customer *customer = asCustomer();
    if (!customer)
    {
        errorOut = "Only logged-in customers can redeem loyalty points.";
        return -1.0;
    }
    if (!isRedeemableAmount(points))
    {
        errorOut = "Redeem at least 50 points, in steps of 10 (10 points = 1.00).";
        return -1.0;
    }
    if (points > customer->loyaltyPoints())
    {
        errorOut = "You only hold " + std::to_string(customer->loyaltyPoints()) + " points.";
        return -1.0;
    }
    const double credit = pointsToValue(points);
    if (customer->balance() <= 0.0)
    {
        errorOut = "Your bill is clear - there is nothing to redeem against.";
        return -1.0;
    }
    if (credit > customer->balance() + 1e-9)
    {
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(2) << customer->balance();
        errorOut = "That credit exceeds your bill of " + oss.str() +
                   " - redeem fewer points so none go to waste.";
        return -1.0;
    }

    customer->deductLoyaltyPoints(points);
    customer->creditBill(credit);

    std::ostringstream creditStr;
    creditStr << std::fixed << std::setprecision(2) << credit;
    audit("loyalty.redeemed",
          customer->username() + " -" + std::to_string(points) + " -> credit " + creditStr.str());
    return credit;
}

LoyaltyOverview RentalManager::loyaltyOverview() const
{
    if (!permitted(Permission::VIEW_ANALYTICS, "loyalty.overview"))
        return LoyaltyOverview{};
    return computeLoyaltyOverview();
}

/* The shared computation: safe for any caller because it only READS
 * customer records. loyaltyOverview() gates it for the interactive
 * screen; the JSON report calls it directly so the exported figures
 * are the very same numbers the screen shows. */
LoyaltyOverview RentalManager::computeLoyaltyOverview() const
{
    LoyaltyOverview overview;
    // Top member needs a deterministic winner: the HashTable walk
    // order is not, so collect and sort (points desc, name asc).
    std::vector<std::pair<std::string, int>> members;
    userIndex_.forEach(
        [&](const std::string &name, User *user)
        {
            if (user->role() != "Customer")
                return;
            const Customer *c = static_cast<const Customer *>(user);
            ++overview.totalMembers;
            ++overview.membersByTier[static_cast<int>(tierForLifetimePoints(c->lifetimePoints()))];
            overview.outstandingPoints += c->loyaltyPoints();
            members.emplace_back(name, c->lifetimePoints());
        });

    overview.pointsLiability = pointsToValue(overview.outstandingPoints);
    std::sort(members.begin(), members.end(),
              [](const std::pair<std::string, int> &a, const std::pair<std::string, int> &b)
              {
                  if (a.second != b.second)
                      return a.second > b.second;
                  return a.first < b.first;
              });
    if (!members.empty())
    {
        overview.topMember = members.front().first;
        overview.topMemberLifetime = members.front().second;
    }
    return overview;
}

void RentalManager::forEachCustomerSorted(const std::function<void(const Customer *)> &fn) const
{
    std::vector<const Customer *> customers;
    userIndex_.forEach(
        [&](const std::string &, User *user)
        {
            if (user->role() == "Customer")
                customers.push_back(static_cast<const Customer *>(user));
        });
    std::sort(customers.begin(), customers.end(),
              [](const Customer *a, const Customer *b) { return a->username() < b->username(); });
    for (const Customer *customer : customers)
        fn(customer);
}

Reservation *RentalManager::bookWaitlistEntry(Car *car, WaitlistEntry *entry)
{
    Reservation *booking =
        createBooking(entry->customer(), car, entry->startDate(), entry->endDate());
    delete entry; // the wish is consumed
    return booking;
}

void RentalManager::tryPromoteWaitlist(Car *car)
{
    if (!car || car->status() == CarStatus::Maintenance)
        return;

    // (v3.15.0) Licenses can lapse while a wish waits: an ineligible
    // wish stays queued (a renewed license makes it bookable again)
    // instead of turning into a booking the desk would have refused.
    WaitlistEntry *wish = car->takeBestWaitlistEntry(
        [](const WaitlistEntry *e)
        {
            const LicenseState lic = checkLicense(e->customer()->licenseExpiry(), e->endDate());
            return lic == LicenseState::Valid || lic == LicenseState::NotRecorded;
        });
    if (!wish)
        return;

    Reservation *booking = bookWaitlistEntry(car, wish);
    audit("waitlist.promoted", car->name() + " -> " + booking->customer()->username() + " " +
                                   Date::toISO(booking->startDate()) + ".." +
                                   Date::toISO(booking->endDate()) + " (auto)");
}

/* ============================================================
 *  Staff operations
 * ============================================================ */

bool RentalManager::deliverCar(const std::string &carName, std::string &errorOut)
{
    if (!permitted(Permission::HANDLE_DELIVERIES, "car.delivered"))
    {
        errorOut = "Only staff and managers can hand over cars.";
        return false;
    }
    Car *car = searchCar(carName);
    if (!car)
    {
        errorOut = "Car not found.";
        return false;
    }
    if (car->status() == CarStatus::Rented)
    {
        errorOut = "Car is already rented.";
        return false;
    }
    if (car->status() == CarStatus::Maintenance)
    {
        errorOut = "Finish maintenance before delivering.";
        return false;
    }

    Reservation *r = car->currentReservation();
    if (!r)
    {
        errorOut = "No reservation waiting for this car.";
        return false;
    }

    car->setStatus(CarStatus::Rented);
    audit("car.delivered", carName);
    return true;
}

bool RentalManager::returnCar(const std::string &carName, int actualReturnDay,
                              std::string &errorOut)
{
    // A customer able to call this could return their own car "on time"
    // and skip the late fee - before v3.15.0 nothing stopped them here.
    if (!permitted(Permission::PROCESS_RETURNS, "car.returned"))
    {
        errorOut = "Only staff and managers can process returns.";
        return false;
    }
    Car *car = searchCar(carName);
    if (!car || car->status() != CarStatus::Rented)
    {
        errorOut = "Car is not currently rented.";
        return false;
    }

    Reservation *res = car->currentReservation();
    if (!res)
    {
        errorOut = "No active reservation found (data inconsistency).";
        return false;
    }
    if (actualReturnDay < res->startDate() || actualReturnDay > Date::MAX_SERIAL)
    {
        errorOut = "Return date cannot be before the rental started (" +
                   Date::toISO(res->startDate()) + ").";
        return false;
    }

    // ---- invoice -----------------------------------------------------
    // (v3.0.0) Priced by the ONE computation in Pricing.h: base =
    // booked duration x daily rate, the long-rental rate from the
    // booked days, the rank rate from the tier held BEFORE this
    // return, stacked multiplicatively. Late days stay at the raw
    // daily rate — a discount never softens a penalty. Income is
    // still recorded EXACTLY ONCE, on the discounted total.
    const Customer *invoicee = res->customer();
    const LoyaltyTier tierBefore =
        invoicee ? tierForLifetimePoints(invoicee->lifetimePoints()) : LoyaltyTier::Bronze;
    int lateDays = 0;
    if (actualReturnDay > res->endDate())
        lateDays = actualReturnDay - res->endDate();

    const PriceBreakdown quote =
        quoteRental(res->durationDays(), car->pricePerDay(), tierBefore, lateDays);
    const double total = quote.total;

    lastDiscountNote_.clear();
    if (quote.discount > 0.0)
    {
        lastDiscountNote_ = discountNote(quote);
        audit("discount.applied", carName + " " + lastDiscountNote_);
    }

    // Ledger: income is recorded EXACTLY ONCE (at return time).
    car->addIncome(total);

    // (v3.0.0) The completed rental enters the history ledger with
    // its full invoice breakdown — the monthly report's raw data.
    Customer *cust = res->customer();
    history_.add(RentalRecord(carName, cust ? cust->username() : std::string("?"),
                              Date::toISO(res->startDate()), Date::toISO(res->endDate()),
                              Date::toISO(actualReturnDay), quote.base, quote.discount,
                              quote.penalty, quote.total));

    // The customer owes the money until they pay their bill.
    const int lastInvoicePointsBefore = cust ? cust->lifetimePoints() : 0;
    if (cust)
    {
        cust->charge(total);

        // Loyalty (v2.7.0): the completed rental pays points on the
        // invoiced total (now the discounted one), at the multiplier
        // of the tier held BEFORE this return. The audit line shows
        // the tier the customer lands on afterwards, so rank-ups are
        // visible in the trail.
        lastRankUp_.clear();
        const int earned = pointsEarnedFor(cust->lifetimePoints(), total);
        if (earned > 0)
        {
            cust->awardLoyaltyPoints(earned);
            audit("loyalty.earned", cust->username() + " +" + std::to_string(earned) + " -> " +
                                        toString(tierForLifetimePoints(cust->lifetimePoints())));
            // (v2.9.0) Crossing a threshold is a moment worth
            // announcing: the trail keeps the promotion, and the
            // notice is surfaced on the staff return screen.
            const LoyaltyTier tierAfter = tierForLifetimePoints(cust->lifetimePoints());
            if (tierAfter != tierBefore)
            {
                lastRankUp_ = cust->username() + " crossed into " + toString(tierAfter);
                audit("loyalty.rankup",
                      cust->username() + " " + toString(tierBefore) + " -> " + toString(tierAfter));
            }
        }
        cust->recordCompletedRental();
    }

    // (v3.15.0) Everything the desk should see about this return.
    lastInvoice_ = InvoiceSummary{};
    lastInvoice_.carName = carName;
    lastInvoice_.customer = cust ? cust->username() : std::string("?");
    lastInvoice_.startDate = res->startDate();
    lastInvoice_.endDate = res->endDate();
    lastInvoice_.returnDate = actualReturnDay;
    lastInvoice_.lateDays = lateDays;
    lastInvoice_.dailyRate = car->pricePerDay();
    lastInvoice_.quote = quote;
    lastInvoice_.pointsEarned = cust ? cust->lifetimePoints() - lastInvoicePointsBefore : 0;
    lastInvoice_.tierAfter = cust ? tierForLifetimePoints(cust->lifetimePoints()) : tierBefore;

    // Close the booking and free it (Car does not delete it here —
    // ownership of a served booking moves to this function).
    (void)car->completeReservation();
    delete res;

    car->refreshStatus();
    audit("car.returned", carName + (lateDays > 0 ? " (late penalty applied)" : ""));
    tryPromoteWaitlist(car); // the freed window may satisfy a wish
    return true;
}

bool RentalManager::recordMaintenance(const std::string &carName, const std::string &date,
                                      const std::string &description, double cost,
                                      std::string &errorOut)
{
    if (!permitted(Permission::SEND_MAINTENANCE, "maintenance.logged"))
    {
        errorOut = "Only staff and managers can log maintenance.";
        return false;
    }
    Car *car = searchCar(carName);
    if (!car)
    {
        errorOut = "Car not found.";
        return false;
    }
    if (car->status() == CarStatus::Rented)
    {
        errorOut = "Car is rented; it cannot be serviced now.";
        return false;
    }
    if (!validation::isValidCost(cost, errorOut) || !validation::isValidNote(description, errorOut))
        return false;
    if (!Date::isCalendarDate(date))
    {
        errorOut = "Date must be a real calendar day written YYYY-MM-DD.";
        return false;
    }

    car->addMaintenanceLog(date, description, cost);
    car->setStatus(CarStatus::Maintenance);
    audit("maintenance.logged", carName);
    return true;
}

MonthlyReport RentalManager::monthlyReport(int year, int month) const
{
    if (!permitted(Permission::VIEW_ANALYTICS, "report.monthly"))
        return MonthlyReport{};
    return buildMonthlyReport(history_, year, month);
}

bool RentalManager::exportMonthlyReport(int year, int month, const std::string &path,
                                        std::string &errorOut) const
{
    if (month < 1 || month > 12)
    {
        errorOut = "Month must be 1..12.";
        return false;
    }
    if (!permitted(Permission::EXPORT_REPORTS, "export.monthly"))
        return false;
    const std::filesystem::path parent = std::filesystem::path(path).parent_path();
    if (!parent.empty())
        std::filesystem::create_directories(parent);

    const MonthlyReport report = buildMonthlyReport(history_, year, month);

    std::ofstream file(path);
    if (!file)
    {
        errorOut = "Could not open " + path + " for writing.";
        return false;
    }

    // Three sections, in the order the screen shows them. Same
    // default double formatting as every other CSV report.
    file << "month,rentals,revenue,discounts,lateFees\n"
         << report.month << ',' << report.rentalsCompleted << ','
         << csv::formatMoney(report.revenue) << ',' << csv::formatMoney(report.discountGiven) << ','
         << csv::formatMoney(report.lateFees) << '\n';
    file << "car,rentals,revenue\n";
    for (const CarRevenue &car : report.perCar)
        file << csv::escapeForSpreadsheet(car.name) << ',' << car.rentals << ','
             << csv::formatMoney(car.revenue) << '\n';
    file << "day,rentals\n";
    for (const NamedCount &day : report.perDay)
        file << day.label << ',' << day.count << '\n';

    audit("export.monthly", path + " (" + report.month + ")");
    return true;
}

void RentalManager::printIncomeReport() const
{
    if (!permitted(Permission::VIEW_ANALYTICS, "report.income"))
        return;
    double totalIncome = 0.0, totalCosts = 0.0;
    std::cout << L("\n  ----------------- INCOME REPORT -----------------\n");
    std::cout << "  " << std::left << std::setw(16) << L("CAR") << std::right << std::setw(12)
              << "INCOME" << std::setw(14) << "MAINTENANCE" << std::setw(12) << "NET"
              << "\n";
    std::cout << "  " << std::string(54, '-') << "\n";

    forEachCar(
        [&](Car *car)
        {
            totalIncome += car->totalIncome();
            totalCosts += car->maintenanceCost();
            std::cout << "  " << std::left << std::setw(16) << car->name() << std::right
                      << std::fixed << std::setprecision(2) << std::setw(12) << car->totalIncome()
                      << std::setw(14) << car->maintenanceCost() << std::setw(12)
                      << car->netRevenue() << "\n";
        });

    std::cout << "  " << std::string(54, '-') << "\n";
    std::cout << "  " << std::left << std::setw(28) << L("  Gross income") << std::right
              << std::fixed << std::setprecision(2) << totalIncome << "\n";
    std::cout << "  " << std::left << std::setw(28) << L("  Maintenance costs") << std::right
              << std::fixed << std::setprecision(2) << totalCosts << "\n";
    std::cout << "  " << std::left << std::setw(28) << L("  NET revenue") << std::right
              << std::fixed << std::setprecision(2) << (totalIncome - totalCosts) << "\n";
}

/* ============================================================
 *  Reporting
 * ============================================================ */

FleetStats RentalManager::computeStats() const
{
    FleetStats stats;
    const Car *best = nullptr;

    forEachCar(
        [&](Car *car)
        {
            ++stats.totalCars;
            switch (car->status())
            {
            case CarStatus::Available:
                ++stats.availableCars;
                break;
            case CarStatus::Reserved:
                ++stats.reservedCars;
                break;
            case CarStatus::Rented:
                ++stats.rentedCars;
                break;
            case CarStatus::Maintenance:
                ++stats.maintenanceCars;
                break;
            }
            stats.activeBookings += car->reservationCount();
            stats.grossIncome += car->totalIncome();
            stats.maintenanceSpend += car->maintenanceCost();

            if (!best || car->totalIncome() > best->totalIncome())
                best = car;
        });

    stats.netRevenue = stats.grossIncome - stats.maintenanceSpend;
    if (stats.totalCars > 0)
        stats.utilization = 100.0 * static_cast<double>(stats.rentedCars + stats.reservedCars) /
                            static_cast<double>(stats.totalCars);
    if (best && best->totalIncome() > 0.0)
        stats.topEarner = best->name();
    return stats;
}

bool RentalManager::exportFleetReport(const std::string &path) const
{
    if (!permitted(Permission::EXPORT_REPORTS, "export.fleet"))
        return false;
    const std::filesystem::path parent = std::filesystem::path(path).parent_path();
    if (!parent.empty())
        std::filesystem::create_directories(parent);

    std::ofstream file(path);
    if (!file)
        return false;

    // Name-sorted via the AVL in-order walk, so two exports of the
    // same state are byte-identical (diff-friendly).
    // Text cells go through the spreadsheet-safe escaper (a car named
    // "=HYPERLINK(...)" must not become a live formula in Excel); money
    // is printed to the cent instead of 6 significant digits. (v3.15.0)
    file << "name,brand,pricePerDay,status,income,maintenanceCost,netRevenue\n";
    forEachCarSorted(
        [&](Car *car)
        {
            file << csv::joinEscaped({csv::escapeForSpreadsheet(car->name()),
                                      csv::escapeForSpreadsheet(car->brand()),
                                      csv::formatMoney(car->pricePerDay()), toString(car->status()),
                                      csv::formatMoney(car->totalIncome()),
                                      csv::formatMoney(car->maintenanceCost()),
                                      csv::formatMoney(car->netRevenue())})
                 << '\n';
        });
    audit("export.fleet", path);
    return true;
}

bool RentalManager::exportBookingReport(const std::string &path) const
{
    if (!permitted(Permission::EXPORT_REPORTS, "export.bookings"))
        return false;
    const std::filesystem::path parent = std::filesystem::path(path).parent_path();
    if (!parent.empty())
        std::filesystem::create_directories(parent);

    // The per-car heaps expose bookings in bucket order, not service
    // order — flatten, then sort for a stable, diff-friendly report.
    std::vector<const Reservation *> bookings;
    forEachCarSorted(
        [&](Car *car)
        { car->forEachReservation([&](const Reservation *r) { bookings.push_back(r); }); });
    std::sort(bookings.begin(), bookings.end(),
              [](const Reservation *a, const Reservation *b)
              {
                  if (a->startDate() != b->startDate())
                      return a->startDate() < b->startDate();
                  return a->id() < b->id();
              });

    std::ofstream file(path);
    if (!file)
        return false;

    file << "id,carName,customer,startDate,endDate,durationDays\n";
    for (const Reservation *r : bookings)
        file << csv::joinEscaped({std::to_string(r->id()),
                                  csv::escapeForSpreadsheet(r->car()->name()),
                                  csv::escapeForSpreadsheet(r->customer()->username()),
                                  Date::toISO(r->startDate()), Date::toISO(r->endDate()),
                                  std::to_string(r->durationDays())})
             << '\n';
    audit("export.bookings", path);
    return true;
}

bool RentalManager::exportLoyaltyReport(const std::string &path) const
{
    if (!permitted(Permission::EXPORT_REPORTS, "export.loyalty"))
        return false;
    const std::filesystem::path parent = std::filesystem::path(path).parent_path();
    if (!parent.empty())
        std::filesystem::create_directories(parent);

    std::ofstream file(path);
    if (!file)
        return false;

    // Username-sorted rows, so two exports of the same state are
    // byte-identical (the same diff-friendly rule as the fleet
    // sheet and the JSON report's member array).
    file << "username,tier,points,lifetimePoints,"
            "completedRentals,pointsToNextTier\n";
    forEachCustomerSorted(
        [&](const Customer *customer)
        {
            LoyaltyProfile profile;
            profile.points = customer->loyaltyPoints();
            profile.lifetimePoints = customer->lifetimePoints();
            profile.completedRentals = customer->completedRentals();
            file << csv::escapeForSpreadsheet(customer->username()) << ','
                 << toString(profile.tier()) << ',' << profile.points << ','
                 << profile.lifetimePoints << ',' << profile.completedRentals << ','
                 << profile.pointsToNextTier() << '\n';
        });
    audit("export.loyalty", path);
    return true;
}

/* ============================================================
 *  Persistence (CSV round-trip)
 * ============================================================ */

bool RentalManager::hasDataOnDisk(const std::string &dataDir) const
{
    std::ifstream users(dataDir + "/users.csv");
    return users.good();
}

/* ------------------------------------------------------------
 *  Saving (v3.15.0): every file is rendered in memory with the
 *  shared RFC 4180 codec, then swapped in atomically. Money keeps
 *  full precision (csv::formatNumber) instead of the six significant
 *  digits the default stream formatting used to keep.
 * ------------------------------------------------------------ */
bool RentalManager::saveData(const std::string &dataDir, std::string &errorOut) const
{
    using csv::escape;
    using csv::formatNumber;

    /* ---- users.csv (customer rows also carry loyalty, v2.7.0) ----
     * Username-sorted: the hash-table walk order depends on the bucket
     * layout, a sorted file is deterministic and diff-friendly. */
    std::ostringstream users;
    users << "username,salt,hash,role,blocked,failedLogins,balance"
             ",loyaltyPoints,lifetimePoints,completedRentals,licenseExpiry\n";
    std::vector<const User *> sortedUsers;
    userIndex_.forEach([&](const std::string &, User *u) { sortedUsers.push_back(u); });
    std::sort(sortedUsers.begin(), sortedUsers.end(),
              [](const User *a, const User *b) { return a->username() < b->username(); });
    for (const User *u : sortedUsers)
    {
        double balance = 0.0;
        int points = 0, lifetime = 0, rentals = 0;
        std::string licenseIso;
        if (u->role() == "Customer")
        {
            const Customer *c = static_cast<const Customer *>(u);
            balance = c->balance();
            points = c->loyaltyPoints();
            lifetime = c->lifetimePoints();
            rentals = c->completedRentals();
            if (c->licenseExpiry() > 0)
                licenseIso = Date::toISO(c->licenseExpiry());
        }
        users << csv::joinEscaped({escape(u->username()), escape(u->salt()),
                                   escape(u->passwordHash()), escape(u->role()),
                                   u->isBlocked() ? "1" : "0", std::to_string(u->failedLogins()),
                                   formatNumber(balance), std::to_string(points),
                                   std::to_string(lifetime), std::to_string(rentals), licenseIso})
              << '\n';
    }

    /* ---- cars.csv + maintenance.csv (insertion order) ---- */
    std::ostringstream cars;
    cars << "name,brand,pricePerDay,status,income,maintenanceCost"
            ",odometerKm,serviceIntervalKm,lastServiceKm\n";
    std::ostringstream maintenance;
    maintenance << "carName,date,description,cost\n";
    forEachCar(
        [&](Car *c)
        {
            cars << csv::joinEscaped(
                        {escape(c->name()), escape(c->brand()), formatNumber(c->pricePerDay()),
                         std::to_string(static_cast<int>(c->status())),
                         formatNumber(c->totalIncome()), formatNumber(c->maintenanceCost()),
                         std::to_string(c->odometerKm()), std::to_string(c->serviceIntervalKm()),
                         std::to_string(c->lastServiceKm())})
                 << '\n';
            for (const MaintenanceRecord &m : c->maintenanceLog())
                maintenance << csv::joinEscaped({escape(c->name()), escape(m.date),
                                                 escape(m.description), formatNumber(m.cost)})
                            << '\n';
        });

    /* ---- reservations.csv + waitlist.csv ---- */
    std::ostringstream reservations;
    reservations << "id,carName,customer,requestTime,startDate,endDate,seriesId\n";
    std::ostringstream waitlist;
    waitlist << "carName,customer,startDate,endDate,joinOrder\n";
    forEachCar(
        [&](Car *c)
        {
            // Service order within a car: diff-friendly and the order
            // the heap would hand the bookings out in anyway.
            std::vector<const Reservation *> queued;
            c->forEachReservation([&](const Reservation *r) { queued.push_back(r); });
            std::sort(queued.begin(), queued.end(), [](const Reservation *a, const Reservation *b)
                      { return a->hasHigherPriorityThan(b); });
            for (const Reservation *r : queued)
                reservations << csv::joinEscaped(
                                    {std::to_string(r->id()), escape(c->name()),
                                     escape(r->customer()->username()),
                                     std::to_string(r->requestTime()), Date::toISO(r->startDate()),
                                     Date::toISO(r->endDate()), std::to_string(r->seriesId())})
                             << '\n';

            std::vector<const WaitlistEntry *> wishes;
            c->forEachWaitlistEntry([&](const WaitlistEntry *e) { wishes.push_back(e); });
            std::sort(wishes.begin(), wishes.end(),
                      [](const WaitlistEntry *a, const WaitlistEntry *b)
                      { return a->hasHigherPriorityThan(b); });
            for (const WaitlistEntry *e : wishes)
                waitlist << csv::joinEscaped({escape(c->name()), escape(e->customer()->username()),
                                              Date::toISO(e->startDate()),
                                              Date::toISO(e->endDate()),
                                              std::to_string(e->joinOrder())})
                         << '\n';
        });

    const std::string contents[7] = {users.str(),     cars.str(),        reservations.str(),
                                     waitlist.str(),  maintenance.str(), auditLog_.toCSV(),
                                     history_.toCSV()};
    for (std::size_t i = 0; i < 7; ++i)
    {
        std::string error;
        if (!writeFileAtomically(dataDir + "/" + kStateFiles[i], contents[i], error))
        {
            errorOut = error;
            return false;
        }
    }
    return true;
}

bool RentalManager::saveData(const std::string &dataDir) const
{
    std::string ignored;
    return saveData(dataDir, ignored);
}

/* ------------------------------------------------------------
 *  Loading (v3.15.0): one tolerant pass per file. A row whose
 *  identity is broken (unknown role, duplicate key, dangling
 *  reference, impossible dates, overlapping booking) is skipped;
 *  a damaged counter falls back to a safe default. Both are
 *  recorded in the LoadReport — nothing throws, nothing crashes.
 * ------------------------------------------------------------ */
namespace
{

/// Open `path` (binary, so CRLF files reach the reader intact) for the
/// shared CSV reader. False when the file is absent - always a legal
/// state here: every file but users.csv is optional.
bool openCsv(const std::string &path, std::ifstream &file)
{
    file.open(path, std::ios::binary);
    return static_cast<bool>(file);
}

/// "fieldname 'value'" fragment for load messages, truncated so a
/// corrupt multi-kilobyte field cannot flood the console.
std::string showField(const std::string &value)
{
    std::string shown = value.size() > 40 ? value.substr(0, 40) + "..." : value;
    for (char &c : shown)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F)
            c = '?';
    return "'" + shown + "'";
}

} // namespace

void RentalManager::noteLoadProblem(const std::string &file, std::size_t line,
                                    const std::string &what, bool rowSkipped)
{
    if (rowSkipped)
        ++loadReport_.rowsSkipped;
    else
        ++loadReport_.fieldsRepaired;
    constexpr std::size_t kMaxMessages = 50;
    if (loadReport_.messages.size() < kMaxMessages)
        loadReport_.messages.push_back(file + ":" + std::to_string(line) + ": " + what +
                                       (rowSkipped ? " - row skipped" : " - default used"));
}

void RentalManager::loadUsers(const std::string &path)
{
    std::ifstream file;
    if (!openCsv(path, file))
        return;
    csv::Reader reader(file);
    std::vector<std::string> f;
    reader.next(f); // header
    while (reader.next(f))
    {
        if (csv::isBlankRecord(f))
            continue;
        const std::size_t line = reader.recordLine();
        // Legacy shapes: 7 columns (pre-2.7.0), 10 (pre-3.12.0), 11.
        if (f.size() < 7)
        {
            noteLoadProblem("users.csv", line, "too few columns", true);
            continue;
        }
        f.resize(11);
        const std::string &username = f[0];
        const std::string &role = f[3];
        if (username.empty())
        {
            noteLoadProblem("users.csv", line, "empty username", true);
            continue;
        }
        if (role != "Customer" && role != "Staff" && role != "Manager")
        {
            noteLoadProblem("users.csv", line, "unknown role " + showField(role), true);
            continue;
        }
        if (userIndex_.contains(username))
        {
            noteLoadProblem("users.csv", line, "duplicate username " + showField(username), true);
            continue;
        }

        int failedLogins = 0;
        if (!csv::parseInt(f[5], failedLogins) || failedLogins < 0)
        {
            noteLoadProblem("users.csv", line, "bad failedLogins " + showField(f[5]), false);
            failedLogins = 0;
        }

        User *user = nullptr;
        if (role == "Customer")
        {
            Customer *c = new Customer(username);
            double balance = 0.0;
            if (!csv::parseDouble(f[6], balance))
            {
                noteLoadProblem("users.csv", line, "bad balance " + showField(f[6]), false);
                balance = 0.0;
            }
            c->setBalance(balance);

            // Loyalty columns since v2.7.0 - absent on legacy rows,
            // which default to all-zero (the pre-2.7.0 behaviour).
            int counters[3] = {0, 0, 0};
            for (int k = 0; k < 3; ++k)
            {
                const std::string &text = f[7 + k];
                if (text.empty())
                    continue;
                if (!csv::parseInt(text, counters[k]) || counters[k] < 0)
                {
                    noteLoadProblem("users.csv", line, "bad loyalty counter " + showField(text),
                                    false);
                    counters[k] = 0;
                }
            }
            c->restoreLoyalty(counters[0], counters[1], counters[2]);

            // License expiry since v3.12.0 - absent on legacy rows,
            // which stay unchecked (expiry serial 0).
            int expirySerial = 0;
            if (!f[10].empty() && !Date::parseISO(f[10], expirySerial))
            {
                noteLoadProblem("users.csv", line, "bad licenseExpiry " + showField(f[10]), false);
                expirySerial = 0;
            }
            c->setLicenseExpiry(expirySerial);
            user = c;
        }
        else if (role == "Staff")
            user = new Staff(username);
        else
            user = new Manager(username);

        user->restoreCredentials(f[1], f[2], f[4] == "1", failedLogins);
        userIndex_.insert(username, user);
    }
}

void RentalManager::loadCars(const std::string &path)
{
    std::ifstream file;
    if (!openCsv(path, file))
        return;
    csv::Reader reader(file);
    std::vector<std::string> f;
    reader.next(f); // header
    while (reader.next(f))
    {
        if (csv::isBlankRecord(f))
            continue;
        const std::size_t line = reader.recordLine();
        // Legacy shape: 6 columns (pre-3.12.0) - the service columns
        // default to 0 km / 10000 km / never serviced.
        if (f.size() < 6)
        {
            noteLoadProblem("cars.csv", line, "too few columns", true);
            continue;
        }
        f.resize(9);
        const std::string &name = f[0];
        if (name.empty())
        {
            noteLoadProblem("cars.csv", line, "empty car name", true);
            continue;
        }
        if (carIndex_.contains(name))
        {
            noteLoadProblem("cars.csv", line, "duplicate car " + showField(name), true);
            continue;
        }
        double price = 0.0;
        if (!csv::parseDouble(f[2], price) || price < 0.0)
        {
            noteLoadProblem("cars.csv", line, "bad pricePerDay " + showField(f[2]), true);
            continue;
        }

        Car *car = new Car(name, f[1], price);

        int status = 0;
        if (!csv::parseInt(f[3], status) || status < 0 || status > 3)
        {
            // Out-of-range statuses used to index the analytics arrays
            // out of bounds; the queue decides the status below.
            noteLoadProblem("cars.csv", line, "bad status " + showField(f[3]), false);
            status = 0;
        }
        car->setStatus(static_cast<CarStatus>(status));

        double income = 0.0, maintenanceCost = 0.0;
        if (!csv::parseDouble(f[4], income))
        {
            noteLoadProblem("cars.csv", line, "bad income " + showField(f[4]), false);
            income = 0.0;
        }
        if (!csv::parseDouble(f[5], maintenanceCost) || maintenanceCost < 0.0)
        {
            noteLoadProblem("cars.csv", line, "bad maintenanceCost " + showField(f[5]), false);
            maintenanceCost = 0.0;
        }
        car->addIncome(income);
        car->addMaintenanceCost(maintenanceCost);

        int service[3] = {0, 10000, 0};
        for (int k = 0; k < 3; ++k)
        {
            const std::string &text = f[6 + k];
            int value = service[k];
            if (!text.empty() && (!csv::parseInt(text, value) || value < 0))
            {
                noteLoadProblem("cars.csv", line, "bad service column " + showField(text), false);
                value = service[k];
            }
            service[k] = value;
        }
        car->restoreService(service[0], service[1], service[2]);

        carIndex_.insert(name, car);
        carOrder_.pushBack(name);
    }
}

void RentalManager::loadReservations(const std::string &path)
{
    std::ifstream file;
    if (!openCsv(path, file))
        return;
    csv::Reader reader(file);
    std::vector<std::string> f;
    // Ids seen so far: the project's own hash table keeps the duplicate
    // check O(1) per row (a linear scan made a 10k-row load quadratic).
    HashTable<int, char> seenIds;
    reader.next(f); // header
    while (reader.next(f))
    {
        if (csv::isBlankRecord(f))
            continue;
        const std::size_t line = reader.recordLine();
        // Legacy shape: 6 columns (pre-3.0.0) - seriesId loads as 0.
        if (f.size() < 6)
        {
            noteLoadProblem("reservations.csv", line, "too few columns", true);
            continue;
        }
        f.resize(7);

        int id = 0;
        if (!csv::parseInt(f[0], id) || id < 1)
        {
            noteLoadProblem("reservations.csv", line, "bad id " + showField(f[0]), true);
            continue;
        }
        if (seenIds.contains(id))
        {
            noteLoadProblem("reservations.csv", line, "duplicate id " + showField(f[0]), true);
            continue;
        }

        Car **carSlot = carIndex_.find(f[1]);
        User **userSlot = userIndex_.find(f[2]);
        if (!carSlot || !userSlot)
        {
            noteLoadProblem("reservations.csv", line, "unknown car or customer", true);
            continue;
        }
        // Only customers can hold bookings. Before v3.15.0 a row naming
        // a Staff/Manager account was static_cast to Customer and the
        // next return wrote past the end of that object.
        if ((*userSlot)->role() != "Customer")
        {
            noteLoadProblem("reservations.csv", line, showField(f[2]) + " is not a customer", true);
            continue;
        }

        // startDate/endDate: ISO dates since 2.3.0, day numbers
        // before that — accept both so old data files keep loading.
        int start = 0, end = 0;
        if (!Date::parseFlexible(f[4], start) || !Date::parseFlexible(f[5], end) || start > end)
        {
            noteLoadProblem("reservations.csv", line, "bad date range", true);
            continue;
        }
        Car *car = *carSlot;
        if (car->hasOverlap(start, end))
        {
            // The scheduler's double-booking guarantee must hold.
            noteLoadProblem("reservations.csv", line,
                            "overlaps another booking on " + showField(f[1]), true);
            continue;
        }

        int requestTime = id;
        if (!csv::parseInt(f[3], requestTime))
        {
            noteLoadProblem("reservations.csv", line, "bad requestTime " + showField(f[3]), false);
            requestTime = id;
        }
        int seriesId = 0;
        if (!f[6].empty() && (!csv::parseInt(f[6], seriesId) || seriesId < 0))
        {
            noteLoadProblem("reservations.csv", line, "bad seriesId " + showField(f[6]), false);
            seriesId = 0;
        }

        Reservation *r =
            new Reservation(static_cast<Customer *>(*userSlot), car, id, requestTime, start, end);
        r->setSeriesId(seriesId);
        car->reinsertReservation(r);
        seenIds.insert(id, 1);
        reservationCounter_ = std::max(reservationCounter_, id);
        seriesCounter_ = std::max(seriesCounter_, seriesId);
    }
}

void RentalManager::loadWaitlist(const std::string &path)
{
    std::ifstream file;
    if (!openCsv(path, file))
        return; // absent on fresh installs and pre-2.6.0 saves
    csv::Reader reader(file);
    std::vector<std::string> f;
    reader.next(f); // header
    while (reader.next(f))
    {
        if (csv::isBlankRecord(f))
            continue;
        const std::size_t line = reader.recordLine();
        if (f.size() < 5)
        {
            noteLoadProblem("waitlist.csv", line, "too few columns", true);
            continue;
        }
        Car **carSlot = carIndex_.find(f[0]);
        User **userSlot = userIndex_.find(f[1]);
        if (!carSlot || !userSlot || (*userSlot)->role() != "Customer")
        {
            noteLoadProblem("waitlist.csv", line, "unknown car or customer", true);
            continue;
        }
        int start = 0, end = 0;
        if (!Date::parseFlexible(f[2], start) || !Date::parseFlexible(f[3], end) || start > end)
        {
            noteLoadProblem("waitlist.csv", line, "bad date range", true);
            continue;
        }
        int order = 0;
        if (!csv::parseInt(f[4], order) || order < 1)
        {
            noteLoadProblem("waitlist.csv", line, "bad joinOrder " + showField(f[4]), false);
            order = waitlistCounter_ + 1;
        }
        waitlistCounter_ = std::max(waitlistCounter_, order);
        (*carSlot)->reinsertWaitlistEntry(
            new WaitlistEntry(static_cast<Customer *>(*userSlot), *carSlot, order, start, end));
    }
}

void RentalManager::loadMaintenance(const std::string &path)
{
    std::ifstream file;
    if (!openCsv(path, file))
        return; // absent before v3.15.0: the cost totals in cars.csv still load
    csv::Reader reader(file);
    std::vector<std::string> f;
    reader.next(f); // header
    while (reader.next(f))
    {
        if (csv::isBlankRecord(f))
            continue;
        const std::size_t line = reader.recordLine();
        double cost = 0.0;
        if (f.size() < 4 || !csv::parseDouble(f[3], cost) || cost < 0.0)
        {
            noteLoadProblem("maintenance.csv", line, "malformed record", true);
            continue;
        }
        Car **carSlot = carIndex_.find(f[0]);
        if (!carSlot)
        {
            noteLoadProblem("maintenance.csv", line, "unknown car " + showField(f[0]), true);
            continue;
        }
        (*carSlot)->restoreMaintenanceRecord(f[1], f[2], cost);
    }
}

/// After loading, every car's status must agree with its queue: the
/// status column is advisory, the bookings are the truth.
void RentalManager::reconcileCarStatuses()
{
    forEachCar(
        [&](Car *car)
        {
            if (car->status() == CarStatus::Maintenance)
                return;
            if (car->status() == CarStatus::Rented && !car->hasReservations())
            {
                // Out with a customer, but the active booking is gone:
                // nothing could ever process the return.
                noteLoadProblem("cars.csv", 0,
                                showField(car->name()) + " is RENTED without an active booking",
                                false);
                car->setStatus(CarStatus::Available);
                return;
            }
            if (car->status() != CarStatus::Rented)
                car->refreshStatus();
        });
}

bool RentalManager::loadData(const std::string &dataDir)
{
    clearAll();
    loadReport_ = LoadReport{};

    std::ifstream probe(dataDir + "/users.csv", std::ios::binary);
    if (!probe)
        return false; // fresh install - the caller seeds the demo state
    probe.close();

    auditLog_.loadCSV(dataDir + "/audit_log.csv"); // absent on fresh runs
    std::size_t historySkipped = 0;
    history_.loadCSV(dataDir + "/rental_history.csv", &historySkipped);
    for (std::size_t i = 0; i < historySkipped; ++i)
        noteLoadProblem("rental_history.csv", 0, "malformed ledger record", true);

    // Users first (bookings reference them), then cars, bookings,
    // wishes and the maintenance records.
    loadUsers(dataDir + "/users.csv");
    loadCars(dataDir + "/cars.csv");
    loadReservations(dataDir + "/reservations.csv");
    loadWaitlist(dataDir + "/waitlist.csv");
    loadMaintenance(dataDir + "/maintenance.csv");
    reconcileCarStatuses();

    // Skipped rows disappear from disk at the next save - keep the
    // untouched originals first.
    if (loadReport_.rowsSkipped > 0)
    {
        std::time_t now = std::time(nullptr);
        std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &now);
#else
        localtime_r(&now, &tm);
#endif
        char stamp[32];
        std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm);
        const std::string copyDir = dataDir + "/backups/load-repair-" + stamp;
        std::error_code ec;
        std::filesystem::create_directories(copyDir, ec);
        int copied = 0;
        for (const char *name : kStateFiles)
        {
            const std::filesystem::path from = std::filesystem::path(dataDir) / name;
            std::error_code copyEc;
            if (std::filesystem::exists(from, copyEc) &&
                std::filesystem::copy_file(from, std::filesystem::path(copyDir) / name,
                                           std::filesystem::copy_options::overwrite_existing,
                                           copyEc))
                ++copied;
        }
        if (copied > 0)
            loadReport_.preservedCopy = copyDir;
    }
    return true;
}

void RentalManager::seedDemoData()
{
    // Demo accounts (documented in the README) -------------------
    // Their passwords are public, so their production-strength hashes
    // (PBKDF2-HMAC-SHA256, 600,000 iterations) are precomputed - computed
    // independently with Python's hashlib - instead of being derived at
    // startup: first runs, the guided demo and the browser demo start
    // without three ~0.4 s derivations. When a test has lowered the
    // iteration count the hashes are derived the normal way.
    struct DemoAccount
    {
        const char *username;
        const char *password;
        const char *salt;
        const char *digest; // pbkdf2Hex(salt, password, DEFAULT_ITERATIONS)
    };
    static const DemoAccount kAdmin = {
        "admin", "manager123", "fbdaf47373800822d809ba6e7ce48ba7",
        "ff2762a582125261a11c68c9aa82ccfd9edab1a20aa34233b3931d48749b7e79"};
    static const DemoAccount kSara = {
        "sara", "staff123", "324cb9bfa7222f476abc28f8e0d55713",
        "d47bfb29df035d7f5e274af9174889bb833744d251948c4de1bc65a6106f753d"};
    static const DemoAccount kAli = {
        "ali", "customer123", "02989e225d83ca51405150831a21153f",
        "9dc216c44f5473e18b2ef365bbe62736422bbe43aff72573ee71e93e10083236"};
    auto seedCredentials = [](User *u, const DemoAccount &account)
    {
        if (User::currentIterations() == User::DEFAULT_ITERATIONS)
            u->restoreCredentials(account.salt,
                                  "pbkdf2_sha256$" + std::to_string(User::DEFAULT_ITERATIONS) +
                                      "$" + account.digest,
                                  false, 0);
        else
            u->setPassword(account.password);
    };

    User *admin = new Manager(kAdmin.username);
    seedCredentials(admin, kAdmin);
    userIndex_.insert(admin->username(), admin);
    User *sara = new Staff(kSara.username);
    seedCredentials(sara, kSara);
    userIndex_.insert(sara->username(), sara);

    // ali is a returning customer: Silver tier with points to
    // spend, so the loyalty screens have something to show.
    Customer *ali = new Customer(kAli.username);
    seedCredentials(ali, kAli);
    ali->restoreLoyalty(340, 340, 3);
    userIndex_.insert(ali->username(), ali);

    // Demo fleet ---------------------------------------------------
    struct SeedCar
    {
        const char *name, *brand;
        double price;
    };
    const SeedCar fleet[] = {{"Pride 131", "Saipa", 30.0},     {"Quick R", "Saipa", 35.0},
                             {"Peugeot 206", "Peugeot", 45.0}, {"Peugeot Pars", "Peugeot", 60.0},
                             {"Samand LX", "IKCO", 50.0},      {"Dena Plus", "IKCO", 55.0},
                             {"Benz C200", "Mercedes", 180.0}, {"Tucson 2023", "Hyundai", 120.0}};

    for (const SeedCar &s : fleet)
        addCar(new Car(s.name, s.brand, s.price));
}
