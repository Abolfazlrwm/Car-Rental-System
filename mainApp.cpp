/**
 * ============================================================
 *  Car Rental Management System — Console Application
 * ============================================================
 *  Entry point: runs the interactive CLI on top of RentalManager.
 *
 *  Robustness rules enforced here (all missing in the original):
 *    - every prompt uses getline-based helpers, so input never
 *      desynchronizes and values with SPACES are accepted;
 *    - numeric prompts re-ask until the value is a valid number;
 *    - EOF / broken input terminates the loop cleanly instead
 *      of spinning forever.
 *
 *  Colors are ANSI-based and automatically disabled when the
 *  output is not a terminal (piping / redirection / CI logs).
 * ============================================================
 */

#include <cstdio>
#include <cstdlib> // NO_COLOR environment variable
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>

#ifdef _WIN32
#include <io.h>
#define NOMINMAX // windows.h min/max macros break std::max/std::min below
#include <windows.h>
#define IS_TTY _isatty(_fileno(stdout))
#define IS_STDIN_TTY _isatty(_fileno(stdin))
#else
#include <csignal>
#include <termios.h>
#include <unistd.h>
#define IS_TTY isatty(STDOUT_FILENO)
#define IS_STDIN_TTY isatty(STDIN_FILENO)
#endif

#include "manager_system/Analytics.h"
#include "manager_system/Cli.h"
#include "manager_system/Csv.h"
#include "manager_system/Date.h"
#include "manager_system/I18n.h"
#include "manager_system/JsonExport.h"
#include "manager_system/Loyalty.h"
#include "manager_system/Menus.h"
#include "manager_system/MonthlyReport.h"
#include "manager_system/Pdf.h"
#include "manager_system/Png.h"
#include "manager_system/Pricing.h"
#include "manager_system/Recurring.h"
#include "manager_system/RentalManager.h"
#include "manager_system/RestServer.h"

/* Program version, reported by --version / --help. */
static const char *APP_VERSION = "3.14.0";

/* ============================================================
 *  Terminal colors (no-ops when stdout is piped)
 * ============================================================ */

/* Colors start on for terminals (and the browser terminal); --no-color
 * or a NO_COLOR environment variable (no-color.org) turns them off. */
static bool g_colors = IS_TTY;

static std::string colorize(const std::string &text, const char *code)
{
    return g_colors ? std::string(code) + text + "\033[0m" : text;
}

static std::string bold(const std::string &s)
{
    return colorize(s, "\033[1m");
}
static std::string green(const std::string &s)
{
    return colorize(s, "\033[32m");
}
static std::string red(const std::string &s)
{
    return colorize(s, "\033[31m");
}
static std::string yellow(const std::string &s)
{
    return colorize(s, "\033[33m");
}
static std::string cyan(const std::string &s)
{
    return colorize(s, "\033[36m");
}

/* ============================================================
 *  Guided demo (v3.4.0) — `--demo` plays one full shift at the
 *  rental desk by feeding the very same readLine() a scripted
 *  sequence of keystrokes, with a narration banner before each
 *  beat and small pauses: book -> change a booking -> deliver ->
 *  late return with penalty -> manager reports.
 *
 *  Design notes:
 *    - one implementation serves desktop and browser: the pause
 *      is a thread sleep on desktop and an Asyncify sleep in the
 *      wasm build, and the script flows through the same
 *      readLine() a human types into;
 *    - it runs on a FRESH in-memory fleet — nothing is loaded
 *      from ./data and nothing is written back, so a presenter
 *      can run it anywhere without side effects;
 *    - if the script ever runs dry (menu drift), readLine falls
 *      through to normal interactive input — the demo hands the
 *      keyboard back instead of hanging or crashing.
 * ============================================================ */
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#else
#include <chrono>
#include <thread>
#endif
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

struct DemoStep
{
    std::string narration; /// banner printed BEFORE this input ("" = none)
    std::string line;      /// line fed to readLine (as if typed)
};

static bool g_demoOn = false; /// --demo was requested

/// (v3.15.0) Set once standard input is exhausted (EOF, closed pipe,
/// hung-up terminal). Before this flag, EOF made readMenuChoice answer
/// the LAST menu option forever: a closed stdin spun the customer menu
/// ~75,000 times a second and made the manager menu write a new backup
/// directory every second until the disk filled up.
static bool g_inputClosed = false;
static std::vector<DemoStep> g_demoScript;
static std::size_t g_demoCursor = 0;

/// Portable pause: Asyncify sleep in the browser, thread sleep on desktop.
static void demoPause(int ms)
{
#ifdef __EMSCRIPTEN__
    emscripten_sleep(ms);
#else
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
#endif
}

/// Narration between beats: multi-line blocks print as-is, single
/// lines get the "DEMO ·" banner.
static void demoSay(const std::string &scene)
{
    if (scene.find('\n') != std::string::npos)
        std::cout << cyan(scene) << "\n";
    else
        std::cout << "\n" << cyan("  ===== DEMO · " + scene + " =====") << "\n";
    std::cout.flush();
    demoPause(1100);
}

/// Pop the next scripted line, narrating and echoing it like a real
/// keystroke. False when not in demo mode or the script is over.
static bool demoNext(const std::string &prompt, std::string &out)
{
    if (!g_demoOn || g_demoCursor >= g_demoScript.size())
        return false;
    const DemoStep &st = g_demoScript[g_demoCursor++];
    if (!st.narration.empty())
        demoSay(st.narration);
    std::cout << prompt;
    std::cout.flush();
    demoPause(420);
    std::cout << yellow(st.line) << "\n"; // echo the scripted keystrokes
    std::cout.flush();
    demoPause(280);
    out = st.line;
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    return true;
}

/// Build the scripted shift. Dates derive from today's clock so the
/// booking is always fresh: pickup = today+3, hand-back = today+6,
/// moved pickup = today+4, processed two days late = today+8 (the
/// monthly report then reads that month).
static void demoBuildScript()
{
    const int today = Date::todaySerial();
    const std::string start = Date::toISO(today + 3);
    const std::string end = Date::toISO(today + 6);
    const std::string movedStart = Date::toISO(today + 4);
    const std::string movedEnd = Date::toISO(today + 7);
    const std::string processed = Date::toISO(today + 8); // 2 days late
    const std::string repYear = processed.substr(0, 4);
    const std::string repMonth = processed.substr(5, 2);

    const std::string intro =
        "\n"
        "  ==================================================================\n"
        "   GUIDED DEMO — one full shift at the rental desk, zero typing:\n"
        "   book -> change a booking -> deliver -> late return with penalty\n"
        "   -> manager reports.  Fresh in-memory fleet: ./data is never read\n"
        "   or written; the monthly report's CSV export still runs as usual.\n"
        "   Yellow lines are the scripted keystrokes; sit back and watch.\n"
        "  ==================================================================\n";
    const std::string outro =
        "\n"
        "  ==================================================================\n"
        "   THAT'S ONE FULL SHIFT — every number above came out of the same\n"
        "   hand-built AVL / hash table / heap / linked-list core.\n"
        "   Your turn — start the interactive app and log in:\n"
        "       manager  admin / manager123\n"
        "       staff    sara  / staff123\n"
        "       customer ali   / customer123\n"
        "  ==================================================================\n";

    const DemoStep steps[] = {
        {intro, "2"},
        {"THE CUSTOMER — Ali checks in", "ali"},
        {"", "customer123"},
        {"PICKUP REMINDERS — the week ahead, as the desk would say it", "3"},
        {"A NEW BOOKING — the Benz C200, pickup three days out", "4"},
        {"", "Benz C200"},
        {"", start},
        {"", end},
        {"THE ESTIMATE — long-rental x rank discount stack, pay on delivery", "0"},
        {"CHANGE A BOOKING — option 13 moves ONE booking, the schedule is "
         "re-checked",
         "13"},
        {"", "1"},
        {"", "1"},
        {"", movedStart},
        {"RE-QUOTED — new dates, new price, everything else untouched", movedEnd},
        {"LOYALTY CARD — rank, progress bar, earning rate", "10"},
        {"", "12"},
        {"THE STAFF — Sara takes over the desk", "2"},
        {"", "sara"},
        {"", "staff123"},
        {"HANDOVER — keys out the door", "3"},
        {"", "Benz C200"},
        {"THE RETURN — two days late: the penalty lands on the invoice", "4"},
        {"", "Benz C200"},
        {"", processed},
        {"", "9"},
        {"THE MANAGER — admin opens the books", "2"},
        {"", "admin"},
        {"", "manager123"},
        {"INCOME REPORT — gross, maintenance, net per car", "9"},
        {"MONTHLY REPORT — revenue, per-car bars, busiest day", "17"},
        {"", repYear},
        {"", repMonth},
        {outro, "15"},
        {"", "3"},
    };
    g_demoScript.assign(std::begin(steps), std::end(steps));
}

/* ============================================================
 *  Input helpers — the anti-segfault, anti-infinite-loop layer
 * ============================================================ */

#ifdef __EMSCRIPTEN__
/* The browser demo (make wasm): the page queues keystrokes through
 * Module.pushInput, and readLine waits for a FULL line here — polling
 * with emscripten_sleep (Asyncify) between checks — then copies the
 * bytes in one go. Sleeping happens in plain wasm (never inside a
 * JS import), so the UI never spins, the program never sees EOF and
 * can only exit through its own Exit menu. */
#include <cstdint>
#include <emscripten.h>

EM_JS(int, web_line_pending, (), { return __crsLineReady() ? 1 : 0; });

EM_JS(int, web_line_take, (int buf, int maxlen), { return __crsTakeLine(buf, maxlen); });

/// (v3.10.0) Hand a saved report to the demo page: the page copies
/// the bytes out of the WASM heap and shows a one-click download.
EM_JS(void, crs_offer_file, (const char *name, const unsigned char *bytes, int len), {
    if (Module.crsFileOffered)
        Module.crsFileOffered(UTF8ToString(name),
                              new Uint8Array(Module.HEAPU8.subarray(bytes, bytes + len)));
});

/// Read a just-written report back from the in-memory file system and
/// offer it to the demo page under its own file name.
static void offerReportDownload(const std::string &path)
{
    std::ifstream f(path, std::ios::binary);
    if (!f)
        return;
    std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(f)),
                                     std::istreambuf_iterator<char>());
    if (bytes.empty())
        return;
    const std::size_t slash = path.find_last_of("/\\");
    crs_offer_file(path.substr(slash == std::string::npos ? 0 : slash + 1).c_str(), bytes.data(),
                   static_cast<int>(bytes.size()));
}

// clang-format off: the EM_JS bodies below are JavaScript — the C++
// lexer would split JS-only tokens (===, !==) and clang-format would
// then "fix" them into invalid JS.
/* (v3.14.0) Browser persistence: the interactive demo's state survives
 * a reload. The six state files mirror into localStorage under "crs.*"
 * keys after every successful save; boot replays them into the
 * in-memory file system before the ordinary load path. --demo keeps
 * its fresh-fleet contract, and the page's Reset button clears the
 * keys. Silent no-op when the browser denies storage (private mode,
 * quota exceeded). */

EM_JS(int, web_store_available, (), {
    try
    {
        return (typeof localStorage == "undefined") ? 0 : 1;
    }
    catch (e)
    {
        return 0;
    }
});

