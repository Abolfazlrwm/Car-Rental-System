#ifndef CAR_H
#define CAR_H

#include <string>
#include <vector>

#include "../basic_structures/PriorityQueue.h"
#include "Reservation.h"
#include "WaitlistEntry.h"

/**
 * ============================================================
 *  Car
 * ============================================================
 *  A rentable vehicle plus everything attached to it:
 *    - a PriorityQueue<Reservation*> booking schedule
 *    - an income ledger (rent revenue)
 *    - a maintenance history log
 *
 *  Lifecycle of the reservation queue:
 *    reserve()    -> enqueue booking, status becomes RESERVED
 *    deliver()    -> front booking is being served, status RENTED
 *    complete()   -> dequeue front booking (return processed)
 *
 *  Since v2.6.0 every car also carries a WAITLIST — its own
 *  PriorityQueue of WaitlistEntry wishes that could not be booked
 *  directly. When a window frees up, takeBestWaitlistEntry()
 *  hands the best-fitting wish back so the facade can turn it
 *  into a real booking.
 *
 *  Ownership: the Car OWNS its Reservation objects and its
 *  WaitlistEntry objects (both are deleted when dequeued or when
 *  the car is destroyed), but it does NOT own the Customer
 *  objects they point to.
 * ============================================================
 */
enum class CarStatus
{
    Available,
    Reserved,
    Rented,
    Maintenance
};

/// Human-readable status names (used in the CLI and in CSV files).
std::string toString(CarStatus status);

/// One completed or scheduled maintenance intervention.
struct MaintenanceRecord
{
    std::string date;
    std::string description;
    double cost;

    MaintenanceRecord(const std::string &d, const std::string &desc, double c)
        : date(d), description(desc), cost(c)
    {
    }
};

class Car
{
  public:
    Car(const std::string &name, const std::string &brand, double pricePerDay);
    ~Car();

    // Cars are owned by the AVL index; copying is disabled.
    Car(const Car &) = delete;
    Car &operator=(const Car &) = delete;

    /* ---------------- Basic getters ---------------- */
    const std::string &name() const { return name_; }
    const std::string &brand() const { return brand_; }
    double pricePerDay() const { return pricePerDay_; }
    void setPricePerDay(double rate) { pricePerDay_ = rate; } // facade validates (v3.15.0)
    CarStatus status() const { return status_; }
    void setStatus(CarStatus s) { status_ = s; }
    bool isAvailableForBooking() const
    {
        return status_ == CarStatus::Available || status_ == CarStatus::Reserved;
    }

    /* ---------------- Money ---------------- */
    double totalIncome() const { return totalIncome_; }
    double maintenanceCost() const { return maintenanceCost_; }
    double netRevenue() const { return totalIncome_ - maintenanceCost_; }
    void addIncome(double amount) { totalIncome_ += amount; }
    void addMaintenanceCost(double amount) { maintenanceCost_ += amount; }

    /* ---------------- Reservation schedule ---------------- */

    /// Enqueue a booking (assumes overlap has already been rejected).
    void reserve(Reservation *r);

    /// True when any queued booking clashes with [start..end].
    bool hasOverlap(int start, int end) const;

    bool hasReservations() const { return !queue_.empty(); }
    std::size_t reservationCount() const { return queue_.size(); }

    /// The booking that will be served next (earliest pickup). nullptr if none.
    Reservation *currentReservation() const { return queue_.empty() ? nullptr : queue_.peek(); }

    /// Dequeue and RETURN the served booking — the caller (RentalManager)
    /// reads its data for the invoice, then deletes it.
    Reservation *completeReservation() { return queue_.extractMin(); }

    /// Destroy a booking that belongs to this car (data cleanup / imports).
    void dropReservation(Reservation *r);

    /// Take a booking OUT of the schedule WITHOUT freeing it
    /// (v3.2.0): the reschedule flow lifts a booking off the heap
    /// so its old slot cannot stand in the way of its own new
    /// dates, then either re-inserts it (moved) or puts it back
    /// untouched (refused). Ownership stays with the car.
    void takeReservation(Reservation *r);

    /// Bookings whose customer matches `username` (for "my reservations").
    std::vector<Reservation *> reservationsOf(const std::string &username) const;

    /// Re-insert a booking (used when restoring state from CSV).
    void reinsertReservation(Reservation *r);

