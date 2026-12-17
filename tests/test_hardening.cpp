/**
 * ============================================================
 *  Regression suites for the v3.15.0 engineering audit
 * ============================================================
 *  Every finding of the audit that could be reproduced has a test
 *  here that FAILED against v3.14.0 and passes now: the CSV-injection
 *  privilege escalation, the startup crashes on corrupt data, the
 *  lost maintenance history, the type confusion and out-of-bounds
 *  write reachable from data files, the money precision loss, and
 *  the codec / validation / atomic-write building blocks that fix
 *  them.
 * ============================================================
 */

#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "../basic_structures/AVLTree.h"
#include "../manager_system/Analytics.h"
#include "../manager_system/AtomicFile.h"
#include "../manager_system/Cli.h"
#include "../manager_system/Csv.h"
#include "../manager_system/Date.h"
#include "../manager_system/Permissions.h"
#include "../manager_system/Recurring.h"
#include "../manager_system/RentalManager.h"
#include "../manager_system/RestServer.h"
#include "../manager_system/User.h"
#include "../manager_system/Validation.h"
#include "TestFramework.h"

namespace fs = std::filesystem;

namespace
{

void writeText(const std::string &path, const std::string &body)
{
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << body;
}

std::string readText(const std::string &path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream all;
    all << in.rdbuf();
    return all.str();
}

std::vector<std::vector<std::string>> parseAll(const std::string &text)
{
    std::istringstream in(text);
    csv::Reader reader(in);
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> fields;
    while (reader.next(fields))
        rows.push_back(fields);
    return rows;
}

bool reportMentions(const LoadReport &report, const std::string &needle)
{
    for (const std::string &m : report.messages)
        if (m.find(needle) != std::string::npos)
            return true;
    return false;
}

/* ============================================================
 *  CSV codec
 * ============================================================ */
void testCsvCodec()
{
    // Plain fields stay byte-identical to the historic output.
    CHECK_EQ(csv::escape("Benz C200"), std::string("Benz C200"));
    CHECK_EQ(csv::escape(""), std::string(""));
    // Quoting rules: comma, quote, CR/LF and edge whitespace.
    CHECK_EQ(csv::escape("a,b"), std::string("\"a,b\""));
    CHECK_EQ(csv::escape("say \"hi\""), std::string("\"say \"\"hi\"\"\""));
    CHECK_EQ(csv::escape("two\nlines"), std::string("\"two\nlines\""));
    CHECK_EQ(csv::escape(" padded"), std::string("\" padded\""));

    // Formula neutralisation for report cells (OWASP CSV injection).
    CHECK_EQ(csv::escapeForSpreadsheet("=1+1"), std::string("'=1+1"));
    CHECK_EQ(csv::escapeForSpreadsheet("+cmd"), std::string("'+cmd"));
    CHECK_EQ(csv::escapeForSpreadsheet("-2"), std::string("'-2"));
    CHECK_EQ(csv::escapeForSpreadsheet("@SUM(A1)"), std::string("'@SUM(A1)"));
    CHECK_EQ(csv::escapeForSpreadsheet("=HYPERLINK(\"x\",\"y\")"),
             std::string("\"'=HYPERLINK(\"\"x\"\",\"\"y\"\")\""));
    CHECK_EQ(csv::escapeForSpreadsheet("Peugeot"), std::string("Peugeot"));

    // Round trip through the reader: hostile fields come back exact.
    const std::vector<std::string> hostile = {
        "plain", "a,b",    "say \"hi\"", "two\nlines", "crlf\r\nend",
        "",      " edge ", ",,,",        "\"",         "\xD8\xB9\xD9\x84\xDB\x8C"};
    std::string line;
    for (std::size_t i = 0; i < hostile.size(); ++i)
        line += (i ? "," : "") + csv::escape(hostile[i]);
    const auto rows = parseAll(line + "\n" + line + "\n");
    CHECK_EQ(rows.size(), std::size_t(2));
    if (rows.size() == 2)
    {
        CHECK(rows[0] == hostile);
        CHECK(rows[1] == hostile);
    }

    // CRLF files, a UTF-8 BOM, blank lines and a missing final newline.
    const auto crlf = parseAll("\xEF\xBB\xBFh1,h2\r\na,b\r\n\r\nc,\"d,e\"");
    CHECK_EQ(crlf.size(), std::size_t(4));
    if (crlf.size() == 4)
    {
        CHECK(crlf[0][0] == "h1" && crlf[0][1] == "h2");
        CHECK(crlf[1][1] == "b"); // no stray '\r'
        CHECK(csv::isBlankRecord(crlf[2]));
        CHECK(crlf[3][1] == "d,e");
    }
    // A trailing comma is an empty last field.
    const auto trailing = parseAll("x,\n");
    CHECK(trailing.size() == 1 && trailing[0].size() == 2 && trailing[0][1].empty());

    // Strict number parsing: no exceptions, no NaN/Inf, no garbage.
    int i = 0;
    CHECK(csv::parseInt("42", i) && i == 42);
    CHECK(csv::parseInt(" -7 ", i) && i == -7);
    CHECK(!csv::parseInt("", i));
    CHECK(!csv::parseInt("12abc", i));
    CHECK(!csv::parseInt("99999999999", i)); // out of int range
    CHECK(!csv::parseInt("4.5", i));
    double d = 0.0;
    CHECK(csv::parseDouble("846.81", d) && approx(d, 846.81));
    CHECK(csv::parseDouble("1e3", d) && approx(d, 1000.0));
    CHECK(!csv::parseDouble("nan", d));
    CHECK(!csv::parseDouble("inf", d));
    CHECK(!csv::parseDouble("1e999", d));
    CHECK(!csv::parseDouble("12,5", d));
    CHECK(!csv::parseDouble(" Turbo", d));

    // Shortest round-trip number formatting.
    CHECK_EQ(csv::formatNumber(846.81), std::string("846.81"));
    CHECK_EQ(csv::formatNumber(180), std::string("180"));
    CHECK_EQ(csv::formatNumber(0.0), std::string("0"));
    CHECK_EQ(csv::formatNumber(-0.0), std::string("0"));
    CHECK_EQ(csv::formatNumber(123456.78), std::string("123456.78")); // was "123457"
    CHECK_EQ(csv::formatNumber(1318.086), std::string("1318.086"));   // was "1318.09"
    CHECK_EQ(csv::formatNumber(std::nan("")), std::string("0"));

    // Money for reports: cents, no binary noise, no lost units.
    CHECK_EQ(csv::formatMoney(19 * 0.1), std::string("1.9"));
    CHECK_EQ(csv::formatMoney(900.0 - 53.19), std::string("846.81"));
    CHECK_EQ(csv::formatMoney(1318.086), std::string("1318.09"));
    CHECK_EQ(csv::formatMoney(123456.78), std::string("123456.78"));
    CHECK_EQ(csv::formatMoney(540.0), std::string("540"));
    CHECK_EQ(csv::formatMoney(-0.0), std::string("0"));
    CHECK_EQ(csv::formatMoney(std::nan("")), std::string("0"));
    CHECK_EQ(csv::formatMoney(std::numeric_limits<double>::infinity()), std::string("0"));
    // Scaling a large finite amount to cents used to change it or print it as zero.
    for (const double amount : {100000000000000.03, std::numeric_limits<double>::max()})
    {
        CHECK_EQ(csv::formatMoney(amount), csv::formatNumber(amount));
        CHECK_EQ(csv::formatMoney(-amount), csv::formatNumber(-amount));
    }
    for (const double v : {0.1, 1.0 / 3.0, 2.0 / 3.0 * 1e6, 9876543.21, 1e-9, 4.35, 1e15 + 0.5})
    {
        double back = 0.0;
        CHECK(csv::parseDouble(csv::formatNumber(v), back) && back == v);
    }
}

/* ============================================================
 *  Validation rules
 * ============================================================ */
void testValidationRules()
{
    std::string why;
    // Usernames.
    CHECK(validation::isValidUsername("ali", why));
    CHECK(validation::isValidUsername("x", why));
    CHECK(validation::isValidUsername("reza.k_99-b", why));
    CHECK(validation::isValidUsername("\xD8\xB9\xD9\x84\xDB\x8C", why)); // Persian "Ali"
    CHECK(!validation::isValidUsername("", why));
    CHECK(!validation::isValidUsername(std::string(33, 'a'), why));
    CHECK(!validation::isValidUsername("eve,salt,hash,Manager", why)); // the injection
    CHECK(!validation::isValidUsername("john doe", why));
    CHECK(!validation::isValidUsername("-rf", why));
    CHECK(!validation::isValidUsername("=cmd", why));
    CHECK(!validation::isValidUsername("@home", why));
    CHECK(!validation::isValidUsername("quote\"d", why));
    CHECK(!validation::isValidUsername("esc\x1b[2J", why)); // terminal escape injection
    CHECK(!validation::isValidUsername("bad\xC3", why));    // truncated UTF-8
    CHECK(!why.empty());

    // Passwords: NIST minimum of 8, a sane maximum, no line breaks.
    CHECK(validation::isValidPassword("12345678", why));
    CHECK(validation::isValidPassword("correct horse battery staple", why));
    CHECK(!validation::isValidPassword("1234567", why));
    CHECK(!validation::isValidPassword(std::string(129, 'p'), why));
    CHECK(!validation::isValidPassword("line\nbreak!", why));

    // Car names and brands.
    CHECK(validation::isValidLabel("Peugeot 206, Turbo", "Car name", why)); // commas are fine
    CHECK(validation::isValidLabel("P\\206 \"GT\"", "Car name", why));
    CHECK(!validation::isValidLabel("", "Car name", why));
    CHECK(!validation::isValidLabel(" Pride", "Car name", why));
    CHECK(!validation::isValidLabel("Pride ", "Car name", why));
    CHECK(!validation::isValidLabel("Multi\nLine", "Car name", why));
    CHECK(!validation::isValidLabel(std::string(41, 'c'), "Brand", why));
    CHECK(why.find("Brand") != std::string::npos);

    // Money.
    CHECK(validation::isValidDailyRate(45.0, why));
    CHECK(!validation::isValidDailyRate(0.0, why));
    CHECK(!validation::isValidDailyRate(-5.0, why));
    CHECK(!validation::isValidDailyRate(std::nan(""), why));
    CHECK(!validation::isValidDailyRate(1e9, why));
    CHECK(validation::isValidCost(0.0, why));
    CHECK(!validation::isValidCost(-0.01, why));
    CHECK(!validation::isValidCost(std::nan(""), why)); // used to slip past `cost < 0`
    CHECK(!validation::isValidCost(1e12, why));
    CHECK(validation::isValidNote("brake pads, front", why));
    CHECK(!validation::isValidNote(std::string(201, 'n'), why));

    // UTF-8 well-formedness.
    CHECK(validation::isWellFormedUtf8("plain"));
    CHECK(validation::isWellFormedUtf8("\xF0\x9F\x9A\x97"));  // U+1F697 (car emoji)
    CHECK(!validation::isWellFormedUtf8("\xC0\xAF"));         // overlong '/'
    CHECK(!validation::isWellFormedUtf8("\xED\xA0\x80"));     // surrogate half
    CHECK(!validation::isWellFormedUtf8("\xF4\x90\x80\x80")); // > U+10FFFF
    CHECK(!validation::isWellFormedUtf8("\x80"));
}

/* ============================================================
 *  Atomic file replacement
 * ============================================================ */
void testAtomicFileWrites()
{
    const std::string dir = scratchDir("crs_atomic");
    removeTree(dir);
    std::string error;
    const std::string path = dir + "/nested/state.csv";
    CHECK(writeFileAtomically(path, "v1\n", error)); // parents created on demand
    CHECK_EQ(readText(path), std::string("v1\n"));
    CHECK(writeFileAtomically(path, "v2\nmore\n", error));
    CHECK_EQ(readText(path), std::string("v2\nmore\n"));
    CHECK(!fs::exists(path + ".tmp")); // no temp file left behind

    // A target that cannot be replaced (a directory sits there): the
    // write fails loudly instead of reporting success.
    fs::create_directories(dir + "/blocked.csv/inner");
    error.clear();
    CHECK(!writeFileAtomically(dir + "/blocked.csv", "data", error));
    CHECK(!error.empty());
    CHECK(fs::is_directory(dir + "/blocked.csv/inner")); // untouched

    // A directory is never a state file, even if it is empty and removable.
    const auto emptyTarget = dir + "/empty.csv";
    fs::create_directory(emptyTarget);
    CHECK(!writeFileAtomically(emptyTarget, "data", error));
    CHECK(fs::is_directory(emptyTarget));

    // A pre-existing sibling is not ours to truncate, rename or clean up.
    const auto occupied = path + ".tmp";
    writeText(occupied, "keep these notes");
    CHECK(writeFileAtomically(path, "replacement", error));
    CHECK_EQ(readText(occupied), std::string("keep these notes"));
    CHECK_EQ(readText(path), std::string("replacement"));
    removeTree(dir);
}

/* ============================================================
 *  Persistence hardening (each block replays a confirmed finding)
 * ============================================================ */
void testPersistenceHardening()
{
    const std::string base = scratchDir("crs_persist_hardening");
    removeTree(base);
    std::string err;

    // ---- Finding: CSV injection -> privilege escalation ------------------
    {
        const std::string salt = "00112233445566778899aabbccddeeff";
        const std::string evil =
            "mallory," + salt + "," + User::deriveHash(salt, "owned!!!") + ",Manager,0,0,0,0,0,0,";
        RentalManager m;
        m.seedDemoData();
        CHECK(!m.registerCustomer(evil, "whatever1", err)); // refused at the door
        CHECK(err.find("Username") != std::string::npos);
        CHECK(!m.userExists(evil));

        // Defense in depth: even a legacy account whose name holds commas
        // (allowed by v3.14) round-trips as ONE field, never as columns.
        const std::string dir = base + "/injection";
        CHECK(m.saveData(dir));
        std::string users = readText(dir + "/users.csv");
        users += "\"legacy,name\"," + salt + "," + User::deriveHash(salt, "pw-legacy") +
                 ",Customer,0,0,12.5,0,0,0,\n";
        writeText(dir + "/users.csv", users);
        RentalManager reloaded;
        CHECK(reloaded.loadData(dir));
        CHECK(reloaded.lastLoadReport().clean());
        CHECK(reloaded.userExists("legacy,name"));
        CHECK(reloaded.saveData(dir));
        RentalManager again;
        CHECK(again.loadData(dir));
        CHECK(again.userExists("legacy,name"));
        CHECK(!again.userExists("legacy"));
        CHECK(again.login("legacy,name", "pw-legacy"));
        CHECK_EQ(again.currentUserRole(), std::string("Customer"));
        CHECK(approx(again.currentCustomerBalance(), 12.5));
    }

    // ---- Finding: a comma in a car name crashed the next start -----------
    {
        const std::string dir = base + "/comma";
        RentalManager m;
        m.seedDemoData();
        CHECK(m.addCar(new Car("Peugeot 206, Turbo", "Peugeot", 50.0), err));
        CHECK(m.saveData(dir));
        RentalManager reloaded;
        CHECK(reloaded.loadData(dir)); // used to throw std::invalid_argument
        CHECK(reloaded.lastLoadReport().clean());
        Car *turbo = reloaded.searchCar("Peugeot 206, Turbo");
        CHECK(turbo != nullptr && approx(turbo->pricePerDay(), 50.0));
        CHECK_EQ(reloaded.fleetSize(), std::size_t(9));
    }

    // ---- Finding: maintenance history vanished on restart ----------------
    {
        const std::string dir = base + "/maintenance";
        RentalManager m;
        m.seedDemoData();
        CHECK(m.recordMaintenance("Pride 131", "2026-11-01", "brake pads, front", 80.0, err));
        CHECK(m.finishMaintenance("Pride 131"));
        CHECK(m.recordMaintenance("Pride 131", "2026-11-20", "oil \"5W-30\"", 20.5, err));
        CHECK(m.saveData(dir));
        RentalManager reloaded;
        CHECK(reloaded.loadData(dir));
        const Car *pride = reloaded.searchCar("Pride 131");
        CHECK(pride != nullptr);
        if (pride)
        {
            CHECK_EQ(pride->maintenanceLog().size(), std::size_t(2));
            CHECK(approx(pride->maintenanceCost(), 100.5)); // not double-counted
            if (pride->maintenanceLog().size() == 2)
            {
                CHECK_EQ(pride->maintenanceLog()[0].description, std::string("brake pads, front"));
                CHECK_EQ(pride->maintenanceLog()[1].description, std::string("oil \"5W-30\""));
                CHECK(approx(pride->maintenanceLog()[1].cost, 20.5));
            }
            CHECK(pride->status() == CarStatus::Maintenance);
        }
    }

    // ---- Finding: money lost cents on every save (6 significant digits) --
    {
        const std::string dir = base + "/precision";
        RentalManager m;
        m.seedDemoData();
        Car *benz = m.searchCar("Benz C200");
        benz->addIncome(123456.78);
        m.searchCar("Quick R")->addIncome(1318.086);
        CHECK(m.saveData(dir));
        RentalManager reloaded;
        CHECK(reloaded.loadData(dir));
        CHECK(reloaded.searchCar("Benz C200")->totalIncome() == 123456.78); // was 123457
        CHECK(reloaded.searchCar("Quick R")->totalIncome() == 1318.086);
    }

    // ---- Finding: a booking row naming a Manager -> type confusion -------
    {
        const std::string dir = base + "/confusion";
        RentalManager m;
        m.seedDemoData();
        CHECK(m.saveData(dir));
        writeText(dir + "/reservations.csv",
                  "id,carName,customer,requestTime,startDate,endDate,seriesId\n"
                  "1,Quick R,admin,1,2026-12-01,2026-12-03,0\n"
                  "2,Quick R,ali,2,2026-12-10,2026-12-12,0\n");
        RentalManager reloaded;
        CHECK(reloaded.loadData(dir));
        CHECK_EQ(reloaded.searchCar("Quick R")->reservationCount(), std::size_t(1));
        CHECK_EQ(reloaded.lastLoadReport().rowsSkipped, std::size_t(1));
        CHECK(reportMentions(reloaded.lastLoadReport(), "is not a customer"));
        CHECK(!reloaded.lastLoadReport().preservedCopy.empty());
        CHECK(fs::exists(reloaded.lastLoadReport().preservedCopy + "/reservations.csv"));
        // The surviving booking is fully usable (ASan watches this path).
        CHECK(reloaded.deliverCar("Quick R", err));
        CHECK(reloaded.returnCar(
            "Quick R", reloaded.searchCar("Quick R")->currentReservation()->endDate(), err));
    }

    // ---- Finding: status 9 in cars.csv -> out-of-bounds analytics write --
    {
        const std::string dir = base + "/status";
        writeText(dir + "/users.csv", "username,salt,hash,role,blocked,failedLogins,balance\n");
        writeText(dir + "/cars.csv", "name,brand,pricePerDay,status,income,maintenanceCost\n"
                                     "Ghost,X,10,9,0,0\n"
                                     "Minus,X,10,-1,0,0\n");
        RentalManager m;
        CHECK(m.loadData(dir));
        CHECK_EQ(m.fleetSize(), std::size_t(2));
        CHECK(m.searchCar("Ghost")->status() == CarStatus::Available);
        CHECK(m.searchCar("Minus")->status() == CarStatus::Available);
        CHECK_EQ(m.lastLoadReport().fieldsRepaired, std::size_t(2));
        const AnalyticsReport report = buildAnalytics(m, Date::todaySerial());
        CHECK_EQ(report.fleetByStatus[0].count, 2);
        CHECK(rest::routeGet(m, "/reports/dashboard.png", "").status == 200);
    }

    // ---- Finding: corrupt numbers threw out of loadData (no try/catch) ---
    {
        const std::string dir = base + "/corrupt";
        const std::string salt = "abcd";
        const std::string hash = User::deriveHash(salt, "pass-corrupt");
        writeText(dir + "/users.csv",
                  "username,salt,hash,role,blocked,failedLogins,balance,loyaltyPoints,"
                  "lifetimePoints,completedRentals,licenseExpiry\n"
                  "neda," +
                      salt + "," + hash +
                      ",Customer,0,x,not-money,1e999,-4,7,2027-13-40\n"
                      "neda," +
                      salt + "," + hash +
                      ",Customer,0,0,0,0,0,0,\n" // duplicate
                      "root," +
                      salt + "," + hash +
                      ",Superuser,0,0,0\n" // unknown role
                      "short,row\n");
        writeText(dir + "/cars.csv",
                  "name,brand,pricePerDay,status,income,maintenanceCost\n"
                  "Pride 131,Saipa,abc,0,0,0\n"   // unpriceable -> skipped
                  "Quick R,Saipa,35,0,oops,nan\n" // repaired counters
                  "Quick R,Saipa,35,0,0,0\n");    // duplicate -> skipped, no leak
        writeText(dir + "/reservations.csv",
                  "id,carName,customer,requestTime,startDate,endDate,seriesId\n"
                  "1,Quick R,neda,1,2026-12-01,2026-12-05,0\n"
                  "2,Quick R,neda,2,2026-12-04,2026-12-06,0\n"    // overlaps #1
                  "1,Quick R,neda,3,2026-12-20,2026-12-21,0\n"    // duplicate id
                  "4,Quick R,neda,4,99999999999,2026-12-30,0\n"   // overflowing serial
                  "5,Quick R,neda,zz,2027-01-02,2027-01-03,x\n"); // repaired
        RentalManager m;
        bool threw = false;
        try
        {
            CHECK(m.loadData(dir));
        }
        catch (...)
        {
            threw = true;
        }
        CHECK(!threw);
        const LoadReport &report = m.lastLoadReport();
        CHECK(!report.clean());
        CHECK(reportMentions(report, "duplicate username 'neda'"));
        CHECK(reportMentions(report, "unknown role 'Superuser'"));
        CHECK(reportMentions(report, "bad pricePerDay 'abc'"));
        CHECK(reportMentions(report, "duplicate car 'Quick R'"));
        CHECK(reportMentions(report, "overlaps another booking"));
        CHECK(reportMentions(report, "duplicate id"));
        CHECK(reportMentions(report, "bad date range"));
        CHECK(m.userExists("neda") && !m.userExists("root") && !m.userExists("short"));
        CHECK_EQ(m.fleetSize(), std::size_t(1)); // one Quick R, listed once
        CHECK_EQ(m.searchCar("Quick R")->reservationCount(), std::size_t(2)); // #1 and #5
        CHECK(m.login("neda", "pass-corrupt"));
        CHECK(approx(m.currentCustomerBalance(), 0.0));
        CHECK_EQ(m.myLoyalty().points, 0);
        CHECK_EQ(m.myLoyalty().completedRentals, 7);
        CHECK(!report.preservedCopy.empty());
        CHECK(readText(report.preservedCopy + "/cars.csv").find("Pride 131") != std::string::npos);
    }

    // ---- CRLF data files (hand-edited on Windows) load cleanly ----------
    {
        const std::string dir = base + "/crlf";
        const std::string salt = "ef01";
        writeText(dir + "/users.csv",
                  "username,salt,hash,role,blocked,failedLogins,balance,loyaltyPoints,"
                  "lifetimePoints,completedRentals,licenseExpiry\r\n"
                  "sam," +
                      salt + "," + User::deriveHash(salt, "crlf-pass") +
                      ",Customer,0,0,5,0,0,0,2031-05-06\r\n");
        RentalManager m;
        CHECK(m.loadData(dir));
        CHECK(m.lastLoadReport().clean());
        CHECK(m.login("sam", "crlf-pass"));
        // The review list is manager data; a customer session sees nothing.
        CHECK(m.customersWithExpiringLicenses(0, 1000000).empty());
        m.logout();
        int expiry = 0;
        CHECK(Date::parseISO("2031-05-06", expiry));
        // The trailing '\r' used to make the license column unparseable.
        CHECK_EQ(m.customersWithExpiringLicenses(expiry, 0).size(), std::size_t(1));
    }

    // ---- Audit trail: a second load replaces instead of appending --------
    {
        const std::string dir = base + "/audit";
        RentalManager m;
        m.seedDemoData();
        CHECK(m.saveData(dir));
        RentalManager reloaded;
        CHECK(reloaded.loadData(dir));
        const std::size_t once = reloaded.auditLog().size();
        CHECK(reloaded.loadData(dir));
        CHECK_EQ(reloaded.auditLog().size(), once);
    }

    // ---- Backups include the new maintenance file -----------------------
    {
        const std::string dir = base + "/backup";
        RentalManager m;
        m.seedDemoData();
        CHECK(m.recordMaintenance("Dena Plus", "2026-10-10", "tyres", 300.0, err));
        CHECK(m.saveData(dir));
        CHECK(m.backupDataFiles(dir, dir + "/backups/manual", err));
        CHECK(fs::exists(dir + "/backups/manual/maintenance.csv"));
        CHECK(fs::exists(dir + "/backups/manual/users.csv"));
    }

    // ---- Saving reports failures instead of claiming success ------------
    {
        const std::string dir = base + "/readonly";
        fs::create_directories(dir + "/cars.csv/blocker"); // a directory where a file goes
        RentalManager m;
        m.seedDemoData();
        std::string saveError;
        CHECK(!m.saveData(dir, saveError));
        CHECK(saveError.find("cars.csv") != std::string::npos);
    }

    // ---- Report exports neutralise spreadsheet formulas -----------------
    {
        const std::string dir = base + "/reports";
        RentalManager m;
        m.seedDemoData();
        CHECK(m.addCar(new Car("=HYPERLINK(\"http://x\")", "Evil, Inc", 10.0), err));
        CHECK(m.exportFleetReport(dir + "/fleet.csv"));
        const auto rows = parseAll(readText(dir + "/fleet.csv"));
        bool found = false;
        for (const auto &row : rows)
            if (row.size() >= 2 && row[0] == "'=HYPERLINK(\"http://x\")")
                found = row[1] == "Evil, Inc";
        CHECK(found);
    }

    // ---- Date bounds: oversized legacy serials are refused --------------
    {
        int serial = 0;
        CHECK(!Date::parseFlexible("99999999999", serial));
        CHECK(!Date::parseFlexible("2932897", serial));
        CHECK(Date::parseFlexible("2932896", serial) && serial == Date::MAX_SERIAL);
        CHECK_EQ(Date::toISO(Date::MAX_SERIAL), std::string("9999-12-31"));
        CHECK(Date::isCalendarDate("1404-08-12"));
        CHECK(!Date::isCalendarDate("2026-02-30"));
        CHECK(!Date::isCalendarDate("2026-1-5"));
    }

    removeTree(base);
}

/* ============================================================
 *  Authentication hardening
 * ============================================================ */
void testAuthenticationHardening()
{
    const std::string base = scratchDir("crs_auth_hardening");
    removeTree(base);
    std::string err;

    // ---- Legacy 100k digests verify and are upgraded on login --------
    {
        const std::string dir = base + "/legacy";
        const std::string salt = "0123456789abcdef";
        writeText(dir + "/users.csv", "username,salt,hash,role,blocked,failedLogins,balance\n"
                                      "old," +
                                          salt + "," + User::pbkdf2Hex(salt, "pass1234", 100000) +
                                          ",Customer,0,0,0\n");
        RentalManager m;
        CHECK(m.loadData(dir));
        CHECK(m.login("old", "pass1234"));
        CHECK_EQ(m.auditLog().all().back().action, std::string("password.upgraded"));
        CHECK(m.saveData(dir));
        const std::string saved = readText(dir + "/users.csv");
        CHECK(saved.find("pbkdf2_sha256$" + std::to_string(User::currentIterations()) + "$") !=
              std::string::npos);
        CHECK(saved.find(User::pbkdf2Hex(salt, "pass1234", 100000)) == std::string::npos);
        m.logout();
        RentalManager reloaded;
        CHECK(reloaded.loadData(dir));
        CHECK(reloaded.login("old", "pass1234"));                     // the upgraded hash works
        CHECK(reloaded.auditLog().all().back().action == "login.ok"); // no second upgrade
        reloaded.logout();
        CHECK(!reloaded.login("old", "pass12345"));
    }

    // ---- The precomputed demo hashes are right at production strength
    {
        const int testIterations = User::currentIterations();
        User::setIterationsForTesting(User::DEFAULT_ITERATIONS);
        RentalManager m;
        m.seedDemoData(); // restores the precomputed 600k digests
        CHECK(m.login("admin", "manager123"));
        m.logout();
        CHECK(m.login("sara", "staff123"));
        m.logout();
        CHECK(m.login("ali", "customer123"));
        m.logout();
        CHECK(!m.login("ali", "customer124"));
        User::setIterationsForTesting(testIterations);
    }

    // ---- Unknown usernames are audited like wrong passwords ----------
    {
        RentalManager m;
        m.seedDemoData();
        CHECK(!m.login("nobody", "whatever1"));
        CHECK_EQ(m.auditLog().all().back().action, std::string("login.failed"));
        CHECK(!m.isLoggedIn());
    }

    // ---- Lockout safety: no self-block, never the last manager -------
    {
        RentalManager m;
        m.seedDemoData();
        CHECK(m.login("admin", "manager123"));
        CHECK(!m.blockUser("admin", err));
        CHECK(err.find("own account") != std::string::npos);
        CHECK(!m.isUserBlocked("admin"));
        CHECK(m.blockUser("sara", err)); // staff can be blocked
        CHECK(m.registerStaffAccount("boss2", "boss2-pass", "Manager", err));
        CHECK(m.blockUser("boss2", err)); // two managers: one may go
        CHECK(m.unblockUser("boss2"));
        m.logout();
        CHECK(m.login("boss2", "boss2-pass"));
        CHECK(m.blockUser("admin", err)); // boss2 blocks admin: one manager left
        CHECK(!m.blockUser("ghost", err));
        CHECK_EQ(err, std::string("No such user."));
        m.logout();

        // Programmatic (no session) path: the last active manager stays.
        RentalManager solo;
        solo.seedDemoData();
        CHECK(!solo.blockUser("admin", err));
        CHECK(err.find("last active manager") != std::string::npos);
        CHECK(solo.blockUser("ali", err));
    }

    // ---- REST token compare shares the fixed constant-time routine ----
    {
        CHECK(rest::timingSafeEqual("s3cret", "s3cret"));
        CHECK(!rest::timingSafeEqual("s3cret", "s3cret" + std::string(256, '\0')));
    }

    removeTree(base);
}

/* ============================================================
 *  Access control at the facade + booking business rules
 * ============================================================ */
void testFacadeAccessControl()
{
    std::string err;
    const std::string base = scratchDir("crs_rbac_hardening");
    removeTree(base);

    // Each privileged operation, attempted from a CUSTOMER session: all
    // of these succeeded on v3.14.0 because the facade never checked.
    RentalManager m;
    m.seedDemoData();
    CHECK(m.login("ali", "customer123"));
    const int today = Date::todaySerial();
    CHECK(m.makeReservation("Quick R", today + 1, today + 2, err));

    const std::size_t before = m.auditLog().size();
    CHECK(!m.addCar(new Car("Stolen GT", "X", 10.0), err)); // deleted, not leaked
    CHECK(m.searchCar("Stolen GT") == nullptr);
    CHECK(!m.sendToMaintenance("Dena Plus"));
    CHECK(!m.recordMaintenance("Dena Plus", "2026-11-01", "fake", 1.0, err));
    CHECK(!m.deliverCar("Quick R", err));
    CHECK(!m.returnCar("Quick R", today + 1, err));
    CHECK(!m.backupDataFiles(base, base + "/b", err));
    CHECK(m.customersWithExpiringLicenses(0, 1000000).empty());
    CHECK(m.recentAuditEntries(10).empty());
    CHECK(m.searchCar("Dena Plus")->status() == CarStatus::Available);
    CHECK(m.searchCar("Quick R")->status() == CarStatus::Reserved);

    // Every refusal is in the trail, attributed and explained.
    const std::vector<AuditEntry> trail = m.auditLog().all();
    std::size_t denials = 0;
    for (std::size_t i = before; i < trail.size(); ++i)
        if (!trail[i].allowed && trail[i].actor == "ali")
            ++denials;
    CHECK_EQ(denials, std::size_t(8)); // one per refused call above
    CHECK(trail.back().detail.find("view-audit-log") != std::string::npos);
    m.logout();

    // Staff: the front-desk trio works, fleet and data management do not.
    CHECK(m.login("sara", "staff123"));
    CHECK(m.deliverCar("Quick R", err));
    CHECK(m.returnCar("Quick R", today + 2, err));
    CHECK(m.sendToMaintenance("Dena Plus"));
    CHECK(m.finishMaintenance("Dena Plus"));
    CHECK(!m.addCar(new Car("Staff Car", "X", 10.0), err));
    CHECK(!m.backupDataFiles(base, base + "/b", err));
    CHECK(m.recentAuditEntries(5).empty());
    m.logout();

    // Managers hold every key.
    CHECK(m.login("admin", "manager123"));
    CHECK(m.addCar(new Car("Manager Car", "X", 10.0), err));
    CHECK(m.saveData(base));
    CHECK(m.backupDataFiles(base, base + "/b", err));
    CHECK_EQ(m.recentAuditEntries(5).size(), std::size_t(5));
    CHECK(rolePermissions("Manager").size() == 9);
    CHECK(std::string(permissionName(Permission::MANAGE_FLEET)) == "manage-fleet");
    CHECK(std::string(permissionName(Permission::MANAGE_DATA)) == "manage-data");
    CHECK(!roleHasPermission("Staff", Permission::MANAGE_FLEET));
    m.logout();
    removeTree(base);
}

void testBookingRuleFixes()
{
    std::string err;
    const int today = Date::todaySerial();

    // ---- License checks cover moves, series moves and waitlists ------
    {
        RentalManager m;
        m.seedDemoData();
        CHECK(m.setCustomerLicenseExpiry("ali", today + 10, err));
        CHECK(m.login("ali", "customer123"));
        CHECK(m.makeReservation("Quick R", today + 2, today + 4, err));
        // Direct booking past the expiry: refused (v3.12 behaviour).
        CHECK(!m.makeReservation("Dena Plus", today + 20, today + 22, err));
        // Moving the valid booking past the expiry used to succeed.
        const int id = m.myReservations().front()->id();
        CHECK(!m.rescheduleReservation(id, today + 20, today + 25, today, err));
        CHECK(err.find("license") != std::string::npos);
        CHECK(m.myReservations().front()->startDate() == today + 2);          // untouched
        CHECK(m.rescheduleReservation(id, today + 3, today + 5, today, err)); // inside: fine

        // Series: created inside the window, then shifted out of it.
        int seriesId = 0;
        CHECK(m.makeRecurringReservation("Samand LX", today + 1, today + 1, RecurrencePlan::Weekly,
                                         2, seriesId, err));
        CHECK(m.rescheduleSeries(seriesId, today + 30, today, err) == 0);
        CHECK(err.find("license") != std::string::npos);

        // Waitlist: a wish that ends after the expiry is refused up front.
        m.logout();
        CHECK(m.registerCustomer("neda", "pass-neda1"));
        CHECK(m.login("neda", "pass-neda1"));
        CHECK(m.makeReservation("Benz C200", today + 5, today + 9, err));
        m.logout();
        CHECK(m.login("ali", "customer123"));
        CHECK(!m.joinWaitlist("Benz C200", today + 6, today + 12, err)); // ends after expiry
        CHECK(err.find("license") != std::string::npos);
        CHECK(m.joinWaitlist("Benz C200", today + 6, today + 8, err)); // ends before it
        m.logout();
    }

    // ---- Waitlist promotion skips wishes the license no longer covers -
    {
        RentalManager m;
        m.seedDemoData();
        CHECK(m.registerCustomer("neda", "pass-neda1"));
        CHECK(m.registerCustomer("omid", "pass-omid1"));
        CHECK(m.login("neda", "pass-neda1"));
        CHECK(m.makeReservation("Pride 131", today + 1, today + 3, err));
        m.logout();
        CHECK(m.login("ali", "customer123"));
        CHECK(m.joinWaitlist("Pride 131", today + 2, today + 4, err)); // first in line
        m.logout();
        CHECK(m.login("omid", "pass-omid1"));
        CHECK(m.joinWaitlist("Pride 131", today + 2, today + 5, err)); // second
        m.logout();
        // ali's license lapses while he waits.
        CHECK(m.setCustomerLicenseExpiry("ali", today + 3, err));
        CHECK(m.login("sara", "staff123"));
        CHECK(m.deliverCar("Pride 131", err));
        CHECK(m.returnCar("Pride 131", today + 3, err)); // frees the window
        const Car *pride = m.searchCar("Pride 131");
        CHECK(pride->currentReservation() != nullptr);
        CHECK(pride->currentReservation()->customer()->username() == "omid");
        CHECK_EQ(pride->waitlistCount(), std::size_t(1)); // ali's wish waits on
        m.logout();
    }

    // ---- Renewal: only an overlapping booking blocks it ---------------
    {
        RentalManager m;
        m.seedDemoData();
        CHECK(m.registerCustomer("neda", "pass-neda1"));
        CHECK(m.login("ali", "customer123"));
        CHECK(m.makeReservation("Quick R", today, today + 2, err));
        m.logout();
        CHECK(m.login("neda", "pass-neda1"));
        CHECK(m.makeReservation("Quick R", today + 60, today + 62, err)); // months later
        m.logout();
        CHECK(m.login("sara", "staff123"));
        CHECK(m.deliverCar("Quick R", err));
        m.logout();
        CHECK(m.login("ali", "customer123"));
        CHECK(!m.renewRental("Quick R", 0, err));
        CHECK(!m.renewRental("Quick R", RentalManager::MAX_RENEWAL_DAYS + 1, err));
        CHECK(m.renewRental("Quick R", 3, err)); // refused on v3.14.0
        CHECK_EQ(m.auditLog().all().back().action, std::string("rental.renewed"));
        CHECK_EQ(m.searchCar("Quick R")->currentReservation()->endDate(), today + 5);
        CHECK(!m.renewRental("Quick R", 60, err)); // would run into neda's booking
        CHECK(err.find(Date::toISO(today + 59)) != std::string::npos); // latest return
        CHECK_EQ(m.searchCar("Quick R")->currentReservation()->endDate(), today + 5);
        m.logout();
    }

    // ---- serveWaitlist names the customer it actually booked ----------
    {
        RentalManager m;
        m.seedDemoData();
        CHECK(m.registerCustomer("neda", "pass-neda1"));
        CHECK(m.login("ali", "customer123"));
        CHECK(m.makeReservation("Tucson 2023", today + 1, today + 2, err)); // earliest
        CHECK(m.makeReservation("Tucson 2023", today + 6, today + 8, err));
        m.logout();
        CHECK(m.login("neda", "pass-neda1"));
        CHECK(m.joinWaitlist("Tucson 2023", today + 7, today + 9, err));
        m.logout();
        CHECK(m.login("ali", "customer123"));
        const int laterId = m.myReservations().back()->id();
        CHECK(m.rescheduleReservation(laterId, today + 12, today + 13, today, err)); // frees 6..8
        m.logout();
        CHECK(m.login("sara", "staff123"));
        std::string who;
        CHECK(m.serveWaitlist("Tucson 2023", err, who));
        CHECK_EQ(who, std::string("neda")); // v3.14 printed "ali" (earliest booking)
        m.logout();
    }

    // ---- Recurring series stay inside the representable calendar ------
    {
        std::vector<int> starts;
        CHECK(!buildSeriesStarts(RecurrencePlan::Weekly, Date::MAX_SERIAL - 10, 3, 3, starts));
        CHECK(buildSeriesStarts(RecurrencePlan::Weekly, Date::MAX_SERIAL - 20, 3, 3, starts));
    }
}

/* ============================================================
 *  REST router and server helpers
 * ============================================================ */
void testRestHardening()
{
    std::string err;
    RentalManager m;
    m.seedDemoData();
    const int today = Date::todaySerial();
    CHECK(m.login("ali", "customer123"));
    CHECK(m.makeReservation("Quick R", today + 1, today + 2, err));
    CHECK(m.makeReservation("Dena Plus", today + 3, today + 3, err));
    CHECK(m.makeReservation("Benz C200", today + 20, today + 21, err)); // outside 7 days
    m.logout(); // a server never has a session

    // /pickups answered an empty list on v3.14.0 (customer-only view).
    const RentalManager &readOnly = m; // the router only needs const access
    rest::Response r = rest::routeGet(readOnly, "/pickups", "days=7");
    CHECK_EQ(r.status, 200);
    CHECK(r.body.find("\"count\":2") != std::string::npos);
    CHECK(r.body.find("\"car\":\"Quick R\"") != std::string::npos);
    CHECK(r.body.find("\"car\":\"Benz C200\"") == std::string::npos);
    CHECK(r.body.find("\"id\":1") != std::string::npos);
    CHECK(r.body.find("ali") == std::string::npos); // no customer names on this endpoint
    CHECK(rest::routeGet(readOnly, "/pickups", "days=30").body.find("\"count\":3") !=
          std::string::npos);

    // Strict query numbers: std::stoi used to read "1e3" as 1.
    CHECK_EQ(rest::routeGet(readOnly, "/audit", "limit=1e3").status, 400);
    CHECK_EQ(rest::routeGet(readOnly, "/pickups", "days=7abc").status, 400);
    CHECK_EQ(rest::routeGet(readOnly, "/monthly", "year=2026x&month=11").status, 400);
    CHECK_EQ(rest::routeGet(readOnly, "/monthly", "year=2026&month=11").status, 200);
    CHECK_EQ(rest::routeGet(readOnly, "/audit", "limit=5").status, 200);

    // Headers: no caching of business data, no MIME sniffing, Allow on 405.
    rest::Response notAllowed;
    notAllowed.status = 405;
    const std::string wire = rest::httpResponse(notAllowed);
    CHECK(wire.find("Allow: GET") != std::string::npos);
    CHECK(wire.find("Cache-Control: no-store") != std::string::npos);
    CHECK(wire.find("X-Content-Type-Options: nosniff") != std::string::npos);
    rest::Response failed;
    failed.status = 500;
    CHECK(rest::httpResponse(failed).find("500 Internal Server Error") != std::string::npos);

    // DNS-rebinding guard for open loopback mode.
    CHECK(rest::hostAllowed(""));
    CHECK(rest::hostAllowed("127.0.0.1:8080"));
    CHECK(rest::hostAllowed("localhost"));
    CHECK(rest::hostAllowed("LOCALHOST:9000"));
    CHECK(rest::hostAllowed("[::1]:8080"));
    CHECK(rest::hostAllowed("127.8.9.10"));
    CHECK(!rest::hostAllowed("evil.example.com"));
    CHECK(!rest::hostAllowed("evil.example.com:8080"));
    CHECK(!rest::hostAllowed("127.0.0.1.evil.com"));
    CHECK(!rest::hostAllowed("localhost.evil.com:8080"));
    CHECK(!rest::hostAllowed("10.0.0.5:8080"));
    CHECK(!rest::hostAllowed("[::1"));

    unsigned long address = 0;
    CHECK(rest::parseIpv4("127.0.0.1", address) && rest::isLoopback(address));
    CHECK(rest::parseIpv4("0.0.0.0", address) && !rest::isLoopback(address));

    // Log sanitising: a decoded %0a or %1b cannot reach the console raw.
    CHECK_EQ(rest::sanitizeForLog("/cars/x\n[REST] GET /admin -> 200"),
             std::string("/cars/x?[REST] GET /admin -> 200"));
    CHECK_EQ(rest::sanitizeForLog("\x1b[2J"), std::string("?[2J"));
    CHECK(rest::sanitizeForLog(std::string(1000, 'a')).size() <= 203);
}

/* ============================================================
 *  v3.15.0 features
 * ============================================================ */
void testAvlErase()
{
    // Randomised insert/erase against std::map, invariants after every
    // step; owned values must be freed exactly once (ASan watches).
    AVLTree<int, int *> tree(/*ownsValues=*/true);
    std::map<int, int> model;
    unsigned seed = 12345u;
    auto next = [&seed]()
    {
        seed = seed * 1103515245u + 12345u;
        return static_cast<int>((seed >> 16) % 500u);
    };
    bool invariantsHeld = true;
    for (int step = 0; step < 4000; ++step)
    {
        const int key = next();
        if (step % 3 == 2)
        {
            const bool expected = model.erase(key) == 1;
            if (tree.erase(key) != expected)
                invariantsHeld = false;
        }
        else if (!model.count(key))
        {
            model[key] = key * 2;
            tree.insert(key, new int(key * 2));
        }
        if (step % 50 == 0 && !tree.checkInvariants())
            invariantsHeld = false;
    }
    CHECK(invariantsHeld);
    CHECK(tree.checkInvariants());
    CHECK_EQ(tree.size(), model.size());
    std::vector<int> keys;
    tree.inOrderForEach(
        [&](const int &k, int *const &v)
        {
            keys.push_back(k);
            if (*v != k * 2)
                keys.push_back(-1);
        });
    std::vector<int> expectedKeys;
    for (const auto &kv : model)
        expectedKeys.push_back(kv.first);
    CHECK(keys == expectedKeys);
    CHECK((tree.height() <= AVLTree<int, int>::maxHeightBound(tree.size()) + 1));
    CHECK(!tree.erase(-5));
    // Drain completely: the tree must end empty and balanced.
    for (const int k : expectedKeys)
        tree.erase(k);
    CHECK(tree.empty() && tree.checkInvariants() && tree.height() == 0);
}

void testCancelBooking()
{
    std::string err;
    const int today = Date::todaySerial();
    RentalManager m;
    m.seedDemoData();
    CHECK(m.registerCustomer("neda", "pass-neda1"));
    CHECK(m.login("ali", "customer123"));
    CHECK(m.makeReservation("Pride 131", today + 1, today + 3, err));
    const int id = m.myReservations().front()->id();
    m.logout();
    CHECK(m.login("neda", "pass-neda1"));
    CHECK(!m.cancelReservation(id, err)); // not hers
    CHECK(m.joinWaitlist("Pride 131", today + 2, today + 4, err));
    m.logout();

    CHECK(m.login("ali", "customer123"));
    CHECK(!m.cancelReservation(9999, err));
    CHECK(m.cancelReservation(id, err));
    CHECK_EQ(m.auditLog().all().back().action, std::string("waitlist.promoted")); // freed window
    CHECK(m.myReservations().empty());
    const Car *pride = m.searchCar("Pride 131");
    CHECK(pride->currentReservation() != nullptr &&
          pride->currentReservation()->customer()->username() == "neda");
    CHECK(!m.cancelReservation(id, err)); // already gone

    // The booking that is out with the customer cannot be cancelled.
    CHECK(m.makeReservation("Quick R", today, today + 1, err));
    const int outId = m.myReservations().front()->id();
    m.logout();
    CHECK(m.login("sara", "staff123"));
    CHECK(m.deliverCar("Quick R", err));
    m.logout();
    CHECK(m.login("ali", "customer123"));
    CHECK(!m.cancelReservation(outId, err));
    CHECK(m.searchCar("Quick R")->status() == CarStatus::Rented);

    // Cancelling the last booking frees the car (no stale RESERVED).
    CHECK(m.makeReservation("Dena Plus", today + 5, today + 6, err));
    CHECK(m.searchCar("Dena Plus")->status() == CarStatus::Reserved);
    CHECK(m.cancelReservation(m.myReservations().back()->id(), err));
    CHECK(m.searchCar("Dena Plus")->status() == CarStatus::Available);

    // Same fix for whole series (status used to stay RESERVED).
    int seriesId = 0;
    CHECK(m.makeRecurringReservation("Samand LX", today + 1, today + 1, RecurrencePlan::Weekly, 2,
                                     seriesId, err));
    CHECK(m.cancelRecurringSeries(seriesId, err) == 2);
    CHECK(m.searchCar("Samand LX")->status() == CarStatus::Available);
    m.logout();
}

void testPasswordLifecycle()
{
    std::string err;
    RentalManager m;
    m.seedDemoData();

    // ---- change my own password ----
    CHECK(!m.changePassword("x", "newpass123", err)); // not logged in
    CHECK(m.login("ali", "customer123"));
    CHECK(!m.changePassword("customer123", "short", err));       // policy
    CHECK(!m.changePassword("customer123", "customer123", err)); // unchanged
    CHECK(m.changePassword("customer123", "brand-new-pw", err));
    CHECK_EQ(m.auditLog().all().back().action, std::string("password.changed"));
    m.logout();
    CHECK(!m.login("ali", "customer123"));
    CHECK(m.login("ali", "brand-new-pw"));
    // Wrong current passwords count toward the 3-strike lock.
    CHECK(!m.changePassword("nope-1", "another-pw1", err));
    CHECK(!m.changePassword("nope-2", "another-pw1", err));
    CHECK(m.isLoggedIn());
    CHECK(!m.changePassword("nope-3", "another-pw1", err));
    CHECK(!m.isLoggedIn()); // locked AND logged out
    CHECK(m.isUserBlocked("ali"));
    CHECK(err.find("locked") != std::string::npos);

    // ---- manager resets a locked account ----
    CHECK(m.login("sara", "staff123"));
    CHECK(!m.resetUserPassword("ali", "reset-pass-1", err)); // staff: denied
    m.logout();
    CHECK(m.login("admin", "manager123"));
    CHECK(!m.resetUserPassword("admin", "reset-pass-1", err)); // own account
    CHECK(!m.resetUserPassword("ghost", "reset-pass-1", err));
    CHECK(!m.resetUserPassword("ali", "short", err));
    CHECK(m.resetUserPassword("ali", "reset-pass-1", err));
    CHECK(m.auditLog().all().back().detail.find("unlocked") != std::string::npos);
    CHECK(!m.isUserBlocked("ali"));

    // ---- the user directory ----
    const std::vector<UserSummary> rows = m.userDirectory();
    CHECK_EQ(rows.size(), std::size_t(3));
    if (rows.size() == 3)
    {
        CHECK(rows[0].role == "Manager" && rows[0].username == "admin");
        CHECK(rows[1].role == "Staff" && rows[2].role == "Customer");
        CHECK(rows[2].tier == LoyaltyTier::Silver); // ali: 340 lifetime points
    }
    m.logout();
    CHECK(m.login("ali", "reset-pass-1"));
    CHECK(m.userDirectory().empty());                      // customers see nothing
    CHECK(!m.recoverAccount("admin", "recovered-1", err)); // a session is active
    m.logout();

    // ---- offline recovery: the last manager locked out ----
    CHECK(!m.login("admin", "wrong-1"));
    CHECK(!m.login("admin", "wrong-2"));
    CHECK(!m.login("admin", "wrong-3"));
    CHECK(m.isUserBlocked("admin"));
    CHECK(!m.recoverAccount("ghost", "recovered-1", err));
    CHECK(!m.recoverAccount("admin", "short", err));
    CHECK(m.recoverAccount("admin", "recovered-1", err));
    CHECK_EQ(m.auditLog().all().back().action, std::string("password.recovered"));
    CHECK(m.login("admin", "recovered-1"));
    m.logout();
}

void testFleetLifecycle()
{
    std::string err;
    const int today = Date::todaySerial();
    const std::string dir = scratchDir("crs_fleet_lifecycle");
    removeTree(dir);
    RentalManager m;
    m.seedDemoData();
    CHECK(m.registerCustomer("neda", "pass-neda1"));

    // ---- re-pricing: returns are invoiced at the new rate ----
    CHECK(m.login("ali", "customer123"));
    CHECK(m.makeReservation("Pride 131", today, today + 1, err)); // 2 days
    m.logout();
    CHECK(m.login("sara", "staff123"));
    CHECK(!m.updateCarPrice("Pride 131", 40.0, err)); // staff: denied
    m.logout();
    CHECK(m.login("admin", "manager123"));
    CHECK(!m.updateCarPrice("Pride 131", -1.0, err));
    CHECK(!m.updateCarPrice("Ghost", 40.0, err));
    CHECK(m.updateCarPrice("Pride 131", 40.0, err));
    CHECK_EQ(m.auditLog().all().back().action, std::string("car.repriced"));
    CHECK(m.deliverCar("Pride 131", err));
    CHECK(m.returnCar("Pride 131", today + 1, err));
    const InvoiceSummary &inv = m.lastInvoice();
    CHECK_EQ(inv.carName, std::string("Pride 131"));
    CHECK_EQ(inv.customer, std::string("ali"));
    CHECK(approx(inv.dailyRate, 40.0));
    CHECK(approx(inv.quote.base, 80.0));                 // 2 days x 40
    CHECK(approx(inv.quote.total, 80.0 * (1.0 - 0.03))); // Silver 3%
    CHECK_EQ(inv.lateDays, 0);
    CHECK(inv.pointsEarned > 0);

    // ---- retiring: refused while busy, wishes withdrawn ----
    std::size_t ghostWishes = 0;
    CHECK(!m.retireCar("Ghost", err, ghostWishes));
    m.logout();
    CHECK(m.login("ali", "customer123"));
    CHECK(m.makeReservation("Benz C200", today + 1, today + 2, err));
    m.logout();
    CHECK(m.login("neda", "pass-neda1"));
    CHECK(m.joinWaitlist("Benz C200", today + 1, today + 1, err));
    CHECK(m.joinWaitlist("Benz C200", today + 2, today + 2, err)); // a second wish
    m.logout();
    CHECK(m.login("admin", "manager123"));
    std::size_t withdrawn = 0;
    CHECK(!m.retireCar("Benz C200", err, withdrawn)); // a queued booking
    CHECK(err.find("queued booking") != std::string::npos);
    m.logout();
    CHECK(m.login("ali", "customer123"));
    CHECK(m.cancelReservation(m.myReservations().front()->id(), err));
    m.logout();
    CHECK(m.login("admin", "manager123"));
    // The cancellation promoted neda's first wish into a booking.
    CHECK(!m.retireCar("Benz C200", err, withdrawn));
    // Free the car completely, then retire: her remaining wish is withdrawn.
    Car *benz = m.searchCar("Benz C200");
    CHECK(benz->reservationCount() == 1);
    CHECK(m.deliverCar("Benz C200", err));
    CHECK(!m.retireCar("Benz C200", err, withdrawn)); // out with a customer
    CHECK(m.returnCar("Benz C200", today + 1, err));
    CHECK(benz->waitlistCount() == 0 || benz->reservationCount() <= 1);
    while (benz->reservationCount() > 0)
    {
        CHECK(m.deliverCar("Benz C200", err));
        CHECK(m.returnCar("Benz C200", benz->currentReservation()->endDate(), err));
    }
    const std::size_t fleetBefore = m.fleetSize();
    const std::size_t historyBefore = m.history().size();
    // Re-file two wishes for the same customer (the use-after-free case).
    m.logout();
    CHECK(m.login("neda", "pass-neda1"));
    CHECK(m.makeReservation("Benz C200", today + 30, today + 31, err));
    CHECK(m.joinWaitlist("Benz C200", today + 30, today + 30, err));
    CHECK(m.joinWaitlist("Benz C200", today + 31, today + 31, err));
    CHECK(m.cancelReservation(m.myReservations().back()->id(), err)); // promotes one wish
    m.logout();
    CHECK(m.login("admin", "manager123"));
    while (benz->reservationCount() > 0)
    {
        CHECK(m.deliverCar("Benz C200", err));
        CHECK(m.returnCar("Benz C200", benz->currentReservation()->endDate(), err));
    }
    CHECK(m.retireCar("Benz C200", err, withdrawn));
    CHECK(m.searchCar("Benz C200") == nullptr);
    CHECK_EQ(m.fleetSize(), fleetBefore - 1);
    CHECK(m.history().size() >= historyBefore); // completed rentals stay
    CHECK_EQ(m.auditLog().all().back().action, std::string("car.retired"));
    bool listed = false;
    m.forEachCar([&](Car *c) { listed = listed || c->name() == "Benz C200"; });
    CHECK(!listed);

    // ---- regression: one customer holding TWO wishes for a retired car.
    // The first draft of retireCar freed both entries on the first pass
    // and then read the second through a dangling pointer. A car under
    // maintenance takes wishes but never promotes them, so both remain.
    {
        RentalManager r;
        r.seedDemoData();
        CHECK(r.registerCustomer("neda", "pass-neda1"));
        CHECK(r.sendToMaintenance("Tucson 2023"));
        CHECK(r.login("neda", "pass-neda1"));
        CHECK(r.joinWaitlist("Tucson 2023", today + 1, today + 1, err));
        CHECK(r.joinWaitlist("Tucson 2023", today + 3, today + 3, err));
        r.logout();
        CHECK(r.login("ali", "customer123"));
        CHECK(r.joinWaitlist("Tucson 2023", today + 2, today + 2, err));
        r.logout();
        std::size_t count = 0;
        CHECK(r.retireCar("Tucson 2023", err, count)); // programmatic lane
        CHECK_EQ(count, std::size_t(3));
        CHECK(r.searchCar("Tucson 2023") == nullptr);
    }

    // ---- the retirement survives a restart ----
    CHECK(m.saveData(dir));
    RentalManager reloaded;
    CHECK(reloaded.loadData(dir));
    CHECK(reloaded.lastLoadReport().clean());
    CHECK(reloaded.searchCar("Benz C200") == nullptr);
    CHECK(approx(reloaded.searchCar("Pride 131")->pricePerDay(), 40.0));
    m.logout();
    removeTree(dir);

    // ---- the CLI flag for offline recovery ----
    const char *argv[] = {"car_rental", "--reset-password", "admin"};
    const cli::Options opts = cli::parse(3, const_cast<char **>(argv));
    CHECK(opts.error.empty() && opts.resetPasswordUser == "admin");
    const char *argv2[] = {"car_rental", "--reset-password=sara"};
    CHECK(cli::parse(2, const_cast<char **>(argv2)).resetPasswordUser == "sara");
    const char *argv3[] = {"car_rental", "--reset-password"};
    CHECK(!cli::parse(2, const_cast<char **>(argv3)).error.empty());
}

/* ============================================================
 *  CLI: the REST and recovery flags (previously untested)
 * ============================================================ */
void testCliServerFlags()
{
    auto parse = [](std::vector<std::string> args)
    {
        std::vector<char *> argv;
        static std::vector<std::string> keep; // argv must outlive parse()
        keep = std::move(args);
        keep.insert(keep.begin(), "car_rental");
        for (std::string &a : keep)
            argv.push_back(&a[0]);
        return cli::parse(static_cast<int>(argv.size()), argv.data());
    };

    // --serve: default port, explicit port in both forms, range checks.
    CHECK_EQ(parse({"--serve"}).servePort, 8080);
    CHECK_EQ(parse({"--serve", "9000"}).servePort, 9000);
    CHECK_EQ(parse({"--serve=9001"}).servePort, 9001);
    CHECK(!parse({"--serve=0"}).error.empty());
    CHECK(!parse({"--serve=70000"}).error.empty());
    CHECK(!parse({"--serve=abc"}).error.empty());
    {
        // A following non-numeric argument is not swallowed as the port.
        const cli::Options o = parse({"--serve", "--no-color"});
        CHECK(o.servePort == 8080 && o.noColor && o.error.empty());
    }

    // --bind: numeric IPv4 only, default loopback.
    CHECK_EQ(parse({}).bindAddress, std::string("127.0.0.1"));
    CHECK_EQ(parse({"--bind", "0.0.0.0"}).bindAddress, std::string("0.0.0.0"));
    CHECK_EQ(parse({"--bind=10.1.2.3"}).bindAddress, std::string("10.1.2.3"));
    CHECK(!parse({"--bind"}).error.empty());
    CHECK(!parse({"--bind", "localhost"}).error.empty()); // not numeric: refused
    CHECK(!parse({"--bind="}).error.empty());

    // --token: 1..512 bytes, both forms.
    CHECK_EQ(parse({"--token", "s3cret"}).apiToken, std::string("s3cret"));
    CHECK_EQ(parse({"--token=abc"}).apiToken, std::string("abc"));
    CHECK(!parse({"--token"}).error.empty());
    CHECK(!parse({"--token="}).error.empty());
    CHECK(!parse({"--token=" + std::string(513, 'x')}).error.empty());
    CHECK(parse({"--token=" + std::string(512, 'x')}).error.empty());

    // --reset-password never takes another flag as the username.
    CHECK(!parse({"--reset-password", "--serve"}).error.empty());
    {
        const cli::Options o = parse({"--serve=8123", "--bind=0.0.0.0", "--token=t0k3n"});
        CHECK(o.servePort == 8123 && o.bindAddress == "0.0.0.0" && o.apiToken == "t0k3n");
        CHECK(o.error.empty());
    }
}

} // namespace

void runHardeningSuites()
{
    runSuite("v3.15 CSV codec", testCsvCodec);
    runSuite("v3.15 validation rules", testValidationRules);
    runSuite("v3.15 atomic file writes", testAtomicFileWrites);
    runSuite("v3.15 persistence hardening", testPersistenceHardening);
    runSuite("v3.15 authentication hardening", testAuthenticationHardening);
    runSuite("v3.15 access control at the facade", testFacadeAccessControl);
    runSuite("v3.15 booking rule fixes", testBookingRuleFixes);
    runSuite("v3.15 REST hardening", testRestHardening);
    runSuite("v3.15 AVL erase", testAvlErase);
    runSuite("v3.15 cancel a booking", testCancelBooking);
    runSuite("v3.15 password lifecycle & user directory", testPasswordLifecycle);
    runSuite("v3.15 fleet lifecycle & invoices", testFleetLifecycle);
    runSuite("v3.15 CLI server & recovery flags", testCliServerFlags);
}