EM_JS(void, web_store_put, (const char *key, const char *val), {
    try
    {
        localStorage.setItem(UTF8ToString(key), UTF8ToString(val));
    }
    catch (e)
    {
    }
});

EM_JS(int, web_store_len, (const char *key), {
    try
    {
        var v = localStorage.getItem(UTF8ToString(key));
        return v == null ? -1 : v.length;
    }
    catch (e)
    {
        return -1;
    }
});

EM_JS(void, web_store_copy, (const char *key, char *out, int cap), {
    try
    {
        var v = localStorage.getItem(UTF8ToString(key));
        if (v != null)
            stringToUTF8(v, out, cap);
    }
    catch (e)
    {
    }
});

EM_JS(void, web_store_del, (const char *key), {
    try
    {
        localStorage.removeItem(UTF8ToString(key));
    }
    catch (e)
    {
    }
});

EM_JS(int, web_store_count, (), {
    try
    {
        var n = 0;
        for (var i = 0; i < localStorage.length; i++)
        {
            if (localStorage.key(i).lastIndexOf("crs.", 0) == 0)
                n++;
        }
        return n;
    }
    catch (e)
    {
        return 0;
    }
});

// clang-format on

/// The six state files, mirrored into browser storage.
static const char *const kWebStoreFiles[] = {"users.csv",    "cars.csv",      "reservations.csv",
                                             "waitlist.csv", "audit_log.csv", "rental_history.csv"};

/// Mirror data/*.csv into localStorage after every successful save.
static void webStoreSync()
{
    if (!web_store_available())
        return;
    for (const char *name : kWebStoreFiles)
    {
        const std::string key = std::string("crs.") + name;
        std::ifstream f(std::string("data/") + name, std::ios::binary);
        if (!f)
        {
            web_store_del(key.c_str()); // stale key for a now-absent file
            continue;
        }
        const std::string body((std::istreambuf_iterator<char>(f)),
                               std::istreambuf_iterator<char>());
        web_store_put(key.c_str(), body.c_str());
    }
}

/// Boot-time restore: replay the stored files into the in-memory file
/// system and load them like an ordinary ./data directory. Returns
/// true when a previous session actually came back.
static bool webStoreRestore(RentalManager &system)
{
    if (!web_store_available() || web_store_count() == 0)
        return false;
    std::filesystem::create_directories("data");
    for (const char *name : kWebStoreFiles)
    {
        const std::string key = std::string("crs.") + name;
        const int n = web_store_len(key.c_str());
        if (n < 0)
        {
            std::remove((std::string("data/") + name).c_str());
            continue;
        }
        std::vector<char> buf(static_cast<std::size_t>(n) * 4 + 16, '\0');
        web_store_copy(key.c_str(), buf.data(), static_cast<int>(buf.size()));
        std::ofstream f(std::string("data/") + name, std::ios::binary | std::ios::trunc);
        f.write(buf.data(), static_cast<std::streamsize>(std::strlen(buf.data())));
    }
    return system.loadData();
}

static bool readLine(const std::string &prompt, std::string &out)
{
    if (demoNext(prompt, out))
        return true; // scripted guided demo fed this line
    std::cout << prompt;
    std::cout.flush();
    out.clear();
    while (web_line_pending() == 0)
        emscripten_sleep(25);
    char buf[512];
    const int n = web_line_take((int)(uintptr_t)buf, (int)sizeof buf);
    if (n > 0)
        out.assign(buf, (std::string::size_type)n);
    while (!out.empty() && (out.back() == '\r' || out.back() == ' '))
        out.pop_back();
    return true;
}
#else
/// Read one line; returns false on EOF (input exhausted) and raises
/// g_inputClosed so the menu loop ends the session instead of spinning.
static bool readLine(const std::string &prompt, std::string &out)
{
    if (demoNext(prompt, out))
        return true; // scripted guided demo fed this line
    std::cout << prompt;
    std::cout.flush();
    if (!std::getline(std::cin, out))
    {
        g_inputClosed = true;
        return false; // EOF -> caller exits gracefully
    }
    while (!out.empty() && (out.back() == '\r' || out.back() == ' '))
        out.pop_back();
    return true;
}
#endif

/// Read a trimmed non-empty line.
static bool readToken(const std::string &prompt, std::string &out)
{
    std::string line;
    do
    {
        if (!readLine(prompt, line))
            return false;
    } while (line.empty());
    out = line;
    return true;
}

/// Read an integer, re-asking until the input parses. Returns false on EOF.
static bool readInt(const std::string &prompt, int &out)
{
    std::string line;
    while (readToken(prompt, line))
    {
        try
        {
            std::size_t consumed = 0;
            int value = std::stoi(line, &consumed);
            if (consumed == line.size())
            {
                out = value;
                return true;
            }
        }
        catch (...)
        {
        }
        std::cout << red(L("  Please enter a whole number.\n"));
    }
    return false;
}

/// Read a non-negative double, re-asking until the input parses.
static bool readDouble(const std::string &prompt, double &out)
{
    std::string line;
    while (readToken(prompt, line))
    {
        try
        {
            std::size_t consumed = 0;
            double value = std::stod(line, &consumed);
            if (consumed == line.size())
            {
                out = value;
                return true;
            }
        }
        catch (...)
        {
        }
        std::cout << red(L("  Please enter a number.\n"));
    }
    return false;
}

/// Read a calendar date (YYYY-MM-DD), re-asking until it parses.
/// Serial day numbers never reach the user — the calendar layer
/// (Date, proleptic Gregorian) sits between the prompt and the
/// scheduler. Returns false on EOF.
static bool readDate(const std::string &prompt, int &serialOut)
{
    std::string line;
    while (readToken(prompt, line))
    {
        if (Date::parseISO(line, serialOut) && serialOut >= Date::MIN_SERIAL)
            return true;
        std::cout << red(L("  Invalid date - use YYYY-MM-DD (e.g. 2026-11-09).\n"));
    }
    return false;
}

/// Menu choice in [minChoice, maxChoice], re-asking on bad input.
/// Returns kInputClosed on EOF — never a real option, so a closed
/// input can no longer trigger whatever happens to be listed last.
static const int kInputClosed = -1;

/* ------------------------------------------------------------
 *  Hidden password entry (v3.15.0): the front desk is a shared
 *  screen, and every password used to be echoed in plain text.
 *  When stdin is a terminal, echo is switched off for the prompt
 *  and restored on every path - including Ctrl-C on POSIX, where a
 *  dying process would otherwise leave the shell without echo.
 *  Pipes, the guided demo and the browser build read normally.
 * ------------------------------------------------------------ */
#if !defined(__EMSCRIPTEN__) && !defined(_WIN32)
static termios g_savedTermios;
static volatile std::sig_atomic_t g_echoDisabled = 0;

extern "C" void restoreEchoAndRaise(int sig)
{
    if (g_echoDisabled)
        tcsetattr(STDIN_FILENO, TCSANOW, &g_savedTermios); // async-signal-safe
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}
#endif

class EchoOff
{
  public:
    EchoOff()
    {
#if defined(_WIN32)
        handle_ = GetStdHandle(STD_INPUT_HANDLE);
        if (GetConsoleMode(handle_, &mode_) &&
            SetConsoleMode(handle_, mode_ & ~static_cast<DWORD>(ENABLE_ECHO_INPUT)))
            active_ = true;
#elif !defined(__EMSCRIPTEN__)
        if (tcgetattr(STDIN_FILENO, &g_savedTermios) == 0)
        {
            termios quiet = g_savedTermios;
            quiet.c_lflag &= static_cast<tcflag_t>(~ECHO);
            quiet.c_lflag |= ECHONL; // the Enter key still moves to a new line
            previousInt_ = std::signal(SIGINT, restoreEchoAndRaise);
            previousTerm_ = std::signal(SIGTERM, restoreEchoAndRaise);
            g_echoDisabled = 1;
            if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &quiet) == 0)
                active_ = true;
            else
                g_echoDisabled = 0;
        }
#endif
    }
    ~EchoOff()
    {
#if defined(_WIN32)
        if (active_)
        {
            SetConsoleMode(handle_, mode_);
            std::cout << "\n"; // the console echoed no newline
        }
#elif !defined(__EMSCRIPTEN__)
        if (active_)
            tcsetattr(STDIN_FILENO, TCSANOW, &g_savedTermios);
        g_echoDisabled = 0;
        if (previousInt_ != SIG_ERR)
            std::signal(SIGINT, previousInt_);
        if (previousTerm_ != SIG_ERR)
            std::signal(SIGTERM, previousTerm_);
#endif
    }
    EchoOff(const EchoOff &) = delete;
    EchoOff &operator=(const EchoOff &) = delete;

  private:
    bool active_ = false;
#if defined(_WIN32)
    HANDLE handle_ = nullptr;
    DWORD mode_ = 0;
#elif !defined(__EMSCRIPTEN__)
    void (*previousInt_)(int) = SIG_ERR;
    void (*previousTerm_)(int) = SIG_ERR;
#endif
};

/// Read a password: hidden on an interactive terminal, plain otherwise.
static bool readPassword(const std::string &prompt, std::string &out)
{
#ifndef __EMSCRIPTEN__
    if (!g_demoOn && IS_STDIN_TTY)
    {
        EchoOff hidden;
        return readToken(prompt, out);
    }
#endif
    return readToken(prompt, out);
}

static int readMenuChoice(const std::string &prompt, int minChoice, int maxChoice)
{
    int choice;
    while (readInt(prompt, choice))
    {
        if (choice >= minChoice && choice <= maxChoice)
            return choice;
        std::cout << red(L("  Choice must be between ")) << minChoice << L(" and ") << maxChoice
                  << ".\n";
    }
    return kInputClosed;
}

/* ============================================================
 *  Printing helpers
 * ============================================================ */