    /* ---------------- Waitlist (v2.6.0) ---------------- */

    /// Queue a customer wish (the facade rejects direct bookings and
    /// duplicates before calling this).
    void enqueueWaitlistEntry(WaitlistEntry *e);

    /// How many customers are waiting for this car.
    std::size_t waitlistCount() const { return waitlist_.size(); }

    /// Visit every waitlist entry in heap order (used by "my
    /// waitlist", the CSV writer and duplicate checks).
    void forEachWaitlistEntry(const std::function<void(WaitlistEntry *)> &fn) const
    {
        waitlist_.forEach([&](WaitlistEntry *e) { fn(e); });
    }

    /// Remove and RETURN the highest-priority wish whose desired
    /// range still fits the schedule (no overlap with queued
    /// bookings) and passes `eligible` when one is given (v3.15.0:
    /// the facade re-checks the driving license). Wishes that do not
    /// qualify stay queued. nullptr when nothing qualifies. Ownership
    /// of the entry moves to the caller.
    WaitlistEntry *
    takeBestWaitlistEntry(const std::function<bool(const WaitlistEntry *)> &eligible = nullptr);

    /// Remove every wish filed by `username` and hand the entries
    /// back (caller deletes them). Empty when they wait for nothing.
    std::vector<WaitlistEntry *> takeWaitlistEntriesFor(const std::string &username);

    /// Re-insert a wish (used when restoring state from CSV).
    void reinsertWaitlistEntry(WaitlistEntry *e) { waitlist_.insert(e); }

    /// Read-only visit of every queued booking (used by CSV export).
    void forEachReservation(const std::function<void(const Reservation *)> &fn) const
    {
        queue_.forEach([&](const Reservation *r) { fn(r); });
    }

    /// Refresh status based on the queue: empty -> Available, else Reserved.
    void refreshStatus();

    /* ---------------- Odometer & service interval (v3.12.0) ---------------- */
    int odometerKm() const { return odometerKm_; }
    int serviceIntervalKm() const { return serviceIntervalKm_; }
    int lastServiceKm() const { return lastServiceKm_; }

    /// Distance driven since the last recorded service.
    int kmSinceService() const { return odometerKm_ - lastServiceKm_; }

    /// Positive: km left until the next service. Negative: overdue by.
    int kmToService() const { return serviceIntervalKm_ - kmSinceService(); }
    bool serviceOverdue() const { return kmToService() < 0; }

    /// Advance the odometer; readings that would run backwards are refused.
    bool recordOdometer(int km)
    {
        if (km < odometerKm_)
            return false;
        odometerKm_ = km;
        return true;
    }
    void markServiced() { lastServiceKm_ = odometerKm_; }

    /// Restore a saved cars.csv row. Legacy rows (pre-3.12.0) carry no
    /// service columns and default to 0 km / 10000 km / never serviced,
    /// so an old fleet loads as "nothing due".
    void restoreService(int odometer, int interval, int lastService)
    {
        odometerKm_ = odometer;
        serviceIntervalKm_ = interval;
        lastServiceKm_ = lastService;
    }

    /* ---------------- Maintenance ---------------- */
    void addMaintenanceLog(const std::string &date, const std::string &description, double cost);
    const std::vector<MaintenanceRecord> &maintenanceLog() const { return maintenanceLog_; }

    /// Re-attach a saved maintenance record (data/maintenance.csv,
    /// v3.15.0) WITHOUT touching the cost ledger: the cumulative
    /// maintenanceCost is restored from cars.csv, so replaying the
    /// records through addMaintenanceLog() would count them twice.
    void restoreMaintenanceRecord(const std::string &date, const std::string &description,
                                  double cost)
    {
        maintenanceLog_.emplace_back(date, description, cost);
    }

  private:
    std::string name_;
    std::string brand_;
    double pricePerDay_;
    CarStatus status_;
    double totalIncome_;
    double maintenanceCost_;

    PriorityQueue<Reservation *> queue_;
    PriorityQueue<WaitlistEntry *> waitlist_;
    std::vector<MaintenanceRecord> maintenanceLog_;

    int odometerKm_ = 0;
    int serviceIntervalKm_ = 10000;
    int lastServiceKm_ = 0;
};

#endif // CAR_H
