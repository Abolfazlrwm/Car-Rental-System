#ifndef MENUS_H
#define MENUS_H

#include <cstddef>

/**
 * ============================================================
 *  Menus — the console menus as data   (v3.15.0)
 * ============================================================
 *  Each menu used to be ONE string literal handed to the
 *  translator. Appending options 22-24 to the manager menu in
 *  v3.12.0 silently changed that key, so the Persian UI has shown
 *  the entire manager menu in English ever since — and the i18n
 *  test kept passing because it pinned the old key.
 *
 *  Now every option is an item of its own: a group heading, the
 *  stable option number and a label, translated one by one. The
 *  console prints the groups in order; the unit suite checks that
 *  every label and heading of every menu has a Persian
 *  translation, so a new option can never drop a whole menu back
 *  to English again.
 *
 *  Option NUMBERS are a contract (scripts, the guided demo, muscle
 *  memory) and never change; new options get the next free number.
 * ============================================================
 */
namespace menus
{

struct Item
{
    const char *group; // heading the item is listed under
    int number;        // what the user types
    const char *label; // translated through i18n::tr
};

inline constexpr Item kCustomer[] = {
    {"Bookings", 3, "My reservations"},
    {"Bookings", 4, "Make a reservation"},
    {"Bookings", 8, "Renew a rental"},
    {"Bookings", 13, "Change a booking (move dates)"},
    {"Bookings", 14, "Cancel a booking"},
    {"Find a car", 1, "View fleet"},
    {"Find a car", 2, "Search car by name"},
    {"Find a car", 5, "Find cars free for a date range"},
    {"Waitlist", 6, "Join a waitlist"},
    {"Waitlist", 7, "My waitlist (leave)"},
    {"Bill & loyalty", 9, "Pay my bill"},
    {"Bill & loyalty", 10, "My loyalty card"},
    {"Bill & loyalty", 11, "Redeem points on my bill"},
    {"Account", 15, "Change my password"},
    {"Account", 12, "Logout"},
};

inline constexpr Item kStaff[] = {
    {"Front desk", 3, "Deliver car to customer"},
    {"Front desk", 4, "Process car return (with penalty)"},
    {"Front desk", 8, "Serve waitlist now"},
    {"Fleet", 1, "View fleet"},
    {"Fleet", 2, "Search car by name"},
    {"Fleet", 5, "Send car to maintenance"},
    {"Fleet", 6, "Finish maintenance"},
    {"Fleet", 7, "Show maintenance history"},
    {"Account", 10, "Change my password"},
    {"Account", 9, "Logout"},
};

inline constexpr Item kManager[] = {
    {"Fleet", 1, "Add car"},
    {"Fleet", 2, "View fleet (insertion order)"},
    {"Fleet", 3, "View fleet (sorted by name - AVL index)"},
    {"Fleet", 4, "Search fleet by keyword"},
    {"Fleet", 23, "Fleet service (odometer & status)"},
    {"Fleet", 28, "Change a car's daily rate"},
    {"Fleet", 29, "Retire a car from the fleet"},
    {"People", 27, "User directory"},
    {"People", 13, "Create staff account"},
    {"People", 11, "Block user"},
    {"People", 12, "Unblock user"},
    {"People", 26, "Reset a user's password"},
    {"People", 22, "Driving licenses (review & record)"},
    {"Reports", 5, "Fleet statistics"},
    {"Reports", 6, "Fleet analytics dashboard"},
    {"Reports", 7, "Audit log (who did what)"},
    {"Reports", 8, "Loyalty program overview"},
    {"Reports", 9, "Income report"},
    {"Reports", 17, "Monthly report (revenue & bookings)"},
    {"Reports", 10, "Export CSV & JSON reports"},
    {"Reports", 18, "Save monthly report as PNG"},
    {"Reports", 19, "Save loyalty overview as PNG"},
    {"Reports", 20, "Save analytics dashboard as PNG"},
    {"Reports", 21, "Save all three reports as one PDF"},
    {"Data", 14, "Save data to disk"},
    {"Data", 24, "Back up data files now"},
    {"Account", 25, "Change my password"},
    {"Account", 15, "Save & logout"},
    {"Account", 16, "Exit program"},
};

/// Highest option number of a menu - the readMenuChoice() bound.
template <std::size_t N>
constexpr int maxNumber(const Item (&items)[N])
{
    int highest = 0;
    for (std::size_t i = 0; i < N; ++i)
        if (items[i].number > highest)
            highest = items[i].number;
    return highest;
}

/// True when every number 1..maxNumber appears exactly once - the
/// menus are contiguous, so readMenuChoice(1, maxNumber) never
/// accepts a number without an action.
template <std::size_t N>
constexpr bool isContiguous(const Item (&items)[N])
{
    const int highest = maxNumber(items);
    if (highest != static_cast<int>(N))
        return false;
    for (int number = 1; number <= highest; ++number)
    {
        int seen = 0;
        for (std::size_t i = 0; i < N; ++i)
            if (items[i].number == number)
                ++seen;
        if (seen != 1)
            return false;
    }
    return true;
}

static_assert(isContiguous(kCustomer), "customer menu numbers must be 1..N, each once");
static_assert(isContiguous(kStaff), "staff menu numbers must be 1..N, each once");
static_assert(isContiguous(kManager), "manager menu numbers must be 1..N, each once");

} // namespace menus

#endif // MENUS_H