static void printBanner()
{
    const char *logo = R"(
  ____      _             _     _____                    _
 / ___|__ _| |_ ___ _ __ | |_  | ____|__  _ __ ___  ___| |_ ___ _ __
| |   / _` | __/ _ \ '_ \| __| |  _| \ \/ / '__/ _ \/ __| __/ _ \ '__|
| |__| (_| | ||  __/ | | | |_  | |___ >  <| | | (_) \__ \ ||  __/ |
 \____\__,_|\__\___|_| |_|\__| |_____/_/\_\_|  \___/|___/\__\___|_|)";
    std::cout << bold(cyan(logo)) << "\n";
    std::cout << yellow(L("        Console edition | C++17 | hand-built data structures\n\n"));
}

static void printCarTableHeader()
{
    std::ostringstream oss;
    oss << "  " << std::left << std::setw(16) << L("NAME") << std::setw(12) << L("BRAND")
        << std::right << std::setw(10) << L("PRICE/DAY") << "  " << std::left << std::setw(12)
        << L("STATUS") << std::right << std::setw(6) << L("QUEUE");
    std::cout << bold(oss.str()) << "\n";
    std::cout << "  " << std::string(62, '-') << "\n";
}

static void printCarRow(const Car *car)
{
    std::string status = toString(car->status());
    if (status == "AVAILABLE")
        status = green(L(status.c_str()));
    else if (status == "MAINTENANCE")
        status = red(L(status.c_str()));
    else if (status == "RENTED")
        status = yellow(L(status.c_str()));

    std::ostringstream price;
    price << std::fixed << std::setprecision(1) << car->pricePerDay();

    std::cout << "  " << std::left << std::setw(16) << car->name() << std::setw(12) << car->brand()
              << std::right << std::setw(10) << price.str() << "  " << std::left << std::setw(12)
              << status << std::right << std::setw(4) << car->reservationCount() << std::setw(2)
              << L(" booking(s)") << "\n";
}

/// Print a menu (v3.15.0): one translated heading per group, then each
/// option with its stable number and its own translated label.
template <std::size_t N>
static void printMenu(const menus::Item (&items)[N])
{
    const char *group = nullptr;
    for (const menus::Item &item : items)
    {
        if (!group || std::strcmp(group, item.group) != 0)
        {
            group = item.group;
            std::cout << "  " << bold(L(group)) << "\n";
        }
        char number[16];
        std::snprintf(number, sizeof number, "%4d. ", item.number);
        std::cout << "  " << number << L(item.label) << "\n";
    }
}

static void printFleet(RentalManager &system, bool sorted)
{
    std::size_t count = system.fleetSize();
    if (count == 0)
    {
        std::cout << yellow(L("\n  The fleet is empty. Ask the manager to add cars.\n"));
        return;
    }

    std::cout << "\n"
              << bold(L("  FLEET (") + std::to_string(count) + L(" cars") +
                      (sorted ? L(", sorted by name") : L(", insertion order")) + ")\n");
    printCarTableHeader();
    auto printRow = [](Car *car) { printCarRow(car); };
    if (sorted)
        system.forEachCarSorted(printRow);
    else
        system.forEachCar(printRow);
}

/* ============================================================
 *  Pickup reminders (v3.1.0)
 * ============================================================
 *  The customer-facing half of the reminder maths: everything due
 *  this week, soonest first, phrased the way the desk would say
 *  it. Purely read-only — an empty week prints nothing at all, so
 *  scripted flows and one-off screens stay untouched.
 * ============================================================ */
static void printPickupReminders(const RentalManager &system)
{
    const std::vector<PickupReminder> pickups =
        system.upcomingPickups(REMINDER_HORIZON_DAYS, Date::todaySerial());
    if (pickups.empty())
        return;

    std::cout << bold(cyan(L("\n===== PICKUP REMINDERS | next ") +
                           std::to_string(REMINDER_HORIZON_DAYS) + L(" days =====\n")));
    for (const PickupReminder &p : pickups)
    {
        std::string phrase;
        if (p.daysAway <= 0)
            phrase = L("today");
        else if (p.daysAway == 1)
            phrase = L("tomorrow");
        else
            phrase = L("in ") + std::to_string(p.daysAway) + L(" days");
        std::cout << "  #" << p.reservationId << " | " << analyticsPad(p.carName, 16) << " | "
                  << Date::toISO(p.start) << "  " << yellow(phrase);
        if (p.seriesId > 0)
            std::cout << yellow(L("  [series #") + std::to_string(p.seriesId) + "]");
        std::cout << "\n";
    }
    std::cout << yellow(L("  Move one with option 13, cancel one with option 14.\n"));
}

static void printReservations(const std::vector<Reservation *> &list)
{
    if (list.empty())
    {
        std::cout << yellow(L("\n  You have no reservations yet.\n"));
        return;
    }
    std::cout << bold(L("\n  YOUR RESERVATIONS\n"));
    std::cout << "  " << std::string(66, '-') << "\n";
    for (const Reservation *r : list)
    {
        std::cout << "  #" << r->id() << " | " << std::left << std::setw(16) << r->car()->name()
                  << " | " << Date::toISO(r->startDate()) << " -> " << Date::toISO(r->endDate())
                  << " (" << r->durationDays() << L(" day(s))");
        // (v3.0.0) Occurrences of a recurring series carry the shared
        // series tag, so the customer can cancel the rest in one step.
        if (r->seriesId() > 0)
            std::cout << yellow(L("  [series #") + std::to_string(r->seriesId()) + "]");
        std::cout << "\n";
    }
}

/// The logged-in customer's waitlist wishes (v2.6.0).
static void printWaitlist(const std::vector<WaitlistEntry *> &list)
{
    if (list.empty())
    {
        std::cout << yellow(L("\n  You are not waiting for any car.\n"));
        return;
    }
    std::cout << bold(L("\n  YOUR WAITLIST\n"));
    std::cout << "  " << std::string(60, '-') << "\n";
    for (const WaitlistEntry *e : list)
        std::cout << L("  wish #") << e->joinOrder() << " | " << std::left << std::setw(16)
                  << e->car()->name() << " | " << Date::toISO(e->startDate()) << " -> "
                  << Date::toISO(e->endDate()) << " (" << e->durationDays() << L(" day(s))\n");
    std::cout << yellow(L("  We auto-book you the moment a wished range frees up.\n"));
}

/// Format money values with exactly 2 decimals.
static std::string money(double amount)
{
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2) << amount;
    return oss.str();
}

/* ============================================================
 *  Account screens shared by every role (v3.15.0)
 * ============================================================ */
static void changeOwnPasswordScreen(RentalManager &system)
{
    std::cout << bold(cyan(L("\n--- CHANGE MY PASSWORD ---\n")));
    std::string current, next, repeat;
    if (!readPassword(L("  Current password: "), current))
        return;
    if (!readPassword(L("  New password (min 8 chars): "), next))
        return;
    if (!readPassword(L("  Repeat the new password: "), repeat))
        return;
    if (next != repeat)
    {
        std::cout << red(L("  The two new passwords differ - nothing changed.\n"));
        return;
    }
    std::string error;
    if (system.changePassword(current, next, error))
        std::cout << green(L("  Password changed.\n"));
    else
        std::cout << red(std::string("  ") + L(error.c_str()) + "\n");
}

/// Everything the desk should see right after processing a return.
static void printInvoice(const InvoiceSummary &inv)
{
    const int days = inv.endDate - inv.startDate + 1;
    std::cout << bold(L("\n  INVOICE | ") + inv.carName + " | " + inv.customer) << "\n";
    std::cout << L("  Rental    ") << Date::toISO(inv.startDate) << " -> "
              << Date::toISO(inv.endDate) << " (" << days << L(" day(s) x ") << money(inv.dailyRate)
              << ")  " << money(inv.quote.base) << "\n";
    if (inv.quote.discount > 0.0)
    {
        std::ostringstream rates;
        if (inv.quote.durationRate > 0.0)
            rates << static_cast<int>(inv.quote.durationRate * 100.0 + 0.5) << L("% long rental");
        if (inv.quote.tierRate > 0.0)
            rates << (inv.quote.durationRate > 0.0 ? ", " : "")
                  << static_cast<int>(inv.quote.tierRate * 100.0 + 0.5) << "% "
                  << L(toString(inv.quote.tier));
        std::cout << L("  Discount  ") << rates.str() << "  -" << money(inv.quote.discount) << "\n";
    }
    if (inv.lateDays > 0)
        std::cout << L("  Late fee  ") << inv.lateDays << L(" day(s) late, returned ")
                  << Date::toISO(inv.returnDate) << "  " << money(inv.quote.penalty) << "\n";
    std::cout << bold(L("  TOTAL     ") + money(inv.quote.total))
              << L("  (added to the customer's bill)\n");
    if (inv.pointsEarned > 0)
        std::cout << L("  Loyalty   +") << inv.pointsEarned << L(" points, rank now ")
                  << L(toString(inv.tierAfter)) << "\n";
}

/// The manager's account overview.
static void printUserDirectory(const std::vector<UserSummary> &rows)
{
    std::cout << bold(L("\n  USER DIRECTORY (") + std::to_string(rows.size()) + L(" accounts)\n"));
    std::ostringstream head;
    head << "  " << std::left << std::setw(18) << L("USERNAME") << std::setw(10) << L("ROLE")
         << std::setw(9) << L("STATUS") << std::right << std::setw(10) << L("BALANCE") << "  "
         << std::left << std::setw(10) << L("TIER") << L("LICENSE");
    std::cout << bold(head.str()) << "\n  " << std::string(70, '-') << "\n";
    for (const UserSummary &u : rows)
    {
        std::ostringstream row;
        row << "  " << std::left << std::setw(18) << u.username << std::setw(10)
            << L(u.role.c_str()) << std::setw(9) << (u.blocked ? L("LOCKED") : L("active"));
        if (u.role == "Customer")
            row << std::right << std::setw(10) << money(u.balance) << "  " << std::left
                << std::setw(10) << L(toString(u.tier))
                << (u.licenseExpiry > 0 ? Date::toISO(u.licenseExpiry) : std::string("-"));
        std::cout << (u.blocked ? red(row.str()) : row.str()) << "\n";
    }
}

/* ============================================================
 *  Screens: authentication
 * ============================================================ */

static void registerScreen(RentalManager &system)
{
    std::cout << bold(cyan(L("\n--- Customer Registration ---\n")));
    std::cout << L("  Usernames: letters, digits, '.', '_' or '-' (up to 32).\n");
    std::string username, password;
    if (!readToken(L("  Username: "), username))
        return;
    if (!readPassword(L("  Password (min 8 chars): "), password))
        return;

    std::string error;
    if (system.registerCustomer(username, password, error))
        std::cout << green(L("  Account created. You can log in now.\n"));
    else
        std::cout << red(std::string("  ") + L(error.c_str()) + "\n");
}

static void loginScreen(RentalManager &system)
{
    std::cout << bold(cyan(L("\n--- Login ---\n")));
    std::string username, password;
    if (!readToken(L("  Username: "), username))
        return;
    if (!readPassword(L("  Password: "), password))
        return;

    if (system.login(username, password))
    {
        std::cout << green(L("  Welcome, ") + username + " (" +
                           L(system.currentUserRole().c_str()) + ")!\n");
        // (v3.1.0) A customer with pickups due this week hears
        // about them the moment they sign in. Non-customers hold
        // no pickups, so the screen stays quiet for staff.
        printPickupReminders(system);
    }
    else
        // (v3.15.0) One message for every failure: telling "no such user"
        // apart from "wrong password" let anyone at the desk enumerate
        // the accounts. The audit trail keeps the precise reason.
        std::cout << red(L("  Login failed: wrong username or password, or the account is\n"
                           "  locked (3 failed attempts lock it - ask a manager).\n"));
}

/* ============================================================
 *  Screens: customer
 * ============================================================ */

/// (v3.0.0) The booking-time money preview: base, discount from
/// duration + the customer's CURRENT rank, and the estimated
/// total. The return invoice re-prices with the rank held that
/// day — the estimate says so, and late fees are never included.
static void printBookingEstimate(const Car *car, int start, int end, LoyaltyTier tier)
{
    const int days = end - start + 1;
    const PriceBreakdown q = quoteRental(days, car->pricePerDay(), tier);
    const std::string note = discountNote(q);
    std::cout << L("  Estimate: ") << days << L(" day(s) x ") << money(car->pricePerDay()) << " = "
              << money(q.base);
    if (!note.empty())
        std::cout << yellow("  (" + note + ")");
    std::cout << L("\n  Pay on delivery about ") << bold(money(q.total))
              << L(" — late fees are never discounted.\n");
}

/* ============================================================
 *  Loyalty card (customer option 10) and redeem flow (option 11)
 * ============================================================
 *  Pure renderers over the Loyalty.h rules: the progress bar to
 *  the next rank reuses the analytics bar primitives, so every
 *  number the customer sees is pinned by the unit tests.
 * ============================================================ */
static void printLoyaltyCard(const std::string &username, const LoyaltyProfile &p)
{
    std::cout << bold(cyan(L("\n===== LOYALTY CARD | ") + username + " =====\n"));
    std::cout << L("\n  Rank: ") << bold(L(toString(p.tier()))) << "\n";

    if (p.tier() == LoyaltyTier::Platinum)
    {
        std::cout << L("  You hold the top rank of the program.\n");
    }
    else
    {
        const LoyaltyTier next = nextTier(p.tier());
        const int span = tierThreshold(next) - tierThreshold(p.tier());
        const int done = p.lifetimePoints - tierThreshold(p.tier());
        std::cout << "   " << analyticsBar(done, span, 28) << "  " << p.pointsToNextTier()
                  << L(" points to ") << L(toString(next)) << "\n";
    }

    std::ostringstream rate;
    rate << std::fixed << std::setprecision(2) << tierMultiplier(p.tier());
    std::cout << L("  Points available  : ") << p.points << L("\n  Lifetime points   : ")
              << p.lifetimePoints << L("\n  Completed rentals : ") << p.completedRentals
              << L("\n  Earning rate      : x") << rate.str()
              << L(" - 1 point per 10.00 spent, credited on return\n"
                   "  Redemption        : 10 points = 1.00 off your bill"
                   " (min 50, steps of 10)\n");
}

static void customerMenu(RentalManager &system, bool &running)
{
    std::cout << bold(cyan(L("\n===== CUSTOMER MENU | ") + system.currentUsername() +
                           L(" | balance due: ") + money(system.currentCustomerBalance()) +
                           " =====\n"));
    printMenu(menus::kCustomer);

    switch (readMenuChoice(L("  Choice: "), 1, menus::maxNumber(menus::kCustomer)))
    {
    case 1:
        printFleet(system, false);
        break;
    case 2:
    {
        std::string name;
        if (!readToken(L("  Car name: "), name))
            return;
        Car *car = system.searchCar(name);
        if (car)
        {
            std::cout << bold(L("\n  FOUND:\n"));
            printCarRow(car);
        }
        else
            std::cout << red(L("  No car named \"") + name + "\".\n");
        break;
    }
    case 3:
    {
        // (v3.1.0) The reminders ride above the list, so a customer
        // mid-session still sees what is due this week.
        printPickupReminders(system);

        const std::vector<Reservation *> mine = system.myReservations();
        printReservations(mine);

        // (v3.0.0) The recurring-series escape hatch: only offered
        // when the list actually contains a series, so scripted
        // one-off flows see no extra prompt.
        bool hasSeries = false;
        for (const Reservation *r : mine)
            if (r->seriesId() > 0)
                hasSeries = true;
        if (hasSeries)
        {
            std::string answer;
            if (!readLine(L("  Cancel a whole series? enter its #id (empty = stay): "), answer) ||
                answer.empty())
                break;
            int seriesId = 0;
            try
            {
                seriesId = std::stoi(answer);
            }
            catch (...)
            {
                std::cout << red(L("  Not a series id.\n"));
                break;
            }
            std::string error;
            const int removed = system.cancelRecurringSeries(seriesId, error);
            if (removed > 0)
                std::cout << green(L("  Series #") + std::to_string(seriesId) + ": " +
                                   std::to_string(removed) +
                                   L(" upcoming booking(s) cancelled.\n"));
            else
                std::cout << red("  " + error + "\n");
        }
        break;
    }
    case 4:
    {
        std::string name, error;
        int start, end;
        if (!readToken(L("  Car name: "), name))
            return;
        if (!readDate(L("  Start date (YYYY-MM-DD): "), start))
            return;
        if (!readDate(L("  End date   (YYYY-MM-DD): "), end))
            return;
        if (start < Date::todaySerial())
        {
            // (v3.15.0) The desk cannot hand out a car in the past.
            std::cout << red(L("  The pickup date has already passed - choose today or later.\n"));
            break;
        }

        // (v3.0.0) Optional recurrence: a series books the same car
        // and duration again one plan step later, as many times as
        // requested — atomically, or not at all.
        int repeat = 0;
        if (!readInt(L("  Repeat: 0 none, 1 weekly, 2 biweekly, 3 monthly: "), repeat))
            return;

        if (repeat == 0)
        {
            if (system.makeReservation(name, start, end, error))
            {
                std::cout << green(L("  Reservation confirmed! Pay on delivery.\n"));
                // (v3.0.0) Money preview with the CURRENT rank.
                if (Car *booked = system.searchCar(name))
                    printBookingEstimate(booked, start, end, system.myLoyalty().tier());
            }
            else
            {
                std::cout << red(L("  Reservation failed: ") + error + "\n");
                if (error.find("overlap") != std::string::npos)
                    std::cout << yellow(L("  Tip: join the waitlist (option 6) and we book you\n   "
                                          "    automatically when the range frees up.\n"));
            }
            break;
        }

        RecurrencePlan plan;
        if (!planFromChoice(repeat, plan))
        {
            std::cout << red(L("  Choice must be between 0 and 3.\n"));
            break;
        }
        int times;
        if (!readInt(L("  Book it how many times (2-8): "), times))
            return;

        int seriesId = 0;
        if (system.makeRecurringReservation(name, start, end, plan, times, seriesId, error))
        {
            std::cout << green(L("  Series #") + std::to_string(seriesId) + L(" booked: ") +
                               std::to_string(times) + L(" x ") + L(toString(plan)) + L(" on ") +
                               name + "\n");
            const int durationDays = end - start + 1;
            for (int i = 0; i < times; ++i)
            {
                const int s = occurrenceStart(plan, start, i);
                std::cout << L("    pickup ") << (i + 1) << ": " << Date::toISO(s) << " -> "
                          << Date::toISO(s + durationDays - 1) << "\n";
            }
            // (v3.0.0) Per-occurrence money preview + series total.
            if (Car *booked = system.searchCar(name))
            {
                const PriceBreakdown q =
                    quoteRental(durationDays, booked->pricePerDay(), system.myLoyalty().tier());
                std::cout << L("  Estimate per pickup: ") << durationDays << L(" day(s) x ")
                          << money(booked->pricePerDay()) << " = " << money(q.base);
                if (q.discount > 0.0)
                    std::cout << yellow(" -> " + money(q.total) + L(" after ") +
                                        discountNote(q).substr(discountNote(q).find('(')));
                std::cout << L("\n  Series total about ") << bold(money(q.total * times))
                          << L(" (late fees are never discounted).\n");
            }
            std::cout << yellow(L("  The whole series is cancelled at once from\n       My "
                                  "reservations (option 3) — just give its #id.\n"));
        }
        else
            std::cout << red(L("  Series booking failed: ") + error + "\n");
        break;
    }
    case 5:
    {
        int start, end;
        if (!readDate(L("  Start date (YYYY-MM-DD): "), start))
            return;
        if (!readDate(L("  End date   (YYYY-MM-DD): "), end))
            return;
        std::vector<Car *> freeCars = system.findAvailableCars(start, end);
        if (freeCars.empty())
        {
            std::cout << red(L("  No car is free for ") + Date::toISO(start) + " -> " +
                             Date::toISO(end) + ".\n");
            std::cout << yellow(L("  Tip: join a car's waitlist (option 6) to be\n       "
                                  "auto-booked when a window opens up.\n"));
            break;
        }
        std::cout << bold(L("\n  FREE FOR ") + Date::toISO(start) + " -> " + Date::toISO(end) +
                          " (" + std::to_string(freeCars.size()) + L(" car(s))\n"));
        printCarTableHeader();
        for (const Car *car : freeCars)
            printCarRow(car);
        break;
    }
    case 6:
    {
        std::string name, error;
        int start, end;
        if (!readToken(L("  Car name: "), name))
            return;
        if (!readDate(L("  Desired start (YYYY-MM-DD): "), start))
            return;
        if (!readDate(L("  Desired end   (YYYY-MM-DD): "), end))
            return;
        if (start < Date::todaySerial())
        {
            std::cout << red(L("  The pickup date has already passed - choose today or later.\n"));
            break;
        }
        if (system.joinWaitlist(name, start, end, error))
            std::cout << green(L("  You are on the waitlist for \"") + name +
                               L("\". We book you automatically when it frees up.\n"));
        else
            std::cout << red(L("  Waitlist failed: ") + error + "\n");
        break;
    }
    case 7:
    {
        printWaitlist(system.myWaitlist());
        std::string name;
        if (!readLine(L("  Car to leave (empty = stay): "), name) || name.empty())
            break;
        std::string error;
        if (system.leaveWaitlist(name, error))
            std::cout << green(L("  You left the waitlist of \"") + name + L("\".\n"));
        else
            std::cout << red("  " + error + "\n");
        break;
    }
    case 8:
    {
        std::string name, error;
        int days;
        if (!readToken(L("  Car name: "), name))
            return;
        if (!readInt(L("  Extra days: "), days))
            return;
        if (system.renewRental(name, days, error))
            std::cout << green(L("  Rental extended by ") + std::to_string(days) +
                               L(" day(s). Extra charges apply at return.\n"));
        else
            std::cout << red(L("  Renewal failed: ") + error + "\n");
        break;
    }
    case 9:
    {
        double owed = system.currentCustomerBalance();
        if (owed <= 0.0)
        {
            std::cout << green(L("  Your balance is clear. Nothing to pay.\n"));
        }
        else
        {
            double paid = system.payBill();
            std::cout << green(L("  Receipt: paid ") + money(paid) + L(". Thank you!\n"));
        }
        break;
    }
    case 10:
        printLoyaltyCard(system.currentUsername(), system.myLoyalty());
        break;
    case 11:
    {
        const LoyaltyProfile profile = system.myLoyalty();
        const double owed = system.currentCustomerBalance();
        std::cout << bold(cyan(L("\n--- REDEEM LOYALTY POINTS ---\n")));
        std::cout << L("  Points available: ") << profile.points << L("  |  bill due: ")
                  << money(owed) << "\n";
        if (owed <= 0.0)
        {
            std::cout << yellow(L("  Your bill is clear - points are redeemed against a bill,\n    "
                                  "   so come back after your next rental.\n"));
            break;
        }
        int points;
        if (!readInt(L("  Points to redeem (min 50, steps of 10): "), points))
            return;
        std::string error;
        const double credited = system.redeemPoints(points, error);
        if (credited >= 0.0)
            std::cout << green(L("  Credit of ") + money(credited) + L(" applied. Bill now: ") +
                               money(system.currentCustomerBalance()) + L(", points left: ") +
                               std::to_string(system.myLoyalty().points) + ".\n");
        else
            std::cout << red(L("  Redemption failed: ") + error + "\n");
        break;
    }
    case 12:
        system.logout();
        std::cout << yellow(L("  Logged out.\n"));
        break;
    case 13:
    {
        // (v3.2.0) Change of plans: move ONE booking to new dates or
        // shift a whole series. The facade lifts the booking out of
        // the schedule first, so its old slot never stands in the
        // way of its own new dates; a refusal leaves everything
        // untouched. Reminders (v3.1.0) are a read-only view, so
        // they follow the new dates automatically.
        std::cout << bold(cyan(L("\n--- CHANGE A BOOKING ---\n")));
        std::string mode, error;
        if (!readToken(L("  Move a single booking (1) or a whole series (2): "), mode))
            return;
        if (mode == "1")
        {
            std::string idText;
            if (!readToken(L("  Booking #id: "), idText))
                return;
            int id = 0;
            try
            {
                id = std::stoi(idText);
            }
            catch (...)
            {
                std::cout << red(L("  Not a booking id.\n"));
                break;
            }
            int newStart, newEnd;
            if (!readDate(L("  New start (YYYY-MM-DD): "), newStart))
                return;
            if (!readDate(L("  New end   (YYYY-MM-DD): "), newEnd))
                return;
            const std::vector<Reservation *> mine = system.myReservations();
            Reservation *target = nullptr;
            for (Reservation *r : mine)
                if (r->id() == id)
                    target = r;
            if (system.rescheduleReservation(id, newStart, newEnd, Date::todaySerial(), error))
            {
                std::cout << green(L("  Booking #") + std::to_string(id) + L(" moved to ") +
                                   Date::toISO(newStart) + " -> " + Date::toISO(newEnd) + ".\n");
                if (target) // money preview with the CURRENT rank
                    printBookingEstimate(target->car(), newStart, newEnd,
                                         system.myLoyalty().tier());
            }
            else
                std::cout << red(L("  Move failed: ") + error + "\n");
        }
        else if (mode == "2")
        {
            std::string idText;
            if (!readToken(L("  Series #id: "), idText))
                return;
            int seriesId = 0;
            try
            {
                seriesId = std::stoi(idText);
            }
            catch (...)
            {
                std::cout << red(L("  Not a series id.\n"));
                break;
            }
            int newNext;
            if (!readDate(L("  New date for the next pickup (YYYY-MM-DD): "), newNext))
                return;
            const int moved =
                system.rescheduleSeries(seriesId, newNext, Date::todaySerial(), error);
            if (moved > 0)
                std::cout << green(L("  Series #") + std::to_string(seriesId) + ": " +
                                   std::to_string(moved) +
                                   L(" upcoming booking(s) moved - reminders "
                                     "follow the new dates.\n"));
            else
                std::cout << red(L("  Move failed: ") + error + "\n");
        }
        else
            std::cout << red(L("  Choose 1 (single booking) or 2 (series).\n"));
        break;
    }
    case 14:
    {
        // (v3.15.0) Cancel ONE booking - before, only whole series could go.
        const std::vector<Reservation *> mine = system.myReservations();
        printReservations(mine);
        if (mine.empty())
            break;
        std::string idText;
        if (!readLine(L("  Booking #id to cancel (empty = keep all): "), idText) || idText.empty())
            break;
        int id = 0;
        if (!csv::parseInt(idText, id))
        {
            std::cout << red(L("  Not a booking id.\n"));
            break;
        }
        std::string error;
        if (system.cancelReservation(id, error))
            std::cout << green(L("  Booking #") + std::to_string(id) + L(" cancelled.\n"));
        else
            std::cout << red("  " + error + "\n");
        break;
    }
    case 15:
        changeOwnPasswordScreen(system);
        break;
    default:
        break;
    }
    (void)running;
}

/* ============================================================
 *  Screens: staff
 * ============================================================ */

static void staffMenu(RentalManager &system, bool &running)
{
    std::cout << bold(cyan(L("\n===== STAFF MENU | ") + system.currentUsername() + " =====\n"));
    printMenu(menus::kStaff);

    switch (readMenuChoice(L("  Choice: "), 1, menus::maxNumber(menus::kStaff)))
    {
    case 1:
        printFleet(system, false);
        break;
    case 2:
    {
        std::string name;
        if (!readToken(L("  Car name: "), name))
            return;
        Car *car = system.searchCar(name);
        if (car)
        {
            std::cout << bold(L("\n  FOUND:\n"));
            printCarRow(car);
        }
        else
            std::cout << red(L("  No car named \"") + name + L("\".\n"));
        break;
    }
    case 3:
    {
        std::string name, error;
        if (!readToken(L("  Car name: "), name))
            return;
        if (system.deliverCar(name, error))
            std::cout << green(L("  Car handed over. Drive safe!\n"));
        else
            std::cout << red(L("  Delivery failed: ") + error + "\n");
        break;
    }
    case 4:
    {
        std::string name, error;
        int day;
        if (!readToken(L("  Car name: "), name))
            return;
        if (!readDate(L("  Actual return date (YYYY-MM-DD): "), day))
            return;
        if (system.returnCar(name, day, error))
        {
            std::cout << green(L("  Return processed and invoiced.\n"));
            // (v3.15.0) Show the desk what it just charged.
            printInvoice(system.lastInvoice());
            // (v2.9.0) A threshold crossed on this return is worth
            // announcing at the desk.
            const std::string rankUp = system.lastLoyaltyRankUp();
            if (!rankUp.empty())
                std::cout << yellow(L("  Rank up! ") + rankUp +
                                    L(" - the new multiplier applies from the next rental.\n"));
        }
        else
            std::cout << red(L("  Return failed: ") + error + "\n");
        break;
    }
    case 5:
    {
        std::string name, desc, error;
        int maintDay;
        double cost;
        if (!readToken(L("  Car name: "), name))
            return;
        if (!readDate(L("  Date (YYYY-MM-DD): "), maintDay))
            return;
        if (!readLine(L("  Description: "), desc) || desc.empty())
            desc = "general service";
        if (!readDouble(L("  Cost: "), cost))
            return;
        if (system.recordMaintenance(name, Date::toISO(maintDay), desc, cost, error))
            std::cout << yellow(L("  Car moved to MAINTENANCE. Log saved.\n"));
        else
            std::cout << red(L("  Failed: ") + error + "\n");
        break;
    }
    case 6:
    {
        std::string name;
        if (!readToken(L("  Car name: "), name))
            return;
        if (system.finishMaintenance(name))
            std::cout << green(L("  Maintenance finished; car is back in service.\n"));
        else
            std::cout << red(L("  Failed: car not found or not in maintenance.\n"));
        break;
    }
    case 7:
    {
        std::string name;
        if (!readToken(L("  Car name: "), name))
            return;
        Car *car = system.searchCar(name);
        if (!car)
        {
            std::cout << red(L("  No car named \"") + name + L("\".\n"));
            break;
        }
        const auto &log = car->maintenanceLog();
        if (log.empty())
        {
            std::cout << green(L("  No maintenance recorded for this car.\n"));
            break;
        }
        std::cout << bold(L("\n  MAINTENANCE LOG | ") + car->name() + "\n");
        for (const auto &rec : log)
            std::cout << "  " << rec.date << " | " << rec.description << L(" | cost ") << rec.cost
                      << "\n";
        break;
    }
    case 8:
    {
        std::string name, error;
        if (!readToken(L("  Car name: "), name))
            return;
        std::string who;
        if (system.serveWaitlist(name, error, who))
            std::cout << green(L("  Booked ") + who + L(" from the waitlist.\n"));
        else
            std::cout << red(L("  Serve failed: ") + error + "\n");
        break;
    }
    case 10:
        changeOwnPasswordScreen(system);
        break;
    case 9:
        system.logout();
        std::cout << yellow(L("  Logged out.\n"));
        break;
    default:
        break;
    }
    (void)running;
}

/* ============================================================
 *  Saving the session (v3.15.0)
 * ============================================================
 *  Every facade mutation writes an audit entry, so the size of the
 *  audit trail doubles as a change journal: when it moved since the
 *  last save, there is something to persist. The menu loop saves
 *  after every such action (autosave), and the exit paths refuse to
 *  discard unsaved work silently. The guided demo never writes.
 * ============================================================ */
static std::size_t g_savedRevision = 0; /// audit size at the last good save
static bool g_saveFailedNotified = false;

/// Persist the whole state atomically. Prints the reason on failure
/// (once per failure streak when `quiet`), returns success.
static bool saveSession(RentalManager &system, bool quiet)
{
    if (g_demoOn)
        return true;
    std::string error;
    if (!system.saveData("data", error))
    {
        if (!quiet || !g_saveFailedNotified)
            std::cout << red(L("  Could not save data: ") + error + "\n");
        g_saveFailedNotified = true;
        return false;
    }
#ifdef __EMSCRIPTEN__
    webStoreSync();
#endif
    g_savedRevision = system.auditLog().size();
    if (g_saveFailedNotified)
        std::cout << green(L("  Data saved again - the earlier problem is resolved.\n"));
    g_saveFailedNotified = false;
    return true;
}

/// Autosave hook for the menu loop: saves only when something changed.
static void autosave(RentalManager &system)
{
    if (!g_demoOn && system.auditLog().size() != g_savedRevision)
        saveSession(system, /*quiet=*/true);
}

/// Exit confirmation: true when it is safe to quit — the state is saved,
/// or the user explicitly accepts losing what could not be saved.
static bool confirmExit(RentalManager &system)
{
    if (g_demoOn || saveSession(system, /*quiet=*/false))
        return true;
    std::string answer;
    if (readLine(L("  Exit anyway and LOSE the unsaved changes? (y/N): "), answer) &&
        (answer == "y" || answer == "Y"))
        return true;
    std::cout << yellow(L("  Staying in the program - free up disk space or fix the folder\n"
                          "  permissions, then save again (manager option 14).\n"));
    return false;
}

/* ============================================================
 *  Screens: manager
 * ============================================================ */

/// Pretty-print the aggregate snapshot computed by the manager.
static void printFleetStats(const FleetStats &s)
{
    std::cout << bold(L("\n  FLEET STATISTICS\n"));
    std::cout << "  " << std::string(50, '-') << "\n";

    auto row = [](const std::string &label, const std::string &value)
    {
        std::cout << "  " << std::left << std::setw(24) << label << std::right << std::setw(26)
                  << value << "\n";
    };

    row(L("Fleet size"), std::to_string(s.totalCars) + L(" car(s)"));
    row(L("Available"), std::to_string(s.availableCars));
    row(L("Reserved"), std::to_string(s.reservedCars));
    row(L("Rented"), std::to_string(s.rentedCars));
    row(L("Under maintenance"), std::to_string(s.maintenanceCars));
    row(L("Active bookings"), std::to_string(s.activeBookings));
    std::ostringstream util;
    util << std::fixed << std::setprecision(1) << s.utilization << "%";
    row(L("Fleet utilization"), util.str());
    row(L("Gross income"), money(s.grossIncome));
    row(L("Maintenance spend"), money(s.maintenanceSpend));
    row(L("NET revenue"), money(s.netRevenue));
    row(L("Top earner"), s.topEarner.empty() ? "-" : s.topEarner);
}

/* ============================================================
 *  Fleet analytics dashboard (manager option 6)
 * ============================================================
 *  Renders the AnalyticsReport as labelled ASCII bar charts.
 *  All the math lives in the Analytics module — this function
 *  only draws, and it never mutates state.
 * ============================================================ */
static void renderDashboard(const RentalManager &system)
{
    const int today = Date::todaySerial();
    const AnalyticsReport report = buildAnalytics(system, today);

    std::cout << bold(cyan(L("\n===== FLEET ANALYTICS | ") + Date::toISO(today) + " =====\n"));

    const auto drawBars =
        [](const std::string &title, const std::vector<NamedCount> &slices, std::size_t labelWidth)
    {
        std::cout << "\n  " << bold(title) << "\n";
        int maxCount = 0;
        for (const NamedCount &slice : slices)
            maxCount = std::max(maxCount, slice.count);
        for (const NamedCount &slice : slices)
            std::cout << "   " << analyticsPad(slice.label, labelWidth) << "  "
                      << analyticsBar(slice.count, maxCount) << " " << slice.count << "\n";
    };

    drawBars(L("Fleet composition"), report.fleetByStatus, 13);
    drawBars(L("Fleet by daily-rate bucket"), report.priceBuckets, 8);

    std::cout << "\n  " << bold(L("Active bookings per car")) << "\n";
    if (report.bookingsPerCar.empty())
    {
        std::cout << L("   (no live bookings)\n");
    }
    else
    {
        const int maxBookings = report.bookingsPerCar.front().count;
        for (const NamedCount &row : report.bookingsPerCar)
            std::cout << "   " << analyticsPad(row.label, 16) << "  "
                      << analyticsBar(row.count, maxBookings, 16) << " " << row.count << "\n";
    }

    std::cout << "\n  " << bold(L("Waitlist depth per car")) << "\n";
    if (report.waitlistPerCar.empty())
    {
        std::cout << L("   (nobody is waiting)\n");
    }
    else
    {
        const int maxWaiting = report.waitlistPerCar.front().count;
        for (const NamedCount &row : report.waitlistPerCar)
            std::cout << "   " << analyticsPad(row.label, 16) << "  "
                      << analyticsBar(row.count, maxWaiting, 16) << " " << row.count << "\n";
    }

    std::cout << "\n  " << bold(L("Upcoming pickups")) << "\n";
    if (report.upcoming.empty())
    {
        std::cout << L("   (nothing scheduled)\n");
    }
    else
    {
        for (const UpcomingPickup &p : report.upcoming)
        {
            std::string when;
            if (p.daysAway == 0)
                when = L("today");
            else if (p.daysAway == 1)
                when = L("tomorrow");
            else
                when = L("in ") + std::to_string(p.daysAway) + L(" days");
            std::cout << "   " << p.startDate << "  " << analyticsPad(p.carName, 16) << "  "
                      << p.customer << "  (" << when << ")\n";
        }
    }

    if (report.overdueReturns > 0)
        std::cout << yellow("\n  ! " + std::to_string(report.overdueReturns) +
                            L(" booking(s) past their end date — chase up the returns.\n"));
    if (report.totalWaitlisted > 0)
        std::cout << yellow("  ! " + std::to_string(report.totalWaitlisted) +
                            L(" customer(s) on a waitlist — serving one after every return.\n"));
    std::cout << "\n  " << report.totalActiveBookings << L(" live booking(s) fleet-wide.\n");
}

/* ============================================================
 *  Audit trail (manager option 7)
 * ============================================================
 *  The facade records every privileged action, login and denial
 *  on its own; this screen only reads the newest entries back.
 * ============================================================ */
static void printAuditLog(const RentalManager &system)
{
    const std::vector<AuditEntry> tail = system.recentAuditEntries(15);
    if (tail.empty())
    {
        std::cout << yellow(L("  The audit trail is empty.\n"));
        return;
    }

    const auto pad = [](const std::string &text, std::size_t width)
    {
        std::string out = text;
        if (out.size() > width)
            out = out.substr(0, width);
        while (out.size() < width)
            out += ' ';
        return out;
    };

    std::cout << bold(cyan(L("\n  AUDIT TRAIL — newest ") + std::to_string(tail.size()) +
                           L(" of ") + std::to_string(system.auditLog().size()) +
                           L(" entry(ies)\n")));
    std::cout << "  DATE       ACTOR        ACTION"
                 "               RESULT  DETAIL\n"
                 "  ---------------------------------------------------------"
                 "------------\n";
    for (const AuditEntry &e : tail)
    {
        const std::string line = "  " + pad(e.date, 10) + " " + pad(e.actor, 12) + " " +
                                 pad(e.action, 20) + "  " +
                                 (e.allowed ? std::string("ok     ") : std::string("DENIED ")) +
                                 e.detail.substr(0, 30) + "\n";
        if (e.allowed)
            std::cout << line;
        else
            std::cout << red(line);
    }
}

/* ============================================================
 *  Loyalty program overview (manager option 8, v2.7.0)
 * ============================================================
 *  Renders the facade's LoyaltyOverview: members per rank as
 *  bars, the outstanding-points liability and the top member.
 *  Reads state only - never mutates.
 * ============================================================ */
static void renderLoyaltyOverview(const RentalManager &system)
{
    const LoyaltyOverview o = system.loyaltyOverview();
    std::cout << bold(cyan(L("\n===== LOYALTY PROGRAM OVERVIEW =====\n")));
    if (o.totalMembers == 0)
    {
        std::cout << yellow(L("\n  No customers are enrolled yet.\n"));
        return;
    }

    const char *tierNames[4] = {"Bronze", "Silver", "Gold", "Platinum"};
    int maxMembers = 0;
    for (const int count : o.membersByTier)
        maxMembers = std::max(maxMembers, count);
    std::cout << L("\n  Members per rank\n");
    for (int i = 0; i < 4; ++i)
        std::cout << "   " << analyticsPad(L(tierNames[i]), 9) << "  "
                  << analyticsBar(o.membersByTier[i], maxMembers, 20) << " " << o.membersByTier[i]
                  << "\n";

    std::cout << L("\n  Total members      : ") << o.totalMembers << L("\n  Outstanding points : ")
              << o.outstandingPoints << L("\n  Potential credits  : ") << money(o.pointsLiability)
              << L("\n  Top member         : ");
    if (o.topMember.empty())
        std::cout << "-\n";
    else
        std::cout << o.topMember << " (" << o.topMemberLifetime << L(" lifetime points)\n");

    // (v2.9.0) Recent promotions, straight from the audit trail —
    // the five newest loyalty.rankup entries, still chronological.
    std::vector<AuditEntry> rankUps;
    for (const AuditEntry &e : system.auditLog().all())
        if (e.action == "loyalty.rankup")
            rankUps.push_back(e);
    if (rankUps.size() > std::size_t(5))
        rankUps.erase(rankUps.begin(), rankUps.end() - 5);
    std::cout << L("\n  Recent rank-ups\n");
    if (rankUps.empty())
        std::cout << L("   none yet\n");
    else
        for (const AuditEntry &e : rankUps)
            std::cout << "   " << e.date << "  " << e.detail << "\n";
}

/* ============================================================
 *  Monthly report (manager option 17, v3.0.0)
 * ============================================================
 *  Renders the MonthlyReport as the same labelled ASCII bars the
 *  analytics dashboard uses. All the aggregation lives in
 *  MonthlyReport.cpp — this function only draws, and it never
 *  mutates state.
 * ============================================================ */
static void renderMonthlyReport(const MonthlyReport &r)
{
    std::cout << bold(cyan(L("\n===== MONTHLY REPORT | ") + r.month + " =====\n"));
    if (r.rentalsCompleted == 0)
    {
        std::cout << yellow(L("\n  No rentals were completed in ") + r.month + L(".\n"));
        return;
    }

    std::cout << L("\n  Rentals completed : ") << r.rentalsCompleted
              << L("\n  Revenue booked    : ") << money(r.revenue) << L("   (discounts given: ")
              << money(r.discountGiven) << L(" | late fees: ") << money(r.lateFees) << ")\n"
              << L("\n  Distinct customers: ") << r.distinctCustomers << "\n";

    int maxCarRentals = 0;
    for (const CarRevenue &car : r.perCar)
        maxCarRentals = std::max(maxCarRentals, car.rentals);
    std::cout << "\n  " << bold(L("Revenue by car")) << "\n";
    for (const CarRevenue &car : r.perCar)
        std::cout << "   " << analyticsPad(car.name, 16) << "  "
                  << analyticsBar(car.rentals, maxCarRentals, 16) << " " << car.rentals
                  << L(" rental(s), ") << money(car.revenue) << "\n";

    int maxDayReturns = 0;
    for (const NamedCount &day : r.perDay)
        maxDayReturns = std::max(maxDayReturns, day.count);
    std::cout << "\n  " << bold(L("Returns per day")) << "\n";
    for (const NamedCount &day : r.perDay)
        std::cout << "   " << analyticsPad(day.label, 4) << "  "
                  << analyticsBar(day.count, maxDayReturns, 16) << " " << day.count << "\n";

    char day[4];
    std::snprintf(day, sizeof day, "%02d", r.topDay);
    std::cout << L("\n  Busiest day: ") << day << " (" << r.topDayRentals << L(" return(s))\n");
}

static void managerMenu(RentalManager &system, bool &running)
{
    std::cout << bold(cyan(L("\n===== MANAGER MENU | ") + system.currentUsername() + " =====\n"));
    printMenu(menus::kManager);

    switch (readMenuChoice(L("  Choice: "), 1, menus::maxNumber(menus::kManager)))
    {
    case 1:
    {
        std::string name, brand;
        double price;
        if (!readToken(L("  Car name: "), name))
            return;
        if (!readToken(L("  Brand: "), brand))
            return;
        if (!readDouble(L("  Price per day: "), price))
            return;
        std::string error;
        if (system.addCar(new Car(name, brand, price), error))
            std::cout << green(L("  Car added to the fleet.\n"));
        else
            std::cout << red(std::string("  ") + L(error.c_str()) + "\n");
        break;
    }
    case 2:
        printFleet(system, false);
        break;
    case 3:
        printFleet(system, true);
        break;
    case 4:
    {
        std::string keyword;
        if (!readToken(L("  Keyword (name or brand): "), keyword))
            return;
        std::vector<Car *> matches = system.searchFleet(keyword);
        if (matches.empty())
        {
            std::cout << red(L("  Nothing matches \"") + keyword + "\".\n");
            break;
        }
        std::cout << bold(L("\n  MATCHES (") + std::to_string(matches.size()) + ")\n");
        printCarTableHeader();
        for (const Car *car : matches)
            printCarRow(car);
        break;
    }
    case 5:
        printFleetStats(system.computeStats());
        break;
    case 6:
        renderDashboard(system);
        break;
    case 7:
        printAuditLog(system);
        break;
    case 8:
        renderLoyaltyOverview(system);
        break;
    case 9:
        system.printIncomeReport();
        break;
    case 10:
    {
        const bool fleetOk = system.exportFleetReport("reports/fleet_report.csv");
        const bool bookingsOk = system.exportBookingReport("reports/bookings_report.csv");
        const bool loyaltyOk = system.exportLoyaltyReport("reports/loyalty_report.csv");
        const bool jsonOk = exportJsonReport(system, "reports/report.json");
        if (fleetOk && bookingsOk && loyaltyOk && jsonOk)
        {
            std::cout << green(std::string(L("  Reports written:\n")) +
                               "    reports/fleet_report.csv\n"
                               "    reports/bookings_report.csv\n"
                               "    reports/loyalty_report.csv\n"
                               "    reports/report.json\n");
#ifdef __EMSCRIPTEN__
            // (v3.11.0) browser demo: every written file becomes a
            // one-click download chip on the page
            offerReportDownload("reports/fleet_report.csv");
            offerReportDownload("reports/bookings_report.csv");
            offerReportDownload("reports/loyalty_report.csv");
            offerReportDownload("reports/report.json");
#endif
        }
        else
            std::cout << red(L("  Could not write the report files.\n"));
        break;
    }
    case 11:
    {
        std::string user;
        if (!readToken(L("  Username to block: "), user))
            return;
        std::string error;
        if (system.blockUser(user, error))
            std::cout << yellow(L("  User \"") + user + L("\" blocked.\n"));
        else
            std::cout << red(std::string("  ") + L(error.c_str()) + "\n");
        break;
    }
    case 12:
    {
        std::string user;
        if (!readToken(L("  Username to unblock: "), user))
            return;
        if (system.unblockUser(user))
            std::cout << green(L("  User \"") + user + L("\" unblocked.\n"));
        else
            std::cout << red(L("  No such user.\n"));
        break;
    }
    case 13:
    {
        std::string user, pass, role;
        if (!readToken(L("  New username: "), user))
            return;
        if (!readPassword(L("  Password (min 8 chars): "), pass))
            return;
        if (!readToken(L("  Role (Staff / Manager): "), role))
            return;
        std::string error;
        if (system.registerStaffAccount(user, pass, role, error))
            std::cout << green(std::string("  ") + L(role.c_str()) + L(" account created.\n"));
        else
            std::cout << red(std::string(L("  Failed: ")) + L(error.c_str()) + "\n");
        break;
    }
    case 14:
        if (g_demoOn)
            std::cout << yellow(L("  Guided demo: the fleet lives in memory — nothing to save.\n"));
        else if (saveSession(system, /*quiet=*/false))
            std::cout << green(L("  Data saved to ./data\n"));
        break;
    case 15:
    {
        // The session ends either way (an unattended manager session is
        // the bigger risk); unsaved data stays in memory and is saved
        // again by the next action or at exit.
        const bool saved = saveSession(system, /*quiet=*/false);
        system.logout();
        if (g_demoOn)
            std::cout << yellow(L("  Demo fleet kept in memory. Logged out.\n"));
        else if (saved)
            std::cout << yellow(L("  Data saved. Logged out.\n"));
        else
            std::cout << yellow(L("  Logged out - the data is NOT saved yet; it is retried\n"
                                  "  on the next action and at exit.\n"));
        break;
    }
    case 16:
        if (!confirmExit(system))
            break;
        std::cout << (g_demoOn ? yellow(L("  Demo fleet kept in memory. Goodbye!\n"))
                               : yellow(L("  Data saved. Goodbye!\n")));
        running = false;
        break;
    case 17:
    {
        // (v3.0.0) One month at a glance, then the same numbers as
        // a CSV next to the other reports.
        int year;
        if (!readInt(L("  Year (e.g. 2026): "), year))
            return;
        const int month = readMenuChoice(L("  Month (1-12): "), 1, 12);
        if (month == kInputClosed)
            return;

        const MonthlyReport r = system.monthlyReport(year, month);
        renderMonthlyReport(r);
        if (r.rentalsCompleted > 0)
        {
            std::ostringstream name;
            name << "reports/monthly_" << r.month << ".csv";
            std::string error;
            if (system.exportMonthlyReport(year, month, name.str(), error))
            {
                std::cout << green(L("  Saved to ") + name.str() + "\n");
#ifdef __EMSCRIPTEN__
                offerReportDownload(name.str()); // browser demo: one-click download
#endif
            }
            else
                std::cout << red(L("  Could not write ") + name.str() + ": " + error + "\n");
        }
        break;
    }
    case 18:
    {
        // (v3.7.0) The same month as a dependency-free PNG image:
        // hand-rolled encoder, no image library anywhere.
        int year;
        if (!readInt(L("  Year (e.g. 2026): "), year))
            return;
        const int month = readMenuChoice(L("  Month (1-12): "), 1, 12);
        if (month == kInputClosed)
            return;
        const MonthlyReport r = system.monthlyReport(year, month);
        const std::string path = "reports/monthly_" + r.month + ".png";
        std::string error;
        if (png::writeMonthlyReportPng(r, year, month, path, error))
        {
            std::cout << green(L("  Saved to ") + path + "\n");
#ifdef __EMSCRIPTEN__
            offerReportDownload(path); // browser demo: one-click download
#endif
        }
        else
            std::cout << red(L("  Could not write ") + path + ": " + error + "\n");
        break;
    }
    case 19:
    {
        // (v3.8.0) The loyalty snapshot as a dependency-free PNG.
        const LoyaltyOverview o = system.loyaltyOverview();
        const std::string path = "reports/loyalty_overview.png";
        std::string error;
        if (png::writeLoyaltyOverviewPng(o, path, error))
        {
            std::cout << green(L("  Saved to ") + path + "\n");
#ifdef __EMSCRIPTEN__
            offerReportDownload(path); // browser demo: one-click download
#endif
        }
        else
            std::cout << red(L("  Could not write ") + path + ": " + error + "\n");
        break;
    }
    case 20:
    {
        // (v3.8.0) The analytics dashboard as a dependency-free PNG:
        // the same AnalyticsReport the console screen renders.
        const AnalyticsReport report = buildAnalytics(system, Date::todaySerial());
        const std::string path = "reports/dashboard.png";
        std::string error;
        if (png::writeDashboardPng(report, path, error))
        {
            std::cout << green(L("  Saved to ") + path + "\n");
#ifdef __EMSCRIPTEN__
            offerReportDownload(path); // browser demo: one-click download
#endif
        }
        else
            std::cout << red(L("  Could not write ") + path + ": " + error + "\n");
        break;
    }
    case 21:
    {
        // (v3.9.0) All three reports consolidated into one PDF.
        int year;
        if (!readInt(L("  Year (e.g. 2026): "), year))
            return;
        const int month = readMenuChoice(L("  Month (1-12): "), 1, 12);
        if (month == kInputClosed)
            return;
        const MonthlyReport r = system.monthlyReport(year, month);
        const std::string path = "reports/all_reports_" + r.month + ".pdf";
        std::string error;
        if (pdf::writeAllReportsPdf(r, year, month, system.loyaltyOverview(),
                                    buildAnalytics(system, Date::todaySerial()), path, error))
        {
            std::cout << green(L("  Saved to ") + path + "\n");
#ifdef __EMSCRIPTEN__
            offerReportDownload(path); // browser demo: one-click download
#endif
        }
        else
            std::cout << red(L("  Could not write ") + path + ": " + error + "\n");
        break;
    }
    case 22:
    {
        // (v3.12.0) License compliance: review, then record.
        const int today = Date::todaySerial();
        const std::vector<const Customer *> expiring =
            system.customersWithExpiringLicenses(today, 30);
        std::cout << L("\n  Driving licenses - expired or expiring within 30 days:\n");
        if (expiring.empty())
            std::cout << L("    none.\n");
        for (const Customer *c : expiring)
        {
            std::cout << "    " << std::left << std::setw(16) << c->username()
                      << Date::toISO(c->licenseExpiry()) << "  ";
            if (c->licenseExpiry() < today)
                std::cout << red(L("EXPIRED"));
            else
                std::cout << L("expires in ") << c->licenseExpiry() - today << L(" day(s)");
            std::cout << "\n";
        }
        std::string username;
        if (!readLine(L("  Record/update expiry for username (blank = done): "), username) ||
            username.empty())
            break;
        std::string iso;
        int expirySerial = 0;
        if (!readToken(L("  Expiry date (YYYY-MM-DD): "), iso) ||
            !Date::parseISO(iso, expirySerial))
        {
            std::cout << red(L("  Not a valid date.\n"));
            break;
        }
        std::string error;
        if (!system.setCustomerLicenseExpiry(username, expirySerial, error))
            std::cout << red("  " + error + "\n");
        else
            std::cout << green(L("  License expiry recorded for ") + username + "\n");
        break;
    }
    case 23:
    {
        // (v3.12.0) Odometer & service-interval tracking.
        const std::vector<Car *> fleet = system.serviceDueFleet();
        std::cout << L("\n  Fleet service status - most urgent first:\n");
        if (fleet.empty())
            std::cout << L("    no odometer readings recorded yet.\n");
        for (const Car *car : fleet)
        {
            std::cout << "    " << std::left << std::setw(16) << car->name() << std::right
                      << std::setw(8) << car->odometerKm() << " km  ";
            if (car->serviceOverdue())
                std::cout << red(L("OVERDUE by ") + std::to_string(-car->kmToService()) + L(" km"));
            else
                std::cout << L("due in ") << car->kmToService() << L(" km");
            std::cout << "\n";
        }
        std::string name;
        if (!readLine(L("  Car name to update (blank = done): "), name) || name.empty())
            break;
        int km;
        if (!readInt(L("  New odometer reading (km): "), km))
            break;
        std::string yn;
        bool serviced = false;
        if (readToken(L("  Mark serviced now? (y/n): "), yn))
            serviced = (yn == "y" || yn == "Y" || yn == "yes");
        std::string error;
        if (!system.recordOdometer(name, km, serviced, error))
            std::cout << red("  " + error + "\n");
        else
            std::cout << green(serviced ? L("  Service recorded.\n") : L("  Odometer updated.\n"));
        break;
    }
    case 24:
    {
        // (v3.12.0) One-command safety copy of every data file.
        std::time_t now = std::time(nullptr);
        std::tm tm = *std::localtime(&now);
        char stamp[32];
        std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm);
        const std::string dir = std::string("data/backups/") + stamp;
        std::string error;
        if (system.backupDataFiles("data", dir, error))
            std::cout << green(L("  Backup written to ") + dir + "\n");
        else
            std::cout << red("  " + error + "\n");
        break;
    }
    case 25:
        changeOwnPasswordScreen(system);
        break;
    case 26:
    {
        // (v3.15.0) The forgotten-password path - used to mean editing
        // users.csv by hand.
        std::string user, next, repeat;
        if (!readToken(L("  Username: "), user))
            return;
        if (!readPassword(L("  New password (min 8 chars): "), next))
            return;
        if (!readPassword(L("  Repeat the new password: "), repeat))
            return;
        if (next != repeat)
        {
            std::cout << red(L("  The two new passwords differ - nothing changed.\n"));
            break;
        }
        std::string error;
        if (system.resetUserPassword(user, next, error))
            std::cout << green(L("  Password of \"") + user +
                               L("\" reset; the account is unlocked.\n"));
        else
            std::cout << red(std::string("  ") + L(error.c_str()) + "\n");
        break;
    }
    case 27:
        printUserDirectory(system.userDirectory());
        break;
    case 28:
    {
        std::string name;
        if (!readToken(L("  Car name: "), name))
            return;
        const Car *car = system.findCar(name);
        if (!car)
        {
            std::cout << red(L("  No car named \"") + name + "\".\n");
            break;
        }
        std::cout << L("  Current daily rate: ") << money(car->pricePerDay()) << "\n";
        double rate = 0.0;
        if (!readDouble(L("  New daily rate: "), rate))
            return;
        std::string error;
        if (system.updateCarPrice(name, rate, error))
            std::cout << green(L("  Daily rate updated - returns are invoiced at the new rate.\n"));
        else
            std::cout << red(std::string("  ") + L(error.c_str()) + "\n");
        break;
    }
    case 29:
    {
        std::string name, confirm;
        if (!readToken(L("  Car to retire: "), name))
            return;
        if (!system.findCar(name))
        {
            std::cout << red(L("  No car named \"") + name + "\".\n");
            break;
        }
        if (!readLine(L("  Type the car name again to confirm: "), confirm) || confirm != name)
        {
            std::cout << yellow(L("  Not confirmed - the car stays in the fleet.\n"));
            break;
        }
        std::string error;
        std::size_t withdrawn = 0;
        if (system.retireCar(name, error, withdrawn))
        {
            std::cout << green(L("  \"") + name + L("\" retired from the fleet.\n"));
            if (withdrawn > 0)
                std::cout << yellow("  " + std::to_string(withdrawn) +
                                    L(" waitlist wish(es) for it were withdrawn.\n"));
        }
        else
            std::cout << red("  " + error + "\n");
        break;
    }
    default:
        break;
    }
}

/* ============================================================
 *  main
 * ============================================================ */

int main(int argc, char *argv[])
{
    // Non-interactive queries exit before touching data/.
    const cli::Options opts = cli::parse(argc, argv);
    if (!opts.error.empty())
    {
        std::cerr << "car_rental: " << opts.error << " — try --help\n";
        return 1;
    }

    // Plain output: the no-color.org convention (present and non-empty)
    // or the explicit --no-color flag.
    if (const char *nc = std::getenv("NO_COLOR"))
        if (*nc != '\0')
            g_colors = false;
    if (opts.noColor)
        g_colors = false;

#ifdef _WIN32
    // Persian UI strings are UTF-8; the legacy console needs the code
    // page flipped or every FA screen prints mojibake.
    SetConsoleOutputCP(65001);
#endif

    // The guided demo (--demo): build the scripted shift up front; from
    // here on readLine() pops its lines until the walkthrough ends.
    if (opts.demo)
    {
        g_demoOn = true;
        demoBuildScript();
    }

    // UI language (v3.6.0): --lang wins and persists, else the
    // persisted choice, else English — which keeps the CI contract
    // greps (--help, --demo markers) byte-stable. The guided demo
    // always plays in English unless --lang says otherwise: its
    // narration and the CI greps are part of the machine contract.
    if (!opts.lang.empty())
    {
        if (!i18n::setLangByName(opts.lang))
            std::cerr << "car_rental: unknown --lang '" << opts.lang
                      << "' (fa|en) — English kept\n";
        else if (!g_demoOn && !opts.showHelp && !opts.showVersion)
            i18n::persist();
    }
    else if (g_demoOn)
    {
        i18n::setLang(i18n::Lang::En);
    }
    else
    {
        i18n::loadPersisted();
    }

    if (opts.showVersion)
    {
        std::cout << "Car Rental Management System v" << APP_VERSION
                  << " — C++17, zero dependencies\n";
        return 0;
    }
    if (opts.showHelp)
    {
        std::cout << "Car Rental Management System v" << APP_VERSION
                  << "\n"
                     "\n"
                     "Usage: car_rental [option]\n"
                     "\n"
                     "  (no option)    start the interactive console app\n"
                     "  -v, --version  print version and exit\n"
                     "  -h, --help     show this help and exit\n"
                     "  --no-color     plain output (pipes, logs, CI)\n"
                     "  --demo         guided walkthrough: one full shift,\n"
                     "                 narrated, no typing (fresh in-memory fleet)\n"
                     "  --serve [port] read-only REST API over the loaded data\n"
                     "                 (default port 8080, binds 127.0.0.1)\n"
                     "  --bind ADDR    REST listen address (numeric IPv4)\n"
                     "  --token SECRET require 'Authorization: Bearer SECRET'\n"
                     "                 (prefer the CRS_API_TOKEN environment\n"
                     "                 variable: arguments show up in `ps`)\n"
                     "  --reset-password USER\n"
                     "                 offline recovery: set a new password\n"
                     "                 for USER in ./data and unlock it\n"
                     "\n"
                     "Plain output also follows the NO_COLOR environment\n"
                     "variable (no-color.org).\n"
                     "\n"
                     "Demo accounts (auto-seeded on first run):\n"
                     "  manager  admin / manager123\n"
                     "  staff    sara  / staff123\n"
                     "  customer ali   / customer123\n"
                     "\n"
                     "No compiler? The same binary runs in your browser:\n"
                     "  https://abolfazlrwm.github.io/Car-Rental-System/demo.html\n";
        return 0;
    }

    RentalManager system;
    bool running = true;

    printBanner();

    // Load persisted state; a fresh clone gets a ready-to-demo fleet.
    // (v3.14.0) The interactive browser demo restores the previous
    // session from storage first; --demo stays fresh by design.
    bool restoredInBrowser = false;
#ifdef __EMSCRIPTEN__
    if (!g_demoOn)
        restoredInBrowser = webStoreRestore(system);
#endif
    // (v3.15.0) Loading never throws on malformed content any more, but a
    // last line of defence keeps an unexpected failure (allocation,
    // file system) from killing the program before the user sees why.
    bool loaded = false;
    if (!restoredInBrowser && !g_demoOn)
    {
        try
        {
            loaded = system.loadData();
        }
        catch (const std::exception &e)
        {
            std::cerr << "car_rental: could not load ./data (" << e.what()
                      << ") - the files are left untouched; fix or move them and restart.\n";
            return 1;
        }
    }

    if (restoredInBrowser)
        std::cout << green(L("  Restored the previous session from browser storage.\n"));
    else if (g_demoOn)
    {
        // The guided demo plays on a fresh in-memory fleet: ./data is
        // neither read nor written, so it can run anywhere, any time.
        system.seedDemoData();
        std::cout << yellow(L("  Guided demo fleet: fresh, in-memory — ./data is untouched.\n"));
    }
    else if (loaded)
    {
        std::cout << green(L("  Loaded saved state from ./data\n"));
        const LoadReport &report = system.lastLoadReport();
        if (!report.clean())
        {
            std::cout << yellow(L("  Warning: some saved data was damaged - ") +
                                std::to_string(report.rowsSkipped) + L(" row(s) skipped, ") +
                                std::to_string(report.fieldsRepaired) +
                                L(" value(s) reset to safe defaults:\n"));
            for (std::size_t i = 0; i < report.messages.size() && i < 8; ++i)
                std::cout << yellow("    " + report.messages[i] + "\n");
            if (report.messages.size() > 8)
                std::cout << yellow(L("    ... and ") + std::to_string(report.messages.size() - 8) +
                                    L(" more.\n"));
            if (!report.preservedCopy.empty())
                std::cout << yellow(L("  The original files were preserved in ") +
                                    report.preservedCopy + "\n");
        }
    }
    else
    {
        system.seedDemoData();
        std::cout << yellow(L("  First run: demo fleet + accounts seeded.\n"));
        std::cout << L("    manager  -> admin / manager123\n    staff    -> sara / staff123\n    "
                       "customer -> ali  / customer123\n");
        if (i18n::lang() == i18n::Lang::En)
            std::cout << yellow("  Tip: run with --lang fa for the Persian interface.\n");
    }

    // (v3.15.0) Offline account recovery: --reset-password replaces the
    // menu loop. Anyone who can run the binary on ./data could edit
    // users.csv by hand anyway; this does it safely and leaves a trace.
    if (!opts.resetPasswordUser.empty())
    {
        if (g_demoOn || opts.servePort > 0)
        {
            std::cerr << "car_rental: --reset-password cannot be combined with --demo or --serve\n";
            return 1;
        }
        if (!loaded)
        {
            std::cerr << "car_rental: no saved data in ./data - nothing to reset\n";
            return 1;
        }
        const std::string &who = opts.resetPasswordUser;
        if (!system.userExists(who))
        {
            std::cerr << "car_rental: no account named '" << who << "' in ./data\n";
            return 1;
        }
        std::cout << bold(L("\n  Offline password reset for ") + who + "\n");
        std::string first, second;
        if (!readPassword(L("  New password (min 8 chars): "), first) ||
            !readPassword(L("  Repeat the new password: "), second))
            return 1;
        if (first != second)
        {
            std::cerr << "car_rental: the two passwords differ - nothing changed\n";
            return 1;
        }
        std::string error;
        if (!system.recoverAccount(who, first, error) || !system.saveData("data", error))
        {
            std::cerr << "car_rental: " << error << "\n";
            return 1;
        }
        std::cout << green(L("  Password set and account unlocked - you can log in now.\n"));
        return 0;
    }

    // (v3.7.0) Read-only REST API: --serve replaces the menu loop.
    if (opts.servePort > 0)
    {
        if (g_demoOn)
        {
            std::cout << red(L("  --serve and --demo cannot be combined.\n"));
            return 1;
        }
        // (v3.15.0) The token may come from the environment: a --token
        // argument is visible to every local user through `ps` and
        // /proc/<pid>/cmdline, an environment variable is not.
        std::string apiToken = opts.apiToken;
        if (apiToken.empty())
            if (const char *fromEnv = std::getenv("CRS_API_TOKEN"))
                apiToken = fromEnv;
        if (apiToken.size() > 512)
        {
            std::cerr << "car_rental: CRS_API_TOKEN must be 1..512 bytes\n";
            return 1;
        }
        if (!apiToken.empty() && apiToken.size() < 16)
            std::cerr << "car_rental: warning: the API token is shorter than 16 characters "
                         "and easy to guess - use e.g. `openssl rand -hex 32`\n";
        std::string serveError;
        const int serveExit =
            rest::serve(system, opts.servePort, opts.bindAddress, apiToken, serveError);
        if (serveExit != 0)
            std::cerr << "car_rental: " << serveError << "\n";
        return serveExit == 0 ? 0 : 1;
    }

    // What is on disk right now: a loaded or restored state is already
    // saved; a freshly seeded one is written by the first autosave.
    if (loaded || restoredInBrowser)
        g_savedRevision = system.auditLog().size();

    while (running && !g_inputClosed)
    {
        if (!system.isLoggedIn())
        {
            std::cout << bold(cyan(L("\n===== MAIN MENU =====\n")));
            std::cout << L("  1. Register (customer)\n  2. Login\n  3. Exit\n")

                ;

            switch (readMenuChoice(L("  Choice: "), 1, 3))
            {
            case 1:
                registerScreen(system);
                break;
            case 2:
                loginScreen(system);
                break;
            case 3:
                if (!confirmExit(system))
                    break;
                running = false;
                std::cout << cyan(L("  Goodbye!\n"));
                break;
            default:
                break;
            }
        }
        else
        {
            const std::string role = system.currentUserRole();
            if (role == "Customer")
                customerMenu(system, running);
            else if (role == "Staff")
                staffMenu(system, running);
            else
                managerMenu(system, running);
        }
        autosave(system); // (v3.15.0) every completed action is on disk
    }

    if (g_inputClosed)
        std::cout << yellow(L("\n  Input closed - saving and exiting.\n"));

    // Persist whatever is still unsaved so the next run continues where
    // we left off. (--demo never writes: its fleet was in-memory by design.)
    if (!g_demoOn && system.auditLog().size() != g_savedRevision)
    {
        std::string error;
        if (!system.saveData("data", error))
        {
            std::cerr << "car_rental: could not save data: " << error << "\n";
            return 1;
        }
#ifdef __EMSCRIPTEN__
        webStoreSync();
#endif
    }
    return 0;
}
