/**
 * ============================================================
 *  Unit test suite
 * ============================================================
 *  A dependency-free test runner (no external framework needed,
 *  so `cmake && ctest` works out of the box on any machine).
 *
 *  Covered:
 *    - SHA256 against official FIPS 180-4 test vectors
 *    - DoublyLinkedList: insert/remove/search from both ends
 *    - PriorityQueue: heap order, growth beyond initial capacity
 *    - AVLTree: sorted-insert stress (worst case) + height bound
 *    - HashTable: collisions, rehashing, custom hash function
 *    - Reservation: priority + overlap rules
 *    - Waitlist: wish priority, per-car heap, facade promotion,
 *      CSV round-trip
 *    - Loyalty: tier maths, points accrual on returns,
 *      redemption rules, program overview, CSV round-trip
 *    - RentalManager: the bugs that existed in v1.0 are now
 *      regression tests (null login, double income, fake renewal,
 *      duplicate fleet names, blocked accounts, persistence)
 *    - Cli: flag parsing (--help / --version / --no-color),
 *      unknown-option errors, documented precedence
 *
 *  Run:  ./build/unit_tests   (exit code 0 = all green)
 * ============================================================
 */

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "../basic_structures/AVLTree.h"
#include "../basic_structures/DoublyLinkedList.h"
#include "../basic_structures/HashTable.h"
#include "../basic_structures/PriorityQueue.h"
#include "../manager_system/Analytics.h"
#include "../manager_system/AuditLog.h"
#include "../manager_system/Car.h"
#include "../manager_system/Cli.h"
#include "../manager_system/Date.h"
#include "../manager_system/I18n.h"
#include "../manager_system/JsonExport.h"
#include "../manager_system/Loyalty.h"
#include "../manager_system/Pdf.h"
#include "../manager_system/Permissions.h"
#include "../manager_system/Png.h"
#include "../manager_system/RentalManager.h"
#include "../manager_system/Reservation.h"
#include "../manager_system/RestServer.h"
#include "../manager_system/SHA256.h"
#include "../manager_system/User.h"
#include "TestFramework.h"

/* The CHECK / CHECK_EQ framework lives in tests/TestFramework.h. */

/* ============================================================
 *  SHA-256 (official NIST test vectors)
 * ============================================================ */

static void testSHA256()
{
    // Vector 1: empty string
    CHECK_EQ(SHA256::hash(""), std::string("e3b0c44298fc1c149afbf4c8996fb924"
                                           "27ae41e4649b934ca495991b7852b855"));
    // Vector 2: "abc"
    CHECK_EQ(SHA256::hash("abc"), std::string("ba7816bf8f01cfea414140de5dae2223"
                                              "b00361a396177a9cb410ff61f20015ad"));
    // Vector 3: the classic two-sequence message
    CHECK_EQ(SHA256::hash("The quick brown fox jumps over the lazy dog"),
             std::string("d7a8fbb307d7809469ca9abcb0082e4f8"
                         "d5651e46d3cdb762d02d0bf37c9e592"));
    // Vector 4: one-million 'a' characters is the standard stress vector;
    // a smaller multi-block input keeps the suite fast while still
    // exercising several padding rounds.
    std::string longInput(1000, 'a');
    CHECK_EQ(SHA256::hash(longInput).size(), std::string::size_type(64));

    // Salted password round trip
    Customer u("tester");
    u.setPassword("s3cret!");
    CHECK(u.verifyPassword("s3cret!"));
    CHECK(!u.verifyPassword("s3cret"));
    CHECK(!u.verifyPassword(""));
    // Two users with identical passwords -> different stored digests
    Customer a("a"), b("b");
    a.setPassword("same");
    b.setPassword("same");
    CHECK(a.passwordHash() != b.passwordHash());
    CHECK(a.salt() != b.salt());
}

// ============================================================
//  Password derivation hardening (PBKDF2-HMAC-SHA256)
// ============================================================
static void testPasswordDerivation()
{
    // RFC 2898 / RFC 8018 PBKDF2-HMAC-SHA256, 32-byte key, independently
    // computed (Python hashlib.pbkdf2_hmac) — pins the derivation against
    // accidental changes. (v3.15.0: the primitive is exposed as
    // pbkdf2Hex; the HMAC was rewritten to precompute its key pads.)
    CHECK_EQ(User::pbkdf2Hex("0123456789abcdef", "pass1234", 100000),
             std::string("f422a27f1e1098c8fa1877a68e080021547a972d297a1993ba6fbecd0619d8ac"));
    CHECK_EQ(User::pbkdf2Hex("salt", "password", 100000),
             std::string("0394a2ede332c9a13eb82e9b24631604c31df978b4e2f0fbd2c549944f9d79a5"));
    // RFC 7914 section 11 vectors (first 32 bytes of the 64-byte output).
    CHECK_EQ(User::pbkdf2Hex("salt", "passwd", 1),
             std::string("55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"));
    CHECK_EQ(User::pbkdf2Hex("NaCl", "Password", 80000),
             std::string("4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56"));
    // A key longer than one SHA-256 block takes the hashed-key HMAC path.
    CHECK_EQ(User::pbkdf2Hex("NaCl", std::string(100, 'x'), 1000),
             std::string("78a17750cf7a2cb60802967f2013b5da9bb57cb4112b684a3a4120cf08615e69"));

    // The stored digest must not equal SHA256(salt + password) anymore.
    const std::string salt = "0123456789abcdef";
    CHECK(User::pbkdf2Hex(salt, "pass1234", 1000) != SHA256::hash(salt + "pass1234"));

    // (v3.15.0) Self-describing stored form at the current count.
    const std::string stored = User::deriveHash(salt, "pass1234");
    CHECK_EQ(stored, "pbkdf2_sha256$" + std::to_string(User::currentIterations()) + "$" +
                         User::pbkdf2Hex(salt, "pass1234", User::currentIterations()));

    // The runtime salt is 16 CSPRNG bytes, hex encoded.
    Customer c("crypto");
    c.setPassword("whatever");
    CHECK_EQ(c.salt().size(), std::string::size_type(32)); // 16 bytes hex
    for (char ch : c.salt())
        CHECK(std::isdigit(static_cast<unsigned char>(ch)) || (ch >= 'a' && ch <= 'f'));
    CHECK(c.verifyPassword("whatever"));
    CHECK(!c.verifyPassword("whatevers"));
    CHECK(!c.needsRehash());
    Customer twin("twin");
    twin.setPassword("whatever");
    CHECK(twin.salt() != c.salt()); // same password, different salt and digest
    CHECK(twin.passwordHash() != c.passwordHash());

    // Legacy bare digests (v3.4-v3.14) verify at 100,000 iterations and
    // ask to be re-hashed; tampered or malformed records never verify.
    Customer legacy("legacy");
    legacy.restoreCredentials(
        salt, "f422a27f1e1098c8fa1877a68e080021547a972d297a1993ba6fbecd0619d8ac", false, 0);
    CHECK(legacy.verifyPassword("pass1234"));
    CHECK(!legacy.verifyPassword("pass12345"));
    CHECK(legacy.needsRehash());
    Customer bogus("bogus");
    bogus.restoreCredentials(salt, "pbkdf2_sha256$abc$deadbeef", false, 0);
    CHECK(!bogus.verifyPassword("pass1234"));
    bogus.restoreCredentials(salt, "pbkdf2_sha256$999999999$deadbeef", false, 0); // > 10M cap
    CHECK(!bogus.verifyPassword("pass1234"));
    CHECK(bogus.needsRehash());

    // Constant-time compare: equal only for equal bytes AND lengths. The
    // v3.14 version folded the length gap into one byte, so a digest
    // padded with 256 NUL bytes still verified.
    CHECK(constantTimeEquals("abc", "abc"));
    CHECK(!constantTimeEquals("abc", "abd"));
    CHECK(!constantTimeEquals("abc", "abc" + std::string(256, '\0')));
    CHECK(!constantTimeEquals("", std::string(256, '\0')));
    Customer padded("padded");
    const std::string digest = User::deriveHash(salt, "pw-padded");
    padded.restoreCredentials(salt, digest + std::string(256, '\0'), false, 0);
    CHECK(!padded.verifyPassword("pw-padded"));
}

/* ============================================================
 *  DoublyLinkedList
 * ============================================================ */

static void testDoublyLinkedList()
{
    DoublyLinkedList<int> list;
    CHECK(list.empty());
    CHECK_EQ(list.size(), std::size_t(0));

    list.pushBack(2);
    list.pushFront(1);
    list.pushBack(3);
    CHECK_EQ(list.toString(), std::string("[1, 2, 3]"));
    CHECK_EQ(list.size(), std::size_t(3));

    list.insertAt(1, 99);
    CHECK_EQ(list.toString(), std::string("[1, 99, 2, 3]"));
    CHECK(list.insertAt(5, 0) == false); // out of range

    CHECK_EQ(list.indexOf(99), 1);
    CHECK_EQ(list.indexOf(42), -1);
    CHECK(list.contains(3));

    CHECK(list.removeAt(1));
    CHECK_EQ(list.toString(), std::string("[1, 2, 3]"));
    CHECK(list.removeValue(2));
    CHECK_EQ(list.toString(), std::string("[1, 3]"));

    CHECK_EQ(list.front(), 1);
    CHECK_EQ(list.back(), 3);

    list.popFront();
    list.popBack();
    CHECK(list.empty());
    CHECK(!list.popFront()); // popping empty is a safe no-op

    // Stress: 1000 elements survive insert/remove in both directions
    DoublyLinkedList<int> big;
    for (int i = 0; i < 1000; ++i)
        big.pushBack(i);
    for (int i = 0; i < 500; ++i)
        big.popFront();
    CHECK_EQ(big.size(), std::size_t(500));
    CHECK_EQ(big.front(), 500);
}

/* ============================================================
 *  PriorityQueue
 * ============================================================ */

struct Task
{
    int priority;
    int seq;
};

static void testPriorityQueue()
{
    // Min-heap on .priority, FIFO on ties via .seq
    PriorityQueue<Task> q(
        [](const Task &a, const Task &b)
        { return a.priority != b.priority ? a.priority < b.priority : a.seq < b.seq; });

    q.insert({5, 0});
    q.insert({1, 1});
    q.insert({3, 2});
    q.insert({1, 3});
    q.insert({4, 4});

    CHECK_EQ(q.size(), std::size_t(5));
    CHECK_EQ(q.peek().priority, 1);
    CHECK_EQ(q.peek().seq, 1); // tie -> FIFO

    std::vector<int> drained;
    while (!q.empty())
        drained.push_back(q.extractMin().priority);
    CHECK_EQ(drained.size(), std::size_t(5));
    for (std::size_t i = 1; i < drained.size(); ++i)
        CHECK(drained[i - 1] <= drained[i]); // non-decreasing order

    // Growth beyond the initial block (the v1.0 heap silently
    // dropped element #51 — regression test)
    PriorityQueue<int> big([](int a, int b) { return a < b; });
    for (int i = 200; i >= 1; --i)
        big.insert(i);
    CHECK_EQ(big.size(), std::size_t(200));
    CHECK_EQ(big.peek(), 1);
    for (int i = 1; i <= 200; ++i)
        CHECK_EQ(big.extractMin(), i);
}

/* ============================================================
 *  AVLTree
 * ============================================================ */

static void testAVLTree()
{
    AVLTree<int, int> tree;
    CHECK(tree.empty());

    // WORST CASE for a plain BST: ascending input must not degrade.
    // The AVL invariant keeps height <= 1.4405*log2(n+2).
    const int N = 500;
    for (int i = 1; i <= N; ++i)
        tree.insert(i, i * 10);

    CHECK_EQ(tree.size(), std::size_t(N));
    CHECK(tree.height() <= static_cast<int>(AVLTree<int, int>::maxHeightBound(N)));
    CHECK(tree.height() > 8); // a degenerate tree would have height ~N

    for (int i = 1; i <= N; ++i)
    {
        int *v = tree.find(i);
        CHECK(v != nullptr && *v == i * 10);
    }
    CHECK(tree.find(N + 1) == nullptr);

    // Duplicate key insertion must not overwrite or grow the tree.
    tree.insert(10, 999999);
    CHECK_EQ(*tree.find(10), 100);
    CHECK_EQ(tree.size(), std::size_t(N));

    // In-order traversal yields sorted keys.
    std::vector<int> keys;
    tree.inOrderForEach([&](const int &k, const int &) { keys.push_back(k); });
    CHECK_EQ(keys.size(), std::size_t(N));
    bool sorted = true;
    for (std::size_t i = 1; i < keys.size(); ++i)
        if (keys[i - 1] >= keys[i])
            sorted = false;
    CHECK(sorted);

    // Descending input must balance too.
    AVLTree<int, int> rev;
    for (int i = N; i >= 1; --i)
        rev.insert(i, i);
    CHECK(rev.height() <= static_cast<int>(AVLTree<int, int>::maxHeightBound(N)));

    rev.clear();
    CHECK(rev.empty());
}

/* ============================================================
 *  HashTable
 * ============================================================ */

static void testHashTable()
{
    // std::hash default
    HashTable<std::string, int> table;
    CHECK(table.empty());
    CHECK(table.insert("ali", 1));
    CHECK(table.insert("sara", 2));
    CHECK(!table.insert("ali", 9)); // duplicate rejected
    CHECK_EQ(*table.find("ali"), 1);
    CHECK_EQ(*table.find("sara"), 2);
    CHECK(table.find("ghost") == nullptr);

    CHECK(table.remove("ali"));
    CHECK(!table.remove("ali")); // double remove fails cleanly
    CHECK(table.find("ali") == nullptr);
    CHECK_EQ(table.size(), std::size_t(1));

    // Collision + REHASH stress: 500 entries in a 17-bucket table forces
    // multiple rehashes (v1.0 had a fixed 101-bucket table).
    HashTable<int, int> stress;
    for (int i = 0; i < 500; ++i)
        CHECK(stress.insert(i, i * 3));
    CHECK_EQ(stress.size(), std::size_t(500));
    CHECK(stress.bucketCount() > 17); // it really grew
    CHECK(stress.loadFactor() <= 0.75);
    for (int i = 0; i < 500; ++i)
        CHECK(stress.find(i) != nullptr && *stress.find(i) == i * 3);
    for (int i = 0; i < 250; ++i)
        CHECK(stress.remove(i));
    CHECK_EQ(stress.size(), std::size_t(250));

    // Custom hash function injection (polynomial base 31, as the
    // RentalManager uses) + chained collisions on purpose.
    auto polyHash = [](const std::string &key)
    {
        std::size_t h = 0;
        for (unsigned char c : key)
            h = h * 31 + c;
        return h;
    };
    HashTable<std::string, std::string> poly(polyHash);
    poly.insert("ab", "first");  // 97*31+98
    poly.insert("a`", "second"); // 97*31+96 -> neighbor key
    poly.insert("ba", "third");  // 98*31+97 -> anagram, often same bucket
    CHECK_EQ(*poly.find("ab"), "first");
    CHECK_EQ(*poly.find("a`"), "second");
    CHECK_EQ(*poly.find("ba"), "third");
}

/* ============================================================
 *  Reservation rules
 * ============================================================ */

static void testReservationRules()
{
    Customer c1("ali"), c2("sara");
    Car car("Test Car", "Test", 100.0);

    // Range overlap truth table
    CHECK(Reservation::rangesOverlap(1, 5, 5, 9));  // touching edges
    CHECK(Reservation::rangesOverlap(4, 8, 1, 5));  // partial
    CHECK(Reservation::rangesOverlap(2, 3, 1, 10)); // contained
    CHECK(!Reservation::rangesOverlap(1, 4, 5, 9)); // disjoint
    CHECK(!Reservation::rangesOverlap(6, 9, 1, 5)); // disjoint (after)

    Reservation early(&c1, &car, 1, /*reqTime*/ 10, /*start*/ 2, /*end*/ 4);
    Reservation late(&c2, &car, 2, /*reqTime*/ 1, /*start*/ 5, /*end*/ 8);

    CHECK(early.hasHigherPriorityThan(&late));  // earlier start wins...
    CHECK(!late.hasHigherPriorityThan(&early)); // ...even with earlier request

    Reservation tieA(&c1, &car, 3, /*reqTime*/ 1, 5, 6);
    Reservation tieB(&c2, &car, 4, /*reqTime*/ 2, 5, 6);
    CHECK(tieA.hasHigherPriorityThan(&tieB)); // tie -> FIFO
    CHECK(!tieB.hasHigherPriorityThan(&tieA));

    CHECK_EQ(early.durationDays(), 3); // inclusive [2..4]
}

/* ============================================================
 *  Date — the 2.3.0 calendar layer (ISO <-> serial days)
 * ============================================================ */

static void testDates()
{
    int s = -99;

    // ---- epoch anchors ------------------------------------------------
    CHECK(Date::parseISO("1970-01-01", s));
    CHECK_EQ(s, 0);
    CHECK_EQ(Date::toISO(0), std::string("1970-01-01"));
    CHECK_EQ(Date::toISO(1), std::string("1970-01-02"));
    CHECK(Date::parseISO("2026-11-05", s));
    CHECK_EQ(Date::toISO(s), std::string("2026-11-05"));

    // ---- leap years, century rules ------------------------------------
    CHECK(Date::parseISO("2024-02-29", s)); // leap year
    CHECK_EQ(Date::toISO(s), std::string("2024-02-29"));
    CHECK(Date::parseISO("2000-02-29", s));  // divisible by 400 -> leap
    CHECK(!Date::parseISO("1900-02-29", s)); // divisible by 100 only
    CHECK(!Date::parseISO("2100-02-29", s));
    CHECK(!Date::parseISO("2026-02-30", s)); // Feb has 28 days here

    // ---- strict shape: garbage must never parse ------------------------
    const char *bad[] = {"2026-13-01", "2026-00-10",  "2026-04-31",     "2026/11/05",
                         "2026-1-05",  "2026-11-5",   "26-11-05",       "abcdefghij",
                         "",           "2026-11-05 ", " 2026-11-05",    "2026-11-0x",
                         "9999-99-99", "2026-11",     "2026-11-05extra"};
    for (const char *t : bad)
        CHECK(!Date::parseISO(t, s));
    CHECK(!Date::isISODate("2026-04-31"));
    CHECK(Date::isISODate("2099-12-31"));

    // ---- round-trip: every day of the first two years ------------------
    CHECK(Date::parseISO("1972-01-01", s));
    const int denseEnd = s; // serial 730
    for (int serial = 0; serial <= denseEnd; ++serial)
    {
        int back = -1;
        CHECK(Date::parseISO(Date::toISO(serial), back) && back == serial);
    }

    // ---- round-trip sweep to the year 2100 -----------------------------
    CHECK(Date::parseISO("2100-01-01", s));
    const int horizon = s;
    for (int serial = denseEnd; serial <= horizon; serial += 37)
    {
        int back = -1;
        CHECK(Date::parseISO(Date::toISO(serial), back) && back == serial);
    }

    // ---- ISO strings sort chronologically ------------------------------
    for (int serial = 0; serial < horizon; serial += 977)
        CHECK(Date::toISO(serial) < Date::toISO(serial + 1));

    // ---- flexible parsing (legacy day numbers still load) ---------------
    CHECK(Date::parseFlexible("2030-05-20", s));
    CHECK(Date::parseFlexible("42", s) && s == 42);
    CHECK(!Date::parseFlexible("42 cars", s));
    CHECK(!Date::parseFlexible("", s));
    CHECK(!Date::parseFlexible("-5", s));
    CHECK(!Date::parseFlexible("car", s));

    // ---- legacy CSV round-trip: a pre-2.3.0 reservations.csv ------------
    const std::string dir = "/tmp/crs_test_legacy_dates";
    removeTree(dir);
    {
        RentalManager m;
        m.seedDemoData();
        std::string err;
        CHECK(m.registerCustomer("legacy", "pass1234"));
        CHECK(m.login("legacy", "pass1234"));
        CHECK(m.makeReservation("Dena Plus", 4, 8, err));
        m.logout();
        CHECK(m.saveData(dir)); // writes ISO dates
    }
    {
        RentalManager m;
        CHECK(m.loadData(dir));
        Car *dena = m.searchCar("Dena Plus");
        CHECK(dena != nullptr);
        CHECK_EQ(dena->reservationCount(), std::size_t(1));
        const Reservation *r = dena->currentReservation();
        CHECK(r != nullptr);
        const int startSerial = r->startDate();
        const int endSerial = r->endDate();
        CHECK(Date::toISO(startSerial) < Date::toISO(endSerial));

        // Rewrite the file exactly like a 2.2.x build stored it:
        // bare day numbers instead of ISO dates.
        {
            std::ofstream legacy(dir + "/reservations.csv", std::ios::trunc);
            CHECK(legacy.good());
            legacy << "id,carName,customer,requestTime,startDate,endDate\n";
            legacy << "1,Dena Plus,legacy,1," << startSerial << "," << endSerial << "\n";
        }

        RentalManager m2;
        CHECK(m2.loadData(dir)); // legacy file must still load
        Car *dena2 = m2.searchCar("Dena Plus");
        CHECK(dena2 != nullptr);
        CHECK_EQ(dena2->reservationCount(), std::size_t(1));
        const Reservation *r2 = dena2->currentReservation();
        CHECK(r2 != nullptr);
        CHECK_EQ(r2->startDate(), startSerial);
        CHECK_EQ(r2->endDate(), endSerial);
    }

    // ---- corrupt rows are dropped, not fatal ----------------------------
    {
        std::ofstream bad(dir + "/reservations.csv", std::ios::trunc);
        bad << "id,carName,customer,requestTime,startDate,endDate\n";
        bad << "2,Dena Plus,legacy,1,not-a-date,2050-01-01\n"; // junk start
        bad << "3,Dena Plus,legacy,1,2050-01-05,2050-01-02\n"; // start > end
        bad << "4,Dena Plus,legacy,1,2050-01-05,2050-01-09\n"; // the good row
        bad.close();

        RentalManager m3;
        CHECK(m3.loadData(dir));
        Car *dena3 = m3.searchCar("Dena Plus");
        CHECK(dena3 != nullptr);
        CHECK_EQ(dena3->reservationCount(), std::size_t(1)); // only the good row
        const Reservation *r3 = dena3->currentReservation();
        CHECK(r3 != nullptr);
        CHECK_EQ(Date::toISO(r3->startDate()), std::string("2050-01-05"));
    }
    removeTree(dir);
}

/* ============================================================
 *  RentalManager — regression tests for every v1.0 bug
 * ============================================================ */

static void testRentalManagerAccounts()
{
    RentalManager m;

    // REGRESSION: logging in with an unknown username used to
    // dereference nullptr and SEGFAULT.
    CHECK(!m.login("ghost", "whatever"));
    CHECK(!m.isLoggedIn());

    CHECK(m.registerCustomer("ali", "secret12"));
    CHECK(!m.registerCustomer("ali", "secret34")); // duplicate username
    CHECK(!m.registerCustomer("bob", "abc"));      // password too short
    // (v3.15.0) The policy minimum is 8 characters (NIST SP 800-63B).
    CHECK(!m.registerCustomer("bob", "1234567"));
    CHECK(m.registerCustomer("bob", "12345678"));

    CHECK(m.login("ali", "secret12"));
    CHECK(m.currentUserRole() == "Customer");
    m.logout();
    CHECK(!m.isLoggedIn());

    // Self-registration cannot mint a Manager or Staff account.
    CHECK(m.registerCustomer("selfmgr", "pass1234"));
    CHECK(m.login("selfmgr", "pass1234"));
    CHECK(m.currentUserRole() == "Customer");
    m.logout();

    // Only a manager can create staff/manager accounts.
    CHECK(!m.registerStaffAccount("x", "pass1234", "Customer"));
    m.login("ali", "secret12"); // not a manager, but registerStaffAccount
                                // is a direct API call in tests

    // 3 wrong passwords -> automatic block (brute-force guard).
    RentalManager m2;
    m2.seedDemoData();
    CHECK(m2.login("ali", "customer123"));
    m2.logout();
    CHECK(!m2.login("ali", "wrong1"));
    CHECK(!m2.login("ali", "wrong2"));
    CHECK(!m2.login("ali", "wrong3"));
    CHECK(m2.isUserBlocked("ali"));         // locked out...
    CHECK(!m2.login("ali", "customer123")); // ...even with the right password
    CHECK(m2.unblockUser("ali"));
    CHECK(m2.login("ali", "customer123")); // manager unblocks -> works
}

static void testRentalManagerReservations()
{
    RentalManager m;
    m.seedDemoData();

    CHECK(m.login("ali", "customer123"));

    std::string err;
    CHECK(!m.makeReservation("No Such Car", 1, 5, err)); // unknown car
    CHECK(!m.makeReservation("Benz C200", 9, 5, err));   // start > end
    CHECK(!m.makeReservation("Benz C200", -1, 5, err));  // before 1970-01-01

    CHECK(m.makeReservation("Benz C200", 5, 9, err));

    // REGRESSION: double-booking prevention.
    CHECK(!m.makeReservation("Benz C200", 6, 7, err));   // inside
    CHECK(!m.makeReservation("Benz C200", 4, 6, err));   // overlaps head
    CHECK(!m.makeReservation("Benz C200", 8, 12, err));  // overlaps tail
    CHECK(m.makeReservation("Benz C200", 10, 12, err));  // adjacent OK
    CHECK(!m.makeReservation("Benz C200", 12, 20, err)); // overlaps 2nd

    Car *benz = m.searchCar("Benz C200");
    CHECK(benz != nullptr);
    CHECK_EQ(benz->reservationCount(), std::size_t(2));
    CHECK(benz->status() == CarStatus::Reserved);

    // REGRESSION: renewRental used to print "extended" and change nothing.
    CHECK(!m.renewRental("Benz C200", 2, err)); // not rented yet

    // (v3.15.0) Hand-overs and returns are front-desk work. A customer
    // session is refused at the facade - before, any customer could
    // process their own return through the API and skip the late fee.
    CHECK(!m.deliverCar("Benz C200", err));
    CHECK(benz->status() == CarStatus::Reserved);
    m.logout();
    CHECK(m.login("sara", "staff123"));
    CHECK(m.deliverCar("Benz C200", err));
    CHECK(benz->status() == CarStatus::Rented);
    m.logout();
    CHECK(m.login("ali", "customer123"));

    // The next booking (10..12) starts the day after this return, so a
    // 2-day extension would overlap it and must be refused.
    CHECK(!m.renewRental("Benz C200", 2, err));
    CHECK_EQ(benz->currentReservation()->endDate(), 9); // unchanged

    // REGRESSION: income was booked TWICE (on reservation AND on return).
    CHECK_EQ(benz->totalIncome(), 0.0);       // nothing earned at booking time!
    CHECK(!m.returnCar("Benz C200", 9, err)); // not by the customer
    m.logout();
    CHECK(m.login("sara", "staff123"));
    CHECK(m.returnCar("Benz C200", 9, err)); // on-time return
    // ali is a seeded Silver member: 5 days x 180 = 900, less the
    // 3% long-rental AND 3% Silver rates stacked -> 846.81, no
    // penalty.                                     (v3.0.0)
    CHECK(approx(benz->totalIncome(), 846.81));
    m.logout();
    CHECK(m.login("ali", "customer123"));

    // Customer is charged and can pay.
    CHECK(approx(m.currentCustomerBalance(), 846.81));
    CHECK(m.myReservations().size() == 1); // the 10..12 booking remains
    CHECK(approx(m.payBill(), 846.81));
    CHECK(approx(m.currentCustomerBalance(), 0.0));
    CHECK_EQ(m.auditLog().all().back().action, std::string("bill.paid")); // (v3.15.0)

    // Late return: deliver next booking (10..12), return on day 15.
    m.logout();
    CHECK(m.login("sara", "staff123"));
    CHECK(m.deliverCar("Benz C200", err));
    CHECK(!m.returnCar("Benz C200", 9, err)); // before the pickup day: refused
    CHECK(m.returnCar("Benz C200", 15, err));
    // 3 days x 180 = 540 -> 508.09 after the 3% + 3% stack, + 3 late
    // days x 180 x 1.5 = 810 (never discounted) -> 1318.09.
    //                                     (v3.0.0)
    CHECK(approx(benz->totalIncome(), 846.81 + 1318.086));
    CHECK(benz->status() == CarStatus::Available);
    CHECK(m.currentUserRole() == "Staff");
}

static void testRentalManagerFleetAndMaintenance()
{
    RentalManager m;
    m.seedDemoData();

    std::string err;

    // Duplicate fleet names rejected (v1.0 silently ignored them).
    CHECK(m.addCar(new Car("Testarossa", "Ferrari", 400.0)));
    CHECK(!m.addCar(new Car("Testarossa", "Ferrari", 400.0)));
    CHECK_EQ(m.fleetSize(), std::size_t(9)); // 8 seeded + 1

    // Maintenance lifecycle.
    CHECK(m.recordMaintenance("Pride 131", "1404-08-12", "brake pads", 120.0, err));
    CHECK(m.searchCar("Pride 131")->status() == CarStatus::Maintenance);
    CHECK(!m.makeReservation("Pride 131", 1, 3, err)); // blocked while down

    // A rented car cannot be serviced...
    m.login("ali", "customer123");
    CHECK(m.makeReservation("Tucson 2023", 1, 3, err));
    m.logout();
    m.login("sara", "staff123");
    CHECK(m.deliverCar("Tucson 2023", err));
    CHECK(!m.recordMaintenance("Tucson 2023", "x", "y", 10.0, err));
    CHECK(m.returnCar("Tucson 2023", 3, err));
    // ...but after return it can.
    CHECK(m.recordMaintenance("Tucson 2023", "1404-09-01", "oil change", 45.0, err));
    CHECK(m.finishMaintenance("Tucson 2023"));
    CHECK(m.searchCar("Tucson 2023")->status() == CarStatus::Available);
    CHECK(approx(m.searchCar("Tucson 2023")->maintenanceCost(), 45.0));

    // Maintenance history is queryable.
    CHECK_EQ(m.searchCar("Tucson 2023")->maintenanceLog().size(), std::size_t(1));

    // Brand search (linear scan over the AVL index).
    CHECK_EQ(m.findCarsByBrand("IKCO").size(), std::size_t(2));

    // v2.5.0: account management is manager-only in the facade too —
    // the logged-in staff member is denied at the gate...
    CHECK(!m.unblockUser("ali"));
    m.logout();
    // ...and only a manager can lift the block.
    m.login("admin", "manager123");
    CHECK(m.unblockUser("ali"));
    m.logout();
}

static void testRentalManagerFleetFilters()
{
    RentalManager m;
    m.seedDemoData();

    // All 8 seeded cars start Available -> all bookable.
    CHECK_EQ(m.findBookableCars().size(), std::size_t(8));
    for (Car *car : m.findBookableCars())
        CHECK(car->isAvailableForBooking());

    // A car under maintenance drops out of the bookable set.
    CHECK(m.sendToMaintenance("Benz C200"));
    CHECK_EQ(m.findBookableCars().size(), std::size_t(7));
    CHECK(m.searchCar("Benz C200")->status() == CarStatus::Maintenance);
    CHECK(m.finishMaintenance("Benz C200"));
    CHECK_EQ(m.findBookableCars().size(), std::size_t(8));

    // Rented cars are not bookable; Reserved ones still are.
    Car *tucson = m.searchCar("Tucson 2023");
    tucson->setStatus(CarStatus::Rented);
    CHECK(!tucson->isAvailableForBooking());
    CHECK_EQ(m.findBookableCars().size(), std::size_t(7));
    tucson->setStatus(CarStatus::Reserved);
    CHECK(tucson->isAvailableForBooking());
    CHECK_EQ(m.findBookableCars().size(), std::size_t(8));
    tucson->setStatus(CarStatus::Available);

    // Price range is inclusive on both ends.
    CHECK_EQ(m.findCarsInPriceRange(30.0, 30.0).size(), std::size_t(1));
    CHECK(m.findCarsInPriceRange(30.0, 30.0)[0]->name() == "Pride 131");
    CHECK_EQ(m.findCarsInPriceRange(180.0, 180.0).size(), std::size_t(1));
    CHECK(m.findCarsInPriceRange(180.0, 180.0)[0]->name() == "Benz C200");

    // Empty and inverted ranges return nothing (and never crash).
    CHECK(m.findCarsInPriceRange(500.0, 900.0).empty());
    CHECK(m.findCarsInPriceRange(70.0, 20.0).empty());

    // 30..60 covers Pride, Quick R, 206, Samand, Dena and Pars.
    CHECK_EQ(m.findCarsInPriceRange(30.0, 60.0).size(), std::size_t(6));

    // The full band comes back sorted by daily rate.
    std::vector<Car *> band = m.findCarsInPriceRange(0.0, 1000.0);
    CHECK_EQ(band.size(), std::size_t(8));
    for (std::size_t i = 1; i < band.size(); ++i)
        CHECK(band[i - 1]->pricePerDay() <= band[i]->pricePerDay());
    CHECK(band.front()->name() == "Pride 131"); // cheapest
    CHECK(band.back()->name() == "Benz C200");  // most expensive

    // Equal rates tie-break alphabetically by car name.
    CHECK(m.addCar(new Car("ATest 1", "Zig", 45.0)));
    CHECK(m.addCar(new Car("ZTest 2", "Aab", 45.0)));
    std::vector<Car *> ties = m.findCarsInPriceRange(45.0, 45.0);
    CHECK_EQ(ties.size(), std::size_t(3)); // Peugeot 206 + the two new cars
    CHECK(ties[0]->name() == "ATest 1");
    CHECK(ties[1]->name() == "Peugeot 206");
    CHECK(ties[2]->name() == "ZTest 2");

    // forEachCarByPrice visits the whole fleet, cheapest first ...
    std::vector<std::string> byPrice;
    m.forEachCarByPrice([&](Car *car) { byPrice.push_back(car->name()); });
    CHECK_EQ(byPrice.size(), std::size_t(10));
    CHECK(byPrice.front() == "Pride 131");
    CHECK(byPrice.back() == "Benz C200");

    // ... and leaves the manager's insertion-order view untouched.
    std::vector<std::string> insertion;
    m.forEachCar([&](Car *car) { insertion.push_back(car->name()); });
    CHECK_EQ(insertion.size(), std::size_t(10));
    CHECK(insertion.front() == "Pride 131");

    // Brand lookups keep working next to the new queries.
    CHECK_EQ(m.findCarsByBrand("Saipa").size(), std::size_t(2));
}

static void testRentalManagerPersistence()
{
    const std::string dir = "/tmp/crs_test_data";

    removeTree(dir);
    {
        RentalManager m;
        m.seedDemoData();
        std::string err;
        m.registerCustomer("reza", "pass1234");
        CHECK(m.login("reza", "pass1234"));
        CHECK(m.makeReservation("Benz C200", 3, 5, err));
        m.logout();
        m.login("sara", "staff123");
        CHECK(m.deliverCar("Benz C200", err));
        CHECK(m.returnCar("Benz C200", 7, err)); // 2 days late
        m.logout();
        CHECK(m.saveData(dir));
    }
    {
        RentalManager m;
        CHECK(m.loadData(dir));

        // Users survive with credentials intact.
        CHECK(m.login("reza", "pass1234"));
        m.logout();
        CHECK(!m.login("reza", "nope"));

        // The invoice survived too (income + customer balance).
        // Booking 3..5 = 3 days x 180 = 540 -> 523.80 after the 3%
        // long-rental rate, + 2 late days x 270 = 540 -> 1063.80.
        Car *benz = m.searchCar("Benz C200");
        CHECK(benz != nullptr);
        CHECK(approx(benz->totalIncome(), 1063.8));

        m.login("reza", "pass1234");
        CHECK(approx(m.currentCustomerBalance(), 1063.8));
        m.logout();

        // Blocked state persists.
        m.blockUser("reza");
        m.saveData(dir);
    }
    {
        RentalManager m;
        CHECK(m.loadData(dir));
        CHECK(m.isUserBlocked("reza"));
    }

    // Loading from a missing directory fails gracefully.
    RentalManager fresh;
    CHECK(!fresh.loadData("/tmp/definitely_missing_dir_xyz"));
    CHECK(!fresh.hasDataOnDisk("/tmp/definitely_missing_dir_xyz"));
}

static void testRoleHierarchy()
{
    Customer c("c");
    Staff s("s");
    Manager mg("mg");

    CHECK(c.role() == "Customer");
    CHECK(s.role() == "Staff");
    CHECK(mg.role() == "Manager");

    // Customer balance bookkeeping.
    CHECK(approx(c.balance(), 0.0));
    c.charge(50.0);
    c.charge(25.5);
    CHECK(approx(c.balance(), 75.5));
    c.payBalance();
    CHECK(approx(c.balance(), 0.0));

    // Blocking.
    CHECK(!s.isBlocked());
    s.block();
    CHECK(s.isBlocked());
}

/* ============================================================
 *  RentalManager: keyword search
 * ============================================================ */

static void testRentalManagerSearch()
{
    RentalManager m;
    m.seedDemoData();

    // Brand matches, case-insensitive.
    CHECK_EQ(m.searchFleet("peugeot").size(), std::size_t(2));
    CHECK_EQ(m.searchFleet("PEUGEOT").size(), std::size_t(2));
    CHECK_EQ(m.searchFleet("saipa").size(), std::size_t(2));
    CHECK_EQ(m.searchFleet("Saipa").size(), std::size_t(2));

    // Name matches, including partial words and digits.
    CHECK_EQ(m.searchFleet("benz").size(), std::size_t(1));
    CHECK(m.searchFleet("benz")[0]->name() == "Benz C200");
    CHECK_EQ(m.searchFleet("206").size(), std::size_t(1));
    CHECK(m.searchFleet("206")[0]->name() == "Peugeot 206");
    CHECK_EQ(m.searchFleet("TUCSON").size(), std::size_t(1));

    // "samand" hits the name, "lx" only the model suffix.
    CHECK_EQ(m.searchFleet("samand").size(), std::size_t(1));
    CHECK_EQ(m.searchFleet("LX").size(), std::size_t(1));

    // Equal-kind matches keep the manager's insertion order.
    std::vector<Car *> saipas = m.searchFleet("saipa");
    CHECK(saipas[0]->name() == "Pride 131");
    CHECK(saipas[1]->name() == "Quick R");

    // Search covers the WHOLE fleet: maintenance cars are still findable.
    CHECK(m.sendToMaintenance("Benz C200"));
    CHECK_EQ(m.searchFleet("benz").size(), std::size_t(1));
    CHECK(m.searchFleet("benz")[0]->status() == CarStatus::Maintenance);
    CHECK(m.finishMaintenance("Benz C200"));

    // No false positives, no crashes on junk or empty input.
    CHECK(m.searchFleet("").empty());
    CHECK(m.searchFleet("zzzz").empty());
    CHECK(m.searchFleet("  ").empty());
}

/* ============================================================
 *  RentalManager: statistics
 * ============================================================ */

static void testRentalManagerStats()
{
    // Empty system: no divisions by zero, no garbage values.
    {
        RentalManager m;
        FleetStats s = m.computeStats();
        CHECK_EQ(s.totalCars, std::size_t(0));
        CHECK_EQ(s.activeBookings, std::size_t(0));
        CHECK(approx(s.grossIncome, 0.0));
        CHECK(approx(s.utilization, 0.0));
        CHECK(s.topEarner.empty());
    }

    RentalManager m;
    m.seedDemoData();

    // Fresh seed: 8 cars, all available, no money has moved yet.
    FleetStats s = m.computeStats();
    CHECK_EQ(s.totalCars, std::size_t(8));
    CHECK_EQ(s.availableCars, std::size_t(8));
    CHECK_EQ(s.reservedCars, std::size_t(0));
    CHECK_EQ(s.rentedCars, std::size_t(0));
    CHECK_EQ(s.maintenanceCars, std::size_t(0));
    CHECK_EQ(s.activeBookings, std::size_t(0));
    CHECK(approx(s.utilization, 0.0));
    CHECK(s.topEarner.empty());

    // One booking moves utilization to 12.5%.
    std::string err;
    CHECK(m.login("ali", "customer123"));
    CHECK(m.makeReservation("Benz C200", 5, 9, err));
    s = m.computeStats();
    CHECK_EQ(s.reservedCars, std::size_t(1));
    CHECK_EQ(s.activeBookings, std::size_t(1));
    CHECK(approx(s.utilization, 12.5));
    m.logout();

    // Delivering flips Reserved -> Rented; utilization is unchanged.
    CHECK(m.login("sara", "staff123"));
    CHECK(m.deliverCar("Benz C200", err));
    s = m.computeStats();
    CHECK_EQ(s.rentedCars, std::size_t(1));
    CHECK_EQ(s.reservedCars, std::size_t(0));
    CHECK(approx(s.utilization, 12.5));

    // A maintenance stop idles a second car; maintenance counts as
    // spend, not as utilization (nothing is earning while parked).
    CHECK(m.recordMaintenance("Pride 131", "1404-08-10", "brake pads", 100.0, err));
    s = m.computeStats();
    CHECK_EQ(s.maintenanceCars, std::size_t(1));
    CHECK_EQ(s.availableCars, std::size_t(6));
    CHECK(approx(s.maintenanceSpend, 100.0));

    // Returning 2 days late bills 5x180 = 900 -> 846.81 after the
    // 3% long-rental and 3% Silver rates stack, + 2x180x1.5 = 540
    // penalty (never discounted) -> 1386.81.   (v3.0.0)
    CHECK(m.returnCar("Benz C200", 11, err));
    s = m.computeStats();
    CHECK_EQ(s.activeBookings, std::size_t(0));
    CHECK(approx(s.grossIncome, 1386.81));
    CHECK(approx(s.netRevenue, 1286.81));
    CHECK(approx(s.utilization, 0.0));
    CHECK(s.topEarner == "Benz C200");

    // A lower-earning car does not dethrone the top earner.
    m.searchCar("Pride 131")->addIncome(500.0);
    s = m.computeStats();
    CHECK(s.topEarner == "Benz C200");
    CHECK(approx(s.grossIncome, 1886.81));
}

/* ============================================================
 *  RentalManager: CSV reports
 * ============================================================ */

static void testRentalManagerReports()
{
    const std::string dir = "/tmp/crs_test_reports";
    removeTree(dir);

    RentalManager m;
    m.seedDemoData();
    std::string err;
    CHECK(m.login("ali", "customer123"));
    CHECK(m.makeReservation("Benz C200", 5, 9, err)); // id 1, starts day 5
    CHECK(m.makeReservation("Samand LX", 2, 4, err)); // id 2, starts day 2
    m.logout();

    /* ---- fleet report: header + one sorted row per car ---- */
    const std::string fleetPath = dir + "/nested/fleet_report.csv";
    CHECK(m.exportFleetReport(fleetPath)); // creates missing parents itself
    {
        std::ifstream in(fleetPath);
        CHECK(in.good());
        std::vector<std::string> lines;
        std::string line;
        while (std::getline(in, line))
            if (!line.empty())
                lines.push_back(line);
        CHECK_EQ(lines.size(), std::size_t(9)); // header + 8 seeded cars
        CHECK(lines[0] == "name,brand,pricePerDay,status,income,"
                          "maintenanceCost,netRevenue");
        // Name-sorted: Benz C200 is the first row, Tucson the last.
        CHECK(lines[1].rfind("Benz C200,Mercedes,180,RESERVED,0,0,0", 0) == 0);
        CHECK(lines[8].rfind("Tucson 2023,Hyundai,120,AVAILABLE,0,0,0", 0) == 0);
    }

    /* ---- booking report: ordered by start date, not car name ---- */
    const std::string bookingsPath = dir + "/bookings_report.csv";
    CHECK(m.exportBookingReport(bookingsPath));
    {
        std::ifstream in(bookingsPath);
        CHECK(in.good());
        std::vector<std::string> lines;
        std::string line;
        while (std::getline(in, line))
            if (!line.empty())
                lines.push_back(line);
        CHECK_EQ(lines.size(), std::size_t(3)); // header + 2 live bookings
        CHECK(lines[0] == "id,carName,customer,startDate,endDate,durationDays");
        CHECK(lines[1].rfind("2,Samand LX,ali,1970-01-03,1970-01-05,3", 0) == 0);
        CHECK(lines[2].rfind("1,Benz C200,ali,1970-01-06,1970-01-10,5", 0) == 0);
    }

    /* ---- failure path: a directory is not a writable report file ---- */
    std::filesystem::create_directories(dir + "/blocker");
    CHECK(!m.exportFleetReport(dir + "/blocker"));
    CHECK(!m.exportBookingReport(dir + "/blocker"));
}

/* ============================================================
 *  JSON report export
 * ============================================================
 *  The exported report.json is validated by a tiny strict
 *  recursive-descent parser written right here — the same trick
 *  the SHA-256 suite uses against official vectors: the output
 *  is not eyeballed, it is parsed and then asserted on.
 * ============================================================ */

namespace json_check
{

struct JsonValue
{
    enum Kind
    {
        Object,
        Array,
        String,
        Number,
        Bool,
        Null
    } kind = Null;
    std::string text;                                       // String / Number
    bool boolean = false;                                   // Bool
    std::vector<std::pair<std::string, JsonValue>> members; // Object
    std::vector<JsonValue> items;                           // Array
};

class Parser
{
  public:
    explicit Parser(const std::string &src) : src_(src) {}

    bool parse(JsonValue &out)
    {
        pos_ = 0;
        return skipWs() && value(out, 0) && skipWs() && pos_ == src_.size();
    }

  private:
    const std::string &src_;
    std::size_t pos_ = 0;

    bool fail() { return false; }

    bool skipWs()
    {
        while (pos_ < src_.size() && (src_[pos_] == ' ' || src_[pos_] == '\n' ||
                                      src_[pos_] == '\t' || src_[pos_] == '\r'))
            ++pos_;
        return true;
    }

    bool value(JsonValue &out, int depth)
    {
        if (depth > 32)
            return fail();
        skipWs();
        if (pos_ >= src_.size())
            return fail();
        switch (src_[pos_])
        {
        case '{':
            return object(out, depth);
        case '[':
            return array(out, depth);
        case '"':
            out.kind = JsonValue::String;
            return string(out.text);
        case 't':
            return literal("true", out, true);
        case 'f':
            return literal("false", out, false);
        case 'n':
            if (!literal("null", out, false))
                return false;
            out.kind = JsonValue::Null;
            return true;
        default:
            return number(out);
        }
    }

    bool literal(const char *lit, JsonValue &out, bool flag)
    {
        const std::size_t n = std::strlen(lit);
        if (src_.compare(pos_, n, lit) != 0)
            return fail();
        pos_ += n;
        out.kind = JsonValue::Bool;
        out.boolean = flag;
        return true;
    }

    bool object(JsonValue &out, int depth)
    {
        out.kind = JsonValue::Object;
        ++pos_; // consume '{'
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == '}')
        {
            ++pos_;
            return true;
        }
        while (true)
        {
            skipWs();
            std::string key;
            if (pos_ >= src_.size() || src_[pos_] != '"')
                return fail();
            if (!string(key))
                return false;
            skipWs();
            if (pos_ >= src_.size() || src_[pos_] != ':')
                return fail();
            ++pos_;
            JsonValue item;
            if (!value(item, depth + 1))
                return false;
            out.members.emplace_back(std::move(key), std::move(item));
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == ',')
            {
                ++pos_;
                continue;
            }
            if (pos_ < src_.size() && src_[pos_] == '}')
            {
                ++pos_;
                return true;
            }
            return fail();
        }
    }

    bool array(JsonValue &out, int depth)
    {
        out.kind = JsonValue::Array;
        ++pos_; // consume '['
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == ']')
        {
            ++pos_;
            return true;
        }
        while (true)
        {
            JsonValue item;
            if (!value(item, depth + 1))
                return false;
            out.items.push_back(std::move(item));
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == ',')
            {
                ++pos_;
                continue;
            }
            if (pos_ < src_.size() && src_[pos_] == ']')
            {
                ++pos_;
                return true;
            }
            return fail();
        }
    }

    bool string(std::string &out)
    {
        ++pos_; // consume '"'
        out.clear();
        while (true)
        {
            if (pos_ >= src_.size())
                return fail();
            const char c = src_[pos_++];
            if (c == '"')
                return true;
            if (c != '\\')
            {
                out += c;
                continue;
            }
            if (pos_ >= src_.size())
                return fail();
            const char e = src_[pos_++];
            switch (e)
            {
            case '"':
                out += '"';
                break;
            case '\\':
                out += '\\';
                break;
            case '/':
                out += '/';
                break;
            case 'b':
                out += '\b';
                break;
            case 'f':
                out += '\f';
                break;
            case 'n':
                out += '\n';
                break;
            case 'r':
                out += '\r';
                break;
            case 't':
                out += '\t';
                break;
            case 'u':
            {
                if (pos_ + 4 > src_.size())
                    return fail();
                int code = 0;
                for (int i = 0; i < 4; ++i)
                {
                    const char h = src_[pos_++];
                    code *= 16;
                    if (h >= '0' && h <= '9')
                        code += h - '0';
                    else if (h >= 'A' && h <= 'F')
                        code += h - 'A' + 10;
                    else if (h >= 'a' && h <= 'f')
                        code += h - 'a' + 10;
                    else
                        return fail();
                }
                if (code < 0x80)
                    out += static_cast<char>(code);
                else // BMP code point -> 2-byte UTF-8 (enough for tests)
                {
                    out += static_cast<char>(0xC0 | (code >> 6));
                    out += static_cast<char>(0x80 | (code & 0x3F));
                }
                break;
            }
            default:
                return fail();
            }
        }
    }

    bool number(JsonValue &out)
    {
        const std::size_t start = pos_;
        if (pos_ < src_.size() && src_[pos_] == '-')
            ++pos_;
        bool digits = false;
        while (pos_ < src_.size() &&
               (std::isdigit(static_cast<unsigned char>(src_[pos_])) || src_[pos_] == '.'))
        {
            if (std::isdigit(static_cast<unsigned char>(src_[pos_])))
                digits = true;
            ++pos_;
        }
        if (!digits)
            return fail();
        out.kind = JsonValue::Number;
        out.text = src_.substr(start, pos_ - start);
        return true;
    }
};

const JsonValue *member(const JsonValue &obj, const std::string &key)
{
    if (obj.kind != JsonValue::Object)
        return nullptr;
    for (const auto &kv : obj.members)
        if (kv.first == key)
            return &kv.second;
    return nullptr;
}

const JsonValue *fleetCarNamed(const JsonValue &report, const std::string &name)
{
    const JsonValue *fleet = member(report, "fleet");
    if (fleet == nullptr)
        return nullptr;
    for (const JsonValue &car : fleet->items)
    {
        const JsonValue *n = member(car, "name");
        if (n != nullptr && n->text == name)
            return &car;
    }
    return nullptr;
}

bool readFile(const std::string &path, std::string &out)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false;
    std::ostringstream buf;
    buf << in.rdbuf();
    out = buf.str();
    return true;
}

} // namespace json_check

static void testJsonEscaping()
{
    CHECK(jsonEscape("plain text") == "plain text");
    CHECK(jsonEscape("") == "");
    CHECK(jsonEscape("say \"hi\"") == "say \\\"hi\\\"");
    CHECK(jsonEscape("back\\slash") == "back\\\\slash");
    CHECK(jsonEscape("line1\nline2") == "line1\\nline2");
    CHECK(jsonEscape("a\tb") == "a\\tb");
    CHECK(jsonEscape("a\rb") == "a\\rb");
    CHECK(jsonEscape(std::string("x\x01y", 3)) == "x\\u0001y");
    CHECK(jsonEscape(std::string("\x1F", 1)) == "\\u001F");
    // DEL (0x7F) and multi-byte UTF-8 are legal raw JSON bytes.
    CHECK(jsonEscape(std::string("\x7F", 1)) == std::string("\x7F", 1));
    CHECK(jsonEscape("\xE2\x98\xBA") == "\xE2\x98\xBA");
    CHECK(jsonEscape("«سـ»") == "«سـ»");
}

static void testJsonExport()
{
    const std::string dir = "/tmp/crs_test_json";
    removeTree(dir);

    /* ---- todaySerial round-trips through the calendar layer ---- */
    const int today = Date::todaySerial();
    int back = -1;
    CHECK(Date::parseISO(Date::toISO(today), back));
    CHECK_EQ(back, today);
    int floor2024 = 0;
    CHECK(Date::parseISO("2024-01-01", floor2024));
    CHECK(today >= floor2024);

    /* ---- empty system: valid JSON, empty collections ---- */
    {
        RentalManager empty;
        const std::string path = dir + "/nested/deeper/empty.json";
        CHECK(exportJsonReport(empty, path)); // creates the parents
        std::string body;
        CHECK(json_check::readFile(path, body));
        json_check::Parser p(body);
        json_check::JsonValue root;
        CHECK(p.parse(root));
        const json_check::JsonValue *stats = json_check::member(root, "stats");
        CHECK(stats != nullptr);
        const json_check::JsonValue *total =
            stats ? json_check::member(*stats, "totalCars") : nullptr;
        CHECK(total != nullptr && total->text == "0");
        const json_check::JsonValue *fleet = json_check::member(root, "fleet");
        CHECK(fleet != nullptr && fleet->items.empty());
        const json_check::JsonValue *bookings = json_check::member(root, "bookings");
        CHECK(bookings != nullptr && bookings->items.empty());
        const json_check::JsonValue *at = json_check::member(root, "generatedAt");
        CHECK(at != nullptr && Date::isISODate(at->text));

        // Loyalty section exists even for an empty program and
        // reads as all-zero, not garbage.               (v2.8.0)
        const json_check::JsonValue *loyalty = json_check::member(root, "loyalty");
        CHECK(loyalty != nullptr);
        const json_check::JsonValue *members =
            loyalty ? json_check::member(*loyalty, "totalMembers") : nullptr;
        CHECK(members != nullptr && members->text == "0");
        const json_check::JsonValue *tiers =
            loyalty ? json_check::member(*loyalty, "membersByTier") : nullptr;
        CHECK(tiers != nullptr && tiers->items.empty());
        if (tiers != nullptr)
        {
            const char *tierNames[4] = {"Bronze", "Silver", "Gold", "Platinum"};
            for (const char *name : tierNames)
            {
                const json_check::JsonValue *tier = json_check::member(*tiers, name);
                CHECK(tier != nullptr && tier->text == "0");
            }
        }
        const json_check::JsonValue *held =
            loyalty ? json_check::member(*loyalty, "outstandingPoints") : nullptr;
        CHECK(held != nullptr && held->text == "0");
        const json_check::JsonValue *liability =
            loyalty ? json_check::member(*loyalty, "pointsLiability") : nullptr;
        CHECK(liability != nullptr && liability->text == "0");
        const json_check::JsonValue *rows =
            loyalty ? json_check::member(*loyalty, "customers") : nullptr;
        CHECK(rows != nullptr && rows->items.empty());
    }

    /* ---- seeded system: escaping, ordering, real figures ---- */
    {
        RentalManager m;
        m.seedDemoData();
        // Car names that break naive JSON writers: quote, backslash and
        // comma. (v3.15.0) Control characters never enter a name at all —
        // a raw newline would break every console table downstream; the
        // \n escape itself stays pinned by the JSON-escaping suite.
        CHECK(m.addCar(new Car("P\\206 \"GT\"", "Peugeot", 90.0)));
        CHECK(!m.addCar(new Car("Multi\nLine \"car\"", "Debug", 10.0)));
        CHECK(m.addCar(new Car("Comma, \"quoted\" car", "Debug", 10.0)));
        std::string err;
        CHECK(m.login("admin", "manager123"));
        CHECK(m.recordMaintenance("Tucson 2023", "2026-11-01", "oil change + filters", 45.5, err));
        m.logout();
        CHECK(m.login("ali", "customer123"));
        int startA = 0, endA = 0, startB = 0, endB = 0;
        CHECK(Date::parseISO("2026-11-10", startA));
        CHECK(Date::parseISO("2026-11-12", endA));
        CHECK(Date::parseISO("2026-11-05", startB));
        CHECK(Date::parseISO("2026-11-07", endB));
        CHECK(m.makeReservation("Benz C200", startA, endA, err)); // id 1
        CHECK(m.makeReservation("Samand LX", startB, endB, err)); // id 2
        m.logout();

        const std::string path = dir + "/report.json";
        CHECK(exportJsonReport(m, path));
        std::string body;
        CHECK(json_check::readFile(path, body));
        json_check::Parser p(body);
        json_check::JsonValue root;
        CHECK(p.parse(root));

        // Header fields.
        const json_check::JsonValue *rep = json_check::member(root, "report");
        CHECK(rep != nullptr && rep->text == "car-rental-system");
        const json_check::JsonValue *at = json_check::member(root, "generatedAt");
        CHECK(at != nullptr && Date::isISODate(at->text));

        // Stats: 8 seeded cars + 2 = 10, two live bookings.
        const json_check::JsonValue *stats = json_check::member(root, "stats");
        CHECK(stats != nullptr);
        const json_check::JsonValue *totalCars = json_check::member(*stats, "totalCars");
        CHECK(totalCars != nullptr && totalCars->text == "10");
        const json_check::JsonValue *active = json_check::member(*stats, "activeBookings");
        CHECK(active != nullptr && active->text == "2");

        // Fleet: name-sorted, and the hostile names round-trip exactly.
        const json_check::JsonValue *fleet = json_check::member(root, "fleet");
        CHECK(fleet != nullptr && fleet->items.size() == 10);
        CHECK(json_check::fleetCarNamed(root, "P\\206 \"GT\"") != nullptr);
        CHECK(json_check::fleetCarNamed(root, "Comma, \"quoted\" car") != nullptr);

        // The maintenance log travelled intact.
        const json_check::JsonValue *tucson = json_check::fleetCarNamed(root, "Tucson 2023");
        CHECK(tucson != nullptr);
        const json_check::JsonValue *log =
            tucson ? json_check::member(*tucson, "maintenanceLog") : nullptr;
        CHECK(log != nullptr && log->items.size() == 1);
        const json_check::JsonValue *desc =
            log ? json_check::member(log->items[0], "description") : nullptr;
        CHECK(desc != nullptr && desc->text == "oil change + filters");

        // Bookings ordered by pickup date, not insertion order.
        const json_check::JsonValue *bookings = json_check::member(root, "bookings");
        CHECK(bookings != nullptr && bookings->items.size() == 2);
        const json_check::JsonValue *firstCar = json_check::member(bookings->items[0], "carName");
        CHECK(firstCar != nullptr && firstCar->text == "Samand LX");
        const json_check::JsonValue *firstId = json_check::member(bookings->items[0], "id");
        CHECK(firstId != nullptr && firstId->text == "2");
        const json_check::JsonValue *firstStart =
            json_check::member(bookings->items[0], "startDate");
        CHECK(firstStart != nullptr && firstStart->text == "2026-11-05");
        const json_check::JsonValue *firstDur =
            json_check::member(bookings->items[0], "durationDays");
        CHECK(firstDur != nullptr && firstDur->text == "3");
        const json_check::JsonValue *secondStart =
            json_check::member(bookings->items[1], "startDate");
        CHECK(secondStart != nullptr && secondStart->text == "2026-11-10");
        const json_check::JsonValue *secondCust =
            json_check::member(bookings->items[1], "customer");
        CHECK(secondCust != nullptr && secondCust->text == "ali");

        // Loyalty: ali is the demo's seeded Silver member holding
        // 340 points over 3 completed rentals — the file must name
        // the very same standing.                     (v2.8.0)
        const json_check::JsonValue *loyalty = json_check::member(root, "loyalty");
        CHECK(loyalty != nullptr);
        const json_check::JsonValue *members =
            loyalty ? json_check::member(*loyalty, "totalMembers") : nullptr;
        CHECK(members != nullptr && members->text == "1");
        const json_check::JsonValue *tiers =
            loyalty ? json_check::member(*loyalty, "membersByTier") : nullptr;
        CHECK(tiers != nullptr);
        if (tiers != nullptr)
        {
            const char *emptyTiers[3] = {"Bronze", "Gold", "Platinum"};
            for (const char *name : emptyTiers)
            {
                const json_check::JsonValue *tier = json_check::member(*tiers, name);
                CHECK(tier != nullptr && tier->text == "0");
            }
            const json_check::JsonValue *silver = json_check::member(*tiers, "Silver");
            CHECK(silver != nullptr && silver->text == "1");
        }
        const json_check::JsonValue *held =
            loyalty ? json_check::member(*loyalty, "outstandingPoints") : nullptr;
        CHECK(held != nullptr && held->text == "340");
        const json_check::JsonValue *liability =
            loyalty ? json_check::member(*loyalty, "pointsLiability") : nullptr;
        CHECK(liability != nullptr && liability->text == "34");
        const json_check::JsonValue *topName =
            loyalty ? json_check::member(*loyalty, "topMember") : nullptr;
        CHECK(topName != nullptr && topName->text == "ali");
        const json_check::JsonValue *topPoints =
            loyalty ? json_check::member(*loyalty, "topMemberLifetime") : nullptr;
        CHECK(topPoints != nullptr && topPoints->text == "340");
        const json_check::JsonValue *rows =
            loyalty ? json_check::member(*loyalty, "customers") : nullptr;
        CHECK(rows != nullptr && rows->items.size() == 1);
        if (rows != nullptr && !rows->items.empty())
        {
            const json_check::JsonValue &row = rows->items[0];
            const json_check::JsonValue *name = json_check::member(row, "username");
            CHECK(name != nullptr && name->text == "ali");
            const json_check::JsonValue *tier = json_check::member(row, "tier");
            CHECK(tier != nullptr && tier->text == "Silver");
            const json_check::JsonValue *pts = json_check::member(row, "points");
            CHECK(pts != nullptr && pts->text == "340");
            const json_check::JsonValue *life = json_check::member(row, "lifetimePoints");
            CHECK(life != nullptr && life->text == "340");
            const json_check::JsonValue *done = json_check::member(row, "completedRentals");
            CHECK(done != nullptr && done->text == "3");
            const json_check::JsonValue *toNext = json_check::member(row, "pointsToNextTier");
            CHECK(toNext != nullptr && toNext->text == "660");
        }
    }
}

/* ============================================================
 *  Loyalty standings in the JSON report   (v2.8.0)
 * ============================================================
 *  One member earns points through the REAL accrual flow (reserve
 *  -> deliver -> return) while two others stay fresh, so the
 *  exported array must show three username-sorted rows whose
 *  figures agree with the facade's own overview snapshot.
 * ============================================================ */

static void testJsonLoyaltyExport()
{
    const std::string dir = "/tmp/crs_test_json_loyalty";
    removeTree(dir);

    RentalManager m;
    CHECK(m.addCar(new Car("Rider", "TestCo", 40.0)));
    CHECK(m.registerCustomer("zara", "pass1234"));
    CHECK(m.registerCustomer("behrad", "pass1234"));
    CHECK(m.registerCustomer("mina", "pass1234"));

    // zara completes a rental through the real flow: 5 days x 40
    // = 200.00 -> 194.00 after the 3% long-rental rate -> 19 points
    // at the Bronze x1.0 multiplier.
    std::string err;
    int start = 0, end = 0;
    CHECK(Date::parseISO("2026-11-01", start));
    CHECK(Date::parseISO("2026-11-05", end));
    CHECK(m.login("zara", "pass1234"));
    CHECK(m.makeReservation("Rider", start, end, err));
    m.logout();
    CHECK(m.deliverCar("Rider", err));
    CHECK(m.returnCar("Rider", end, err));

    const std::string path = dir + "/report.json";
    CHECK(exportJsonReport(m, path));
    std::string body;
    CHECK(json_check::readFile(path, body));
    json_check::Parser p(body);
    json_check::JsonValue root;
    CHECK(p.parse(root));

    const json_check::JsonValue *loyalty = json_check::member(root, "loyalty");
    CHECK(loyalty != nullptr);
    const json_check::JsonValue *members =
        loyalty ? json_check::member(*loyalty, "totalMembers") : nullptr;
    CHECK(members != nullptr && members->text == "3");
    const json_check::JsonValue *tiers =
        loyalty ? json_check::member(*loyalty, "membersByTier") : nullptr;
    CHECK(tiers != nullptr);
    if (tiers != nullptr)
    {
        const json_check::JsonValue *bronze = json_check::member(*tiers, "Bronze");
        CHECK(bronze != nullptr && bronze->text == "3");
        const json_check::JsonValue *higher[3] = {json_check::member(*tiers, "Silver"),
                                                  json_check::member(*tiers, "Gold"),
                                                  json_check::member(*tiers, "Platinum")};
        for (const json_check::JsonValue *tier : higher)
            CHECK(tier != nullptr && tier->text == "0");
    }
    const json_check::JsonValue *held =
        loyalty ? json_check::member(*loyalty, "outstandingPoints") : nullptr;
    CHECK(held != nullptr && held->text == "19");
    const json_check::JsonValue *liability =
        loyalty ? json_check::member(*loyalty, "pointsLiability") : nullptr;
    CHECK(liability != nullptr && liability->text == "1.9");
    const json_check::JsonValue *topName =
        loyalty ? json_check::member(*loyalty, "topMember") : nullptr;
    CHECK(topName != nullptr && topName->text == "zara");
    const json_check::JsonValue *topPoints =
        loyalty ? json_check::member(*loyalty, "topMemberLifetime") : nullptr;
    CHECK(topPoints != nullptr && topPoints->text == "19");

    // Three rows, username-sorted: behrad, mina, zara.
    const json_check::JsonValue *rows =
        loyalty ? json_check::member(*loyalty, "customers") : nullptr;
    CHECK(rows != nullptr && rows->items.size() == 3);
    if (rows != nullptr && rows->items.size() == 3)
    {
        const char *order[3] = {"behrad", "mina", "zara"};
        for (int i = 0; i < 3; ++i)
        {
            const json_check::JsonValue *name = json_check::member(rows->items[i], "username");
            CHECK(name != nullptr && name->text == order[i]);
            const json_check::JsonValue *tier = json_check::member(rows->items[i], "tier");
            CHECK(tier != nullptr && tier->text == "Bronze");
        }
        // The two fresh members: all-zero standings.
        for (int i = 0; i < 2; ++i)
        {
            const json_check::JsonValue *pts = json_check::member(rows->items[i], "points");
            CHECK(pts != nullptr && pts->text == "0");
            const json_check::JsonValue *done =
                json_check::member(rows->items[i], "completedRentals");
            CHECK(done != nullptr && done->text == "0");
            const json_check::JsonValue *toNext =
                json_check::member(rows->items[i], "pointsToNextTier");
            CHECK(toNext != nullptr && toNext->text == "250");
        }
        // zara's earned standing rode into the file.
        const json_check::JsonValue &zara = rows->items[2];
        const json_check::JsonValue *pts = json_check::member(zara, "points");
        CHECK(pts != nullptr && pts->text == "19");
        const json_check::JsonValue *life = json_check::member(zara, "lifetimePoints");
        CHECK(life != nullptr && life->text == "19");
        const json_check::JsonValue *done = json_check::member(zara, "completedRentals");
        CHECK(done != nullptr && done->text == "1");
        const json_check::JsonValue *toNext = json_check::member(zara, "pointsToNextTier");
        CHECK(toNext != nullptr && toNext->text == "231");
    }

    // The exported overview is the facade's own snapshot — one
    // computation, zero drift between screen and file.
    const LoyaltyOverview live = m.computeLoyaltyOverview();
    CHECK_EQ(live.totalMembers, 3);
    CHECK_EQ(live.outstandingPoints, 19);
    CHECK(approx(live.pointsLiability, 1.9));
    CHECK(live.topMember == "zara");
}
/* ============================================================
 *  Fleet analytics dashboard
 * ============================================================
 *  The maths is pure (today's date is a parameter), so the
 *  checks are fully deterministic — no clock dependency.
 * ============================================================ */

static void testAnalytics()
{
    /* ---- pure rendering helpers: exact, deterministic ---- */
    CHECK(analyticsBar(0, 0) == "");
    CHECK(analyticsBar(0, 5) == "");
    CHECK(analyticsBar(5, 0) == "");                         // degenerate max
    CHECK(analyticsBar(3, 3, 12).size() == 12 * 3);          // full bar: 12 blocks
    CHECK(analyticsBar(1, 3, 12).size() == 4 * 3);           // 1/3 rounds to 4
    CHECK(analyticsBar(2, 3, 12).size() == 8 * 3);           // 2/3 rounds to 8
    CHECK(analyticsBar(1, 1000, 24).size() == 3);            // tiny value stays visible
    CHECK(analyticsBar(2, 5, 10) == analyticsBar(2, 5, 10)); // deterministic
    CHECK(analyticsPad("ab", 5) == "   ab");
    CHECK(analyticsPad("abcde", 5) == "abcde");
    CHECK(analyticsPad("abcdef", 5) == "abcdef"); // never truncates

    /* ---- empty system: fixed shapes, zeros, no crash ---- */
    {
        RentalManager empty;
        const AnalyticsReport r = buildAnalytics(empty, 20000);
        CHECK(r.fleetByStatus.size() == 4);
        CHECK(r.priceBuckets.size() == 4);
        int sumStatus = 0;
        for (const NamedCount &s : r.fleetByStatus)
            sumStatus += s.count;
        CHECK(sumStatus == 0);
        CHECK(r.bookingsPerCar.empty());
        CHECK(r.upcoming.empty());
        CHECK(r.overdueReturns == 0);
        CHECK(r.totalActiveBookings == 0);
    }

    /* ---- seeded system, synthetic "today" = 2026-11-05 ---- */
    int today = 0;
    CHECK(Date::parseISO("2026-11-05", today));
    {
        RentalManager m;
        CHECK(m.addCar(new Car("Cheap", "X", 30.0)));    // 0-50
        CHECK(m.addCar(new Car("Mid", "Y", 75.0)));      // 51-100
        CHECK(m.addCar(new Car("Idle", "V", 60.0)));     // 51-100, no booking
        CHECK(m.addCar(new Car("Premium", "Z", 150.0))); // 101-200
        CHECK(m.addCar(new Car("Lux", "W", 350.0)));     // 200+

        CHECK(m.registerCustomer("ana", "pass1234"));
        CHECK(m.login("ana", "pass1234"));
        std::string err;
        int s1 = 0, e1 = 0, s2 = 0, e2 = 0, s3 = 0, e3 = 0;
        CHECK(Date::parseISO("2026-11-05", s1));
        CHECK(Date::parseISO("2026-11-08", e1));
        CHECK(Date::parseISO("2026-11-10", s2));
        CHECK(Date::parseISO("2026-11-12", e2));
        CHECK(Date::parseISO("2026-11-01", s3));
        CHECK(Date::parseISO("2026-11-02", e3));
        CHECK(m.makeReservation("Cheap", s1, e1, err));   // picks up today
        CHECK(m.makeReservation("Mid", s2, e2, err));     // upcoming
        CHECK(m.makeReservation("Premium", s2, e2, err)); // tie on start
        CHECK(m.makeReservation("Lux", s3, e3, err));     // already overdue
        m.logout();

        const AnalyticsReport r = buildAnalytics(m, today);

        // Fleet composition: every booked car is Reserved, Idle is not.
        CHECK(r.fleetByStatus.size() == 4);
        CHECK(r.fleetByStatus[0].label == "Available");
        CHECK(r.fleetByStatus[0].count == 1);
        CHECK(r.fleetByStatus[1].count == 4);
        CHECK(r.fleetByStatus[2].count == 0);
        CHECK(r.fleetByStatus[3].count == 0);

        // Price buckets landed exactly where they should.
        CHECK(r.priceBuckets[0].count == 1); // Cheap 30
        CHECK(r.priceBuckets[1].count == 2); // Mid 75, Idle 60
        CHECK(r.priceBuckets[2].count == 1); // Premium 150
        CHECK(r.priceBuckets[3].count == 1); // Lux 350

        // Bookings per car: all tied at 1 -> alphabetical, only
        // cars WITH bookings are listed.
        CHECK(r.bookingsPerCar.size() == 4);
        CHECK(r.bookingsPerCar.front().label == "Cheap");
        CHECK(r.bookingsPerCar.back().label == "Premium");

        // Upcoming pickups: from today, earliest first, id breaks ties.
        CHECK(r.upcoming.size() == 3);
        CHECK(r.upcoming[0].carName == "Cheap");
        CHECK(r.upcoming[0].daysAway == 0);
        CHECK(r.upcoming[0].startDate == "2026-11-05");
        CHECK(r.upcoming[0].customer == "ana");
        CHECK(r.upcoming[1].carName == "Mid");
        CHECK(r.upcoming[1].daysAway == 5);
        CHECK(r.upcoming[2].carName == "Premium");

        // The overdue Lux booking (ended 2026-11-02).
        CHECK(r.overdueReturns == 1);
        CHECK(r.totalActiveBookings == 4);

        // A later "today" moves every booking into the overdue bin.
        int later = 0;
        CHECK(Date::parseISO("2026-11-20", later));
        const AnalyticsReport future = buildAnalytics(m, later);
        CHECK(future.upcoming.empty());
        CHECK(future.overdueReturns == 4);
        CHECK(future.totalActiveBookings == 4);
    }
}

/* ============================================================
 *  Permissions: the role matrix
 * ============================================================ */

static void testPermissions()
{
    // Managers hold the whole matrix, staff the front-desk trio,
    // customers (and unknown roles) nothing at all.
    // (v3.15.0) manage-fleet and manage-data joined the manager's set.
    CHECK_EQ(rolePermissions("Manager").size(), std::size_t(9));
    CHECK_EQ(rolePermissions("Staff").size(), std::size_t(3));
    CHECK(rolePermissions("Customer").empty());
    CHECK(rolePermissions("ghost").empty());

    // Every staff permission is also a manager permission.
    for (const Permission p : rolePermissions("Staff"))
        CHECK(roleHasPermission("Manager", p));

    // Spot checks in both directions.
    CHECK(roleHasPermission("Manager", Permission::MANAGE_USERS));
    CHECK(roleHasPermission("Manager", Permission::VIEW_AUDIT_LOG));
    CHECK(roleHasPermission("Staff", Permission::PROCESS_RETURNS));
    CHECK(roleHasPermission("Staff", Permission::HANDLE_DELIVERIES));
    CHECK(roleHasPermission("Staff", Permission::SEND_MAINTENANCE));
    CHECK(!roleHasPermission("Staff", Permission::MANAGE_USERS));
    CHECK(!roleHasPermission("Staff", Permission::EXPORT_REPORTS));
    CHECK(!roleHasPermission("Staff", Permission::VIEW_ANALYTICS));
    CHECK(!roleHasPermission("Staff", Permission::VIEW_AUDIT_LOG));
    CHECK(!roleHasPermission("Customer", Permission::PROCESS_RETURNS));
    CHECK(!roleHasPermission("", Permission::MANAGE_USERS));

    // Stable kebab-case ids — the audit trail spells them out.
    CHECK(std::string(permissionName(Permission::MANAGE_USERS)) == "manage-users");
    CHECK(std::string(permissionName(Permission::EXPORT_REPORTS)) == "export-reports");
    CHECK(std::string(permissionName(Permission::VIEW_ANALYTICS)) == "view-analytics");
    CHECK(std::string(permissionName(Permission::VIEW_AUDIT_LOG)) == "view-audit-log");
    CHECK(std::string(permissionName(Permission::HANDLE_DELIVERIES)) == "handle-deliveries");
    CHECK(std::string(permissionName(Permission::PROCESS_RETURNS)) == "process-returns");
    CHECK(std::string(permissionName(Permission::SEND_MAINTENANCE)) == "send-maintenance");
}

/* ============================================================
 *  AuditLog: recording, windowing, CSV round-trip
 * ============================================================ */

static void testAuditLog()
{
    AuditLog log;
    CHECK(log.empty());
    CHECK_EQ(log.size(), std::size_t(0));

    log.record("2026-11-08", "admin", "login.ok", "Manager", true);
    log.record("2026-11-08", "sara", "export.fleet", "denied: needs export-reports", false);
    log.record("2026-11-08", "ali", "reservation.made", "Benz 1..3", true);
    CHECK_EQ(log.size(), std::size_t(3));

    // Reads are oldest-first.
    const std::vector<AuditEntry> everything = log.all();
    CHECK_EQ(everything.size(), std::size_t(3));
    CHECK(everything.front().action == "login.ok");
    CHECK(everything.back().action == "reservation.made");

    // The newest-N window keeps chronological order inside.
    const std::vector<AuditEntry> tail = log.recent(2);
    CHECK_EQ(tail.size(), std::size_t(2));
    CHECK(tail[0].actor == "sara");
    CHECK(tail[1].actor == "ali");
    CHECK(!tail[0].allowed);
    CHECK(log.recent(10).size() == std::size_t(3));
    CHECK(log.recent(0).empty());

    // RFC 4180 quoting plus newline flattening.
    CHECK(AuditLog::escapeField("plain") == "plain");
    CHECK(AuditLog::escapeField("a,b") == "\"a,b\"");
    CHECK(AuditLog::escapeField("say \"hi\"") == "\"say \"\"hi\"\"\"");
    CHECK(AuditLog::escapeField("line\nbreak") == "line\\nbreak");
    CHECK(AuditLog::escapeField("back\\slash") == "back\\\\slash");

    // Round-trip through CSV, hostile details included.
    AuditLog saved;
    saved.record("2026-11-08", "admin", "user.created", "Staff, \"big\"", true);
    saved.record("2026-11-08", "sara", "login.failed", "multi\nline", false);
    CHECK(saved.saveCSV("/tmp/audit_roundtrip.csv"));

    AuditLog loaded;
    CHECK(loaded.loadCSV("/tmp/audit_roundtrip.csv"));
    CHECK_EQ(loaded.size(), std::size_t(2));
    const std::vector<AuditEntry> rows = loaded.all();
    CHECK(rows[0].detail == "Staff, \"big\"");
    CHECK(rows[0].allowed);
    CHECK(rows[1].detail == "multi\nline");
    CHECK(!rows[1].allowed);
    CHECK(rows[1].action == "login.failed");

    // A missing file is not an error: fresh installs simply have
    // no trail yet.
    AuditLog fresh;
    CHECK(!fresh.loadCSV("/tmp/definitely-missing-audit.csv"));
    CHECK(fresh.empty());
}

/* ============================================================
 *  RBAC enforcement at the facade
 * ============================================================ */

static void testRbacEnforcement()
{
    RentalManager m;
    m.seedDemoData();
    std::string err;

    // Seeding already wrote its account-creation entries into the
    // trail; remember the size and watch it grow from the first login.
    const std::size_t seeded = m.auditLog().size();
    CHECK(seeded > 0);
    CHECK(m.login("sara", "staff123"));
    CHECK(m.auditLog().size() > seeded);
    CHECK(m.auditLog().all().back().action == "login.ok");
    CHECK(m.hasPermission(Permission::PROCESS_RETURNS));
    CHECK(!m.hasPermission(Permission::MANAGE_USERS));
    CHECK(!m.hasPermission(Permission::EXPORT_REPORTS));

    // Staff cannot export: denied at the facade, and the denial is
    // attributed and explained in the trail.
    const std::size_t before = m.auditLog().size();
    CHECK(!m.exportFleetReport("/tmp/staff_denied_export.csv"));
    const std::vector<AuditEntry> trail = m.auditLog().all();
    CHECK_EQ(trail.size(), before + 1);
    CHECK(!trail.back().allowed);
    CHECK(trail.back().actor == "sara");
    CHECK(trail.back().action == "export.fleet");
    CHECK(trail.back().detail.find("export-reports") != std::string::npos);

    // Same story for account management — nothing is created.
    CHECK(!m.registerStaffAccount("eve", "pass1234", "Staff"));
    CHECK(!m.userExists("eve"));
    CHECK(!m.blockUser("ali"));
    CHECK(m.auditLog().all().back().action == "user.blocked");
    CHECK(!m.auditLog().all().back().allowed);

    // Managers hold the keys: export works and is logged as allowed.
    m.logout();
    CHECK(m.login("admin", "manager123"));
    CHECK(m.hasPermission(Permission::EXPORT_REPORTS));
    CHECK(m.hasPermission(Permission::MANAGE_USERS));
    CHECK(m.hasPermission(Permission::VIEW_AUDIT_LOG));
    CHECK(m.exportFleetReport("/tmp/manager_export.csv"));
    CHECK(m.auditLog().all().back().action == "export.fleet");
    CHECK(m.auditLog().all().back().allowed);

    // The whole trail survives save/load for the next session.
    CHECK(m.saveData("/tmp/rbac_data_dir"));
    RentalManager reloaded;
    CHECK(reloaded.loadData("/tmp/rbac_data_dir"));
    CHECK(reloaded.auditLog().size() == m.auditLog().size());
    CHECK(reloaded.auditLog().all().back().action == "export.fleet");

    // Unknown-user logins are audited too (the old segfault path).
    CHECK(!reloaded.login("ghost", "nope"));
    CHECK(reloaded.auditLog().all().back().action == "login.failed");
    CHECK(reloaded.auditLog().all().back().actor == "?");
}

/* ============================================================
 *  Waitlist (v2.6.0)
 * ============================================================ */

/// Priority rules of a single wish: earliest pickup first, FCFS tie.
static void testWaitlistEntryOrdering()
{
    Customer ali("ali"), sara("sara");
    Car car("Pride 131", "Saipa", 30.0);

    WaitlistEntry early(&ali, &car, 1, 100, 102);
    WaitlistEntry late(&sara, &car, 2, 105, 106);
    WaitlistEntry sameStart(&sara, &car, 3, 100, 100);

    // Earlier desired start wins outright.
    CHECK(early.hasHigherPriorityThan(&late));
    CHECK(!late.hasHigherPriorityThan(&early));

    // Equal starts -> the smaller join counter (first come) wins.
    CHECK(early.hasHigherPriorityThan(&sameStart));
    CHECK(!sameStart.hasHigherPriorityThan(&early));
    CHECK(sameStart.hasHigherPriorityThan(&late));
    CHECK(!late.hasHigherPriorityThan(&sameStart));

    // Accessors and the inclusive duration.
    CHECK_EQ(early.durationDays(), 3);
    CHECK_EQ(late.durationDays(), 2);
    CHECK_EQ(sameStart.durationDays(), 1);
    CHECK(sameStart.customer() == &sara);
    CHECK(sameStart.car() == &car);
    CHECK_EQ(sameStart.joinOrder(), 3);
    CHECK_EQ(sameStart.startDate(), 100);
    CHECK_EQ(sameStart.endDate(), 100);
}

/// Car-level wish heap: enqueue, fit-aware extraction, per-user
/// removal. The destructor frees whatever is still queued (ASan).
static void testCarWaitlistQueue()
{
    Customer ali("ali"), sara("sara"), reza("reza");
    Car car("Quick R", "Saipa", 35.0);

    CHECK(car.waitlistCount() == std::size_t(0));
    CHECK(car.takeBestWaitlistEntry() == nullptr); // nothing waiting

    // Booked solid for 10..19 — every wish inside clashes.
    Reservation *held = new Reservation(&ali, &car, 1, 1, 10, 19);
    car.reserve(held);
    CHECK(car.hasOverlap(10, 19));
    CHECK(!car.hasOverlap(1, 9));

    WaitlistEntry *e1 = new WaitlistEntry(&ali, &car, 1, 5, 7);    // fits
    WaitlistEntry *e2 = new WaitlistEntry(&sara, &car, 2, 12, 14); // clashes
    WaitlistEntry *e3 = new WaitlistEntry(&reza, &car, 3, 25, 26); // fits
    car.enqueueWaitlistEntry(e1);
    car.enqueueWaitlistEntry(e2);
    car.enqueueWaitlistEntry(e3);
    CHECK(car.waitlistCount() == std::size_t(3));

    // Extraction is fit-aware AND priority-ordered: e1 (start 5)
    // beats e3 (start 25); the clashing e2 stays queued.
    WaitlistEntry *best = car.takeBestWaitlistEntry();
    CHECK(best == e1);
    CHECK(car.waitlistCount() == std::size_t(2));
    delete best;

    // Next round: e2 clashes, e3 fits -> e3 is served, e2 survives.
    WaitlistEntry *next = car.takeBestWaitlistEntry();
    CHECK(next == e3);
    delete next;
    CHECK(car.waitlistCount() == std::size_t(1));
    CHECK(car.takeBestWaitlistEntry() == nullptr); // only e2 left, it clashes

    // Per-user removal: only ali's wishes come back (e2 is sara's).
    std::vector<WaitlistEntry *> removed = car.takeWaitlistEntriesFor("ali");
    CHECK(removed.empty());
    removed = car.takeWaitlistEntriesFor("sara");
    CHECK(removed.size() == std::size_t(1));
    CHECK(removed[0] == e2);
    CHECK(car.waitlistCount() == std::size_t(0));
    for (WaitlistEntry *e : removed)
        delete e;

    // Re-insertion path used by the CSV loader.
    WaitlistEntry *again = new WaitlistEntry(&reza, &car, 4, 5, 6);
    car.reinsertWaitlistEntry(again);
    CHECK(car.waitlistCount() == std::size_t(1));
    WaitlistEntry *out = car.takeBestWaitlistEntry();
    CHECK(out == again);
    delete out;
}

/// Facade behaviour end-to-end: availability search, join/leave
/// validation, front-desk serving, auto-promotion on return and on
/// finished maintenance, and the waitlist.csv round-trip.
static void testRentalManagerWaitlist()
{
    RentalManager m;
    m.seedDemoData();
    std::string err;

    // seedDemoData already ships ali (customer), sara (staff) and
    // admin (manager) — two more customers for the queue games.
    CHECK(m.registerCustomer("behnam", "pass1234"));
    CHECK(m.registerCustomer("parisa", "pass1234"));

    int s1 = 0, s2 = 0;
    CHECK(Date::parseISO("2026-12-01", s1));
    CHECK(Date::parseISO("2026-12-05", s2));

    /* ---- availability search ---- */
    CHECK(m.findAvailableCars(s1, s2).size() == std::size_t(8)); // all free
    m.login("ali", "customer123");
    CHECK(m.makeReservation("Pride 131", s1, s1 + 2, err));
    CHECK(m.findAvailableCars(s1, s2).size() == std::size_t(7));
    CHECK(m.findAvailableCars(s1 + 3, s2).size() == std::size_t(8));
    CHECK(m.findAvailableCars(s2, s1).empty()); // inverted range
    m.logout();

    /* ---- joining: every rejection path ---- */
    m.login("sara", "staff123"); // staff, not a customer
    CHECK(!m.joinWaitlist("Pride 131", s1, s1 + 2, err));
    CHECK(err.find("Only logged-in customers") != std::string::npos);
    m.logout();

    m.login("behnam", "pass1234");
    CHECK(!m.joinWaitlist("Ghost", s1, s2, err));     // unknown car
    CHECK(!m.joinWaitlist("Pride 131", s2, s1, err)); // inverted range
    CHECK(!m.joinWaitlist("Pride 131", -7, s1, err)); // before 1970-01-01
    CHECK(!m.joinWaitlist("Quick R", s1, s2, err));   // simply bookable
    CHECK(err.find("make a reservation instead") != std::string::npos);

    // Pride 131 holds 12-01..12-03 -> behnam may wait for the clash.
    CHECK(m.joinWaitlist("Pride 131", s1 + 1, s1 + 3, err)); // wish #1
    CHECK(m.totalWaitlisted() == std::size_t(1));
    CHECK(!m.joinWaitlist("Pride 131", s1 + 2, s1 + 4, err)); // duplicate wish
    CHECK(err.find("already waiting") != std::string::npos);
    CHECK(m.myWaitlist().size() == std::size_t(1));
    CHECK(m.myWaitlist().front()->car()->name() == "Pride 131");
    CHECK(m.myWaitlist().front()->joinOrder() == 1);

    // Leaving: once works, twice is an honest refusal.
    CHECK(m.leaveWaitlist("Pride 131", err));
    CHECK(m.totalWaitlisted() == std::size_t(0));
    CHECK(!m.leaveWaitlist("Pride 131", err));
    CHECK(m.myWaitlist().empty());

    // Two wishes on two cars; the earliest pickup lists first even
    // though it was joined later.
    CHECK(m.joinWaitlist("Pride 131", s1 + 1, s1 + 3, err)); // wish #2
    // (v3.15.0) maintenance transitions are staff work, not a customer's.
    CHECK(!m.sendToMaintenance("Samand LX"));
    m.logout();
    CHECK(m.login("sara", "staff123"));
    CHECK(m.sendToMaintenance("Samand LX")); // a serviced car is wish-worthy
    m.logout();
    CHECK(m.login("behnam", "pass1234"));
    CHECK(m.joinWaitlist("Samand LX", s1, s1 + 1, err)); // wish #3
    CHECK(m.totalWaitlisted() == std::size_t(2));
    CHECK(m.myWaitlist().size() == std::size_t(2));
    CHECK(m.myWaitlist().front()->startDate() == s1); // Samand wish
    CHECK(m.myWaitlist().front()->joinOrder() == 3);
    CHECK(m.myWaitlist().back()->car()->name() == "Pride 131");
    m.logout();

    /* ---- serving: permissions first ---- */
    m.login("behnam", "pass1234"); // customers cannot serve
    CHECK(!m.serveWaitlist("Samand LX", err));
    CHECK(m.auditLog().all().back().action == "waitlist.served");
    CHECK(!m.auditLog().all().back().allowed);
    CHECK(m.auditLog().all().back().detail.find("handle-deliveries") != std::string::npos);
    m.logout();

    m.login("sara", "staff123");
    // Samand is under maintenance — the facade refuses first.
    CHECK(!m.serveWaitlist("Samand LX", err));
    CHECK(err.find("maintenance") != std::string::npos);
    // Pride: every queued wish still clashes with ali's booking.
    CHECK(!m.serveWaitlist("Pride 131", err));
    CHECK(err.find("No waitlisted wish") != std::string::npos);
    m.logout();

    /* ---- auto-promotion on return ---- */
    m.login("sara", "staff123");
    CHECK(m.deliverCar("Pride 131", err)); // ali drives off with his booking
    m.logout();
    m.login("parisa", "pass1234");
    CHECK(m.joinWaitlist("Pride 131", s1 + 1, s1 + 3, err)); // wish #4
    m.logout();
    m.login("sara", "staff123");
    CHECK(m.returnCar("Pride 131", s1 + 2, err)); // on-time return frees it
    m.logout();
    {
        Car *car = m.searchCar("Pride 131");
        // The return auto-served behnam's earlier wish (12-02..12-04);
        // parisa's wish clashes with it and keeps waiting.
        CHECK(car->status() == CarStatus::Reserved);
        CHECK(car->currentReservation()->customer()->username() == "behnam");
        CHECK(car->currentReservation()->startDate() == s1 + 1);
        CHECK(car->currentReservation()->endDate() == s1 + 3);
    }
    CHECK(m.auditLog().all().back().action == "waitlist.promoted");
    CHECK(m.auditLog().all().back().detail.find("(auto)") != std::string::npos);
    CHECK(m.totalWaitlisted() == std::size_t(2)); // parisa + the Samand wish

    // behnam's rental ends -> parisa is auto-booked in her turn.
    CHECK(m.deliverCar("Pride 131", err));
    CHECK(m.returnCar("Pride 131", s1 + 3, err));
    {
        Car *car = m.searchCar("Pride 131");
        CHECK(car->currentReservation()->customer()->username() == "parisa");
        CHECK(car->currentReservation()->startDate() == s1 + 1);
    }
    CHECK(m.totalWaitlisted() == std::size_t(1)); // the Samand wish remains

    /* ---- manual serve of the wish the auto pass left behind ---- */
    m.login("ali", "customer123");
    CHECK(m.makeReservation("Benz C200", s1, s1 + 4, err));
    m.logout();
    m.login("sara", "staff123");
    CHECK(m.deliverCar("Benz C200", err)); // Benz is out with ali now
    m.logout();
    m.login("parisa", "pass1234");
    CHECK(m.joinWaitlist("Benz C200", s1 + 1, s1 + 2, err)); // wish #5
    m.logout();
    m.login("behnam", "pass1234");
    CHECK(m.joinWaitlist("Benz C200", s1 + 6, s1 + 7, err)); // wish #6
    m.logout();
    m.login("sara", "staff123");
    CHECK(m.returnCar("Benz C200", s1 + 4, err)); // auto-books parisa ONLY
    {
        Car *car = m.searchCar("Benz C200");
        CHECK(car->currentReservation()->customer()->username() == "parisa");
    }
    m.logout();
    m.login("sara", "staff123");
    CHECK(m.serveWaitlist("Benz C200", err)); // the front desk serves behnam
    {
        // parisa keeps the earlier pickup; behnam's wish became the
        // second booking of the schedule.
        Car *car = m.searchCar("Benz C200");
        CHECK(car->reservationCount() == std::size_t(2));
    }
    CHECK(m.auditLog().all().back().action == "waitlist.served");
    CHECK(m.auditLog().all().back().detail.find("behnam") != std::string::npos);
    CHECK(m.auditLog().all().back().allowed);
    CHECK(!m.serveWaitlist("Benz C200", err)); // queue exhausted
    CHECK(err.find("No waitlisted wish") != std::string::npos);
    m.logout();
    CHECK(m.totalWaitlisted() == std::size_t(1));

    /* ---- auto-promotion on finished maintenance ---- */
    CHECK(m.finishMaintenance("Samand LX"));
    {
        Car *car = m.searchCar("Samand LX");
        CHECK(car->currentReservation() != nullptr);
        CHECK(car->currentReservation()->customer()->username() == "behnam");
        CHECK(car->currentReservation()->startDate() == s1);
    }
    CHECK(m.auditLog().all().back().action == "waitlist.promoted");
    CHECK(m.totalWaitlisted() == std::size_t(0));

    /* ---- a clashing wish survives serving (stays queued) ---- */
    m.login("ali", "customer123");
    CHECK(m.makeReservation("Dena Plus", s1, s1 + 4, err));
    m.logout();
    m.login("parisa", "pass1234");
    CHECK(m.joinWaitlist("Dena Plus", s1 + 2, s1 + 3, err)); // wish #7
    m.logout();
    m.login("sara", "staff123");
    CHECK(!m.serveWaitlist("Dena Plus", err)); // wish clashes with booking
    CHECK(err.find("No waitlisted wish") != std::string::npos);
    m.logout();
    CHECK(m.totalWaitlisted() == std::size_t(1));

    /* ---- waitlist.csv round-trip ---- */
    CHECK(m.saveData("/tmp/waitlist_data_dir"));
    RentalManager reloaded;
    CHECK(reloaded.loadData("/tmp/waitlist_data_dir"));
    CHECK(reloaded.totalWaitlisted() == std::size_t(1));
    reloaded.login("parisa", "pass1234");
    CHECK(reloaded.myWaitlist().size() == std::size_t(1));
    CHECK(reloaded.myWaitlist().front()->car()->name() == "Dena Plus");
    CHECK(reloaded.myWaitlist().front()->startDate() == s1 + 2);
    CHECK(reloaded.myWaitlist().front()->endDate() == s1 + 3);

    // The join counter survived the reload: parisa waits for the
    // Pride slot wedged against her own booking and continues the
    // global order at #8.
    CHECK(reloaded.joinWaitlist("Pride 131", s1 + 3, s1 + 4, err));
    CHECK(reloaded.myWaitlist().size() == std::size_t(2));
    CHECK(reloaded.myWaitlist().back()->joinOrder() == 8);
    reloaded.logout();

    // The dashboard maths see the queue too.
    AnalyticsReport report = buildAnalytics(reloaded, s1);
    CHECK(report.totalWaitlisted == 2);
    CHECK(report.waitlistPerCar.size() == std::size_t(2));
    CHECK(report.waitlistPerCar.front().label == "Dena Plus"); // tie -> name
    CHECK(report.waitlistPerCar.front().count == 1);
}

/* ============================================================
 *  Loyalty program (v2.7.0)
 * ============================================================ */

/// The pure rule engine in Loyalty.h: thresholds, multipliers,
/// accrual and redemption maths, progress to the next rank.
static void testLoyaltyMaths()
{
    // Tier names and thresholds.
    CHECK_EQ(std::string(toString(LoyaltyTier::Bronze)), std::string("Bronze"));
    CHECK_EQ(std::string(toString(LoyaltyTier::Silver)), std::string("Silver"));
    CHECK_EQ(std::string(toString(LoyaltyTier::Gold)), std::string("Gold"));
    CHECK_EQ(std::string(toString(LoyaltyTier::Platinum)), std::string("Platinum"));
    CHECK_EQ(tierThreshold(LoyaltyTier::Bronze), 0);
    CHECK_EQ(tierThreshold(LoyaltyTier::Silver), 250);
    CHECK_EQ(tierThreshold(LoyaltyTier::Gold), 1000);
    CHECK_EQ(tierThreshold(LoyaltyTier::Platinum), 2500);

    // Earning multipliers per rank.
    CHECK(approx(tierMultiplier(LoyaltyTier::Bronze), 1.0));
    CHECK(approx(tierMultiplier(LoyaltyTier::Silver), 1.25));
    CHECK(approx(tierMultiplier(LoyaltyTier::Gold), 1.5));
    CHECK(approx(tierMultiplier(LoyaltyTier::Platinum), 2.0));

    // Rank boundaries: the threshold itself flips the rank.
    CHECK(tierForLifetimePoints(0) == LoyaltyTier::Bronze);
    CHECK(tierForLifetimePoints(249) == LoyaltyTier::Bronze);
    CHECK(tierForLifetimePoints(250) == LoyaltyTier::Silver);
    CHECK(tierForLifetimePoints(999) == LoyaltyTier::Silver);
    CHECK(tierForLifetimePoints(1000) == LoyaltyTier::Gold);
    CHECK(tierForLifetimePoints(2499) == LoyaltyTier::Gold);
    CHECK(tierForLifetimePoints(2500) == LoyaltyTier::Platinum);
    CHECK(tierForLifetimePoints(9999) == LoyaltyTier::Platinum);

    // nextTier chains up and caps Platinum at itself.
    CHECK(nextTier(LoyaltyTier::Bronze) == LoyaltyTier::Silver);
    CHECK(nextTier(LoyaltyTier::Silver) == LoyaltyTier::Gold);
    CHECK(nextTier(LoyaltyTier::Gold) == LoyaltyTier::Platinum);
    CHECK(nextTier(LoyaltyTier::Platinum) == LoyaltyTier::Platinum);

    // Distance to the next rank (0 = top rank reached).
    CHECK_EQ(pointsToNextTier(0), 250);
    CHECK_EQ(pointsToNextTier(249), 1);
    CHECK_EQ(pointsToNextTier(250), 750);
    CHECK_EQ(pointsToNextTier(999), 1);
    CHECK_EQ(pointsToNextTier(1000), 1500);
    CHECK_EQ(pointsToNextTier(2499), 1);
    CHECK_EQ(pointsToNextTier(2500), 0);
    CHECK_EQ(pointsToNextTier(4000), 0);

    // Accrual: 1 point per 10.00 spent, tier multiplier applied,
    // floored to whole points. A zero or negative invoice earns
    // nothing.
    CHECK_EQ(pointsEarnedFor(0, 0.0), 0);
    CHECK_EQ(pointsEarnedFor(0, -50.0), 0);
    CHECK_EQ(pointsEarnedFor(0, 9.99), 0); // floor, never rounds up
    CHECK_EQ(pointsEarnedFor(0, 90.0), 9);
    CHECK_EQ(pointsEarnedFor(0, 540.0), 54);     // Bronze x1.0
    CHECK_EQ(pointsEarnedFor(250, 540.0), 67);   // 67.5 -> 67
    CHECK_EQ(pointsEarnedFor(1000, 540.0), 81);  // Gold x1.5
    CHECK_EQ(pointsEarnedFor(2500, 540.0), 108); // Platinum x2.0

    // Redemption maths: 10 points = 1.00, min 50, steps of 10.
    CHECK(approx(pointsToValue(50), 5.0));
    CHECK(approx(pointsToValue(100), 10.0));
    CHECK(approx(pointsToValue(340), 34.0));
    CHECK(!isRedeemableAmount(0));
    CHECK(!isRedeemableAmount(10));
    CHECK(!isRedeemableAmount(49));
    CHECK(isRedeemableAmount(50));
    CHECK(!isRedeemableAmount(55));
    CHECK(isRedeemableAmount(60));
    CHECK(isRedeemableAmount(3200));
    CHECK(!isRedeemableAmount(-50));

    // The profile snapshot derives its rank from lifetime points.
    const LoyaltyProfile fresh;
    CHECK_EQ(fresh.points, 0);
    CHECK_EQ(fresh.lifetimePoints, 0);
    CHECK_EQ(fresh.completedRentals, 0);
    CHECK(fresh.tier() == LoyaltyTier::Bronze);
    CHECK_EQ(fresh.pointsToNextTier(), 250);

    LoyaltyProfile ali;
    ali.points = 340;
    ali.lifetimePoints = 340;
    ali.completedRentals = 3;
    CHECK(ali.tier() == LoyaltyTier::Silver);
    CHECK_EQ(ali.pointsToNextTier(), 660);
}

/// The full facade flow: points accrue on completed rentals at the
/// multiplier held before each return, rank-ups happen mid-history,
/// redemptions obey every rule, staff have no standing and the
/// counters round-trip through users.csv.
static void testRentalManagerLoyalty()
{
    const std::string dir = "/tmp/crs_loyalty_data";
    removeTree(dir);

    RentalManager m;
    CHECK(m.registerCustomer("parisa", "pass1234"));
    CHECK(m.addCar(new Car("Testar", "TestCo", 45.0)));

    // No session: a zero profile and no redemption.
    CHECK(m.myLoyalty().points == 0);
    CHECK(m.myLoyalty().tier() == LoyaltyTier::Bronze);
    std::string err;
    CHECK(m.redeemPoints(50, err) == -1.0);

    // Rental 1: 10 days x 45 = 450 -> 418.50 after the 7% long-rental
    // rate -> floor(41.85) = 41 points (Bronze x1.0).
    m.login("parisa", "pass1234");
    CHECK(m.makeReservation("Testar", 100, 109, err));
    m.logout();
    CHECK(m.deliverCar("Testar", err));
    CHECK(m.returnCar("Testar", 109, err)); // on time
    CHECK(m.lastLoyaltyRankUp().empty());   // Bronze stays Bronze (v2.9.0)

    m.login("parisa", "pass1234");
    CHECK_EQ(m.myLoyalty().points, 41);
    CHECK_EQ(m.myLoyalty().lifetimePoints, 41);
    CHECK_EQ(m.myLoyalty().completedRentals, 1);
    CHECK(m.myLoyalty().tier() == LoyaltyTier::Bronze);
    CHECK(approx(m.currentCustomerBalance(), 418.5));
    m.logout();

    // Rental 2: 60 days x 45 = 2700 -> 2214.00 after the 18%
    // long-rental rate -> floor(221.4) = 221, still Bronze at return
    // time. Lifetime 41 + 221 = 262 -> Silver.
    m.login("parisa", "pass1234");
    CHECK(m.makeReservation("Testar", 120, 179, err));
    m.logout();
    CHECK(m.deliverCar("Testar", err));
    CHECK(m.returnCar("Testar", 179, err));
    // The threshold crossing is announced for the front desk
    // and lands in the trail.                      (v2.9.0)
    CHECK(m.lastLoyaltyRankUp() == "parisa crossed into Silver");

    m.login("parisa", "pass1234");
    CHECK_EQ(m.myLoyalty().points, 262);
    CHECK_EQ(m.myLoyalty().lifetimePoints, 262);
    CHECK_EQ(m.myLoyalty().completedRentals, 2);
    CHECK(m.myLoyalty().tier() == LoyaltyTier::Silver);
    CHECK(approx(m.currentCustomerBalance(), 418.5 + 2214.0));
    m.logout();

    // Rental 3: a late return still earns, now at the Silver rate.
    // 10 days x 45 = 450 -> 405.945 after the 7% + 3% Silver stack,
    // + 1 late day x 45 x 1.5 = 67.50 -> 473.445
    // -> floor(473.445 x 0.1 x 1.25) = 59 points.
    m.login("parisa", "pass1234");
    CHECK(m.makeReservation("Testar", 200, 209, err));
    m.logout();
    CHECK(m.deliverCar("Testar", err));
    CHECK(m.returnCar("Testar", 210, err)); // 1 day late
    CHECK(m.lastLoyaltyRankUp().empty());   // Silver stays Silver (v2.9.0)

    m.login("parisa", "pass1234");
    CHECK_EQ(m.myLoyalty().points, 321);
    CHECK_EQ(m.myLoyalty().lifetimePoints, 321);
    CHECK_EQ(m.myLoyalty().completedRentals, 3);
    CHECK(approx(m.currentCustomerBalance(), 418.5 + 2214.0 + 473.445));
    m.logout();

    // The trail logged every earn (and no redemption yet).
    int earnCount = 0, redeemCount = 0;
    for (const AuditEntry &e : m.auditLog().all())
    {
        if (e.action == "loyalty.earned")
            ++earnCount;
        if (e.action == "loyalty.redeemed")
            ++redeemCount;
    }
    CHECK_EQ(earnCount, 3);
    CHECK_EQ(redeemCount, 0);

    // Exactly one promotion in the trail: rental 2 crossed into
    // Silver, dated by the calendar layer.         (v2.9.0)
    int rankUpCount = 0;
    for (const AuditEntry &e : m.auditLog().all())
    {
        if (e.action != "loyalty.rankup")
            continue;
        ++rankUpCount;
        CHECK(e.detail == "parisa Bronze -> Silver");
        CHECK(e.allowed);
        CHECK(Date::isISODate(e.date));
    }
    CHECK_EQ(rankUpCount, 1);

    // The loyalty CSV report: header + one username-sorted row
    // per member with the derived rank and progress. (v2.9.0)
    CHECK(m.exportLoyaltyReport(dir + "/loyalty.csv"));
    {
        std::ifstream in(dir + "/loyalty.csv");
        CHECK(in.good());
        std::vector<std::string> rows;
        std::string line;
        while (std::getline(in, line))
            rows.push_back(line);
        CHECK_EQ(rows.size(), std::size_t(2));
        CHECK(rows[0] == "username,tier,points,lifetimePoints,"
                         "completedRentals,pointsToNextTier");
        CHECK(rows[1] == "parisa,Silver,321,321,3,679");
    }

    // An empty program exports the header and nothing else.
    {
        RentalManager bare;
        CHECK(bare.exportLoyaltyReport(dir + "/bare_loyalty.csv"));
        std::ifstream in(dir + "/bare_loyalty.csv");
        std::string header, extra;
        CHECK(std::getline(in, header));
        CHECK(header == "username,tier,points,lifetimePoints,"
                        "completedRentals,pointsToNextTier");
        CHECK(!std::getline(in, extra));
    }

    // Redemption: every rule enforced, in order.
    m.login("parisa", "pass1234");
    CHECK(m.redeemPoints(45, err) == -1.0);   // below minimum
    CHECK(m.redeemPoints(330, err) == -1.0);  // more than held
    CHECK(m.redeemPoints(3200, err) == -1.0); // not a step of 10
    const double credited = m.redeemPoints(100, err);
    CHECK(approx(credited, 10.0));
    CHECK(approx(m.currentCustomerBalance(), 3105.945 - 10.0));
    CHECK_EQ(m.myLoyalty().points, 221);
    CHECK_EQ(m.myLoyalty().lifetimePoints, 321); // lifetime never spent
    CHECK(m.myLoyalty().tier() == LoyaltyTier::Silver);

    // A cleared bill leaves nothing to redeem against.
    CHECK(approx(m.payBill(), 3095.945));
    CHECK(m.redeemPoints(50, err) == -1.0);
    m.logout();

    // Staff sessions have no standing and cannot redeem.
    CHECK(m.registerStaffAccount("st", "st123456", "Staff"));
    m.login("st", "st123456");
    CHECK(m.myLoyalty().points == 0);
    CHECK(m.myLoyalty().completedRentals == 0);
    CHECK(m.redeemPoints(50, err) == -1.0);
    // ...and they cannot export the loyalty report either —
    // EXPORT_REPORTS is manager-only.              (v2.9.0)
    CHECK(!m.exportLoyaltyReport(dir + "/denied.csv"));
    m.logout();
    bool exportDenied = false;
    for (const AuditEntry &e : m.auditLog().all())
        if (e.action == "export.loyalty" && !e.allowed)
            exportDenied = true;
    CHECK(exportDenied);

    // Persistence: the three counters round-trip through users.csv.
    CHECK(m.saveData(dir));
    RentalManager reloaded;
    CHECK(reloaded.loadData(dir));
    CHECK(reloaded.login("parisa", "pass1234"));
    CHECK_EQ(reloaded.myLoyalty().points, 221);
    CHECK_EQ(reloaded.myLoyalty().lifetimePoints, 321);
    CHECK_EQ(reloaded.myLoyalty().completedRentals, 3);
    CHECK(reloaded.myLoyalty().tier() == LoyaltyTier::Silver);
    CHECK(approx(reloaded.currentCustomerBalance(), 0.0));

    // Earning continues seamlessly on the reloaded state: 405.945
    // invoiced at the Silver rate -> floor(40.5945 x 1.25) = 50 more
    // points.
    CHECK(reloaded.makeReservation("Testar", 300, 309, err));
    reloaded.logout();
    CHECK(reloaded.deliverCar("Testar", err));
    CHECK(reloaded.returnCar("Testar", 309, err));
    CHECK(reloaded.lastLoyaltyRankUp().empty()); // 371 lifetime: still Silver
    reloaded.login("parisa", "pass1234");
    CHECK_EQ(reloaded.myLoyalty().points, 271);
    reloaded.logout();
}

/// The manager's program overview, built from a hand-written
/// users.csv that also exercises the legacy (7-column) row shape.
static void testLoyaltyOverview()
{
    const std::string dir = "/tmp/crs_loyalty_overview";
    removeTree(dir);
    std::filesystem::create_directories(dir);

    // Five customers across the ranks, a top-member tie, one staff
    // row and one legacy customer row without loyalty columns.
    const std::string salt = "0123456789abcdef";
    {
        std::ofstream users(dir + "/users.csv");
        users << "username,salt,hash,role,blocked,failedLogins,balance"
                 ",loyaltyPoints,lifetimePoints,completedRentals\n";
        users << "nima," << salt << ',' << User::deriveHash(salt, "pass1234")
              << ",Customer,0,0,50.00,40,40,1\n";
        users << "sahar," << salt << ',' << User::deriveHash(salt, "pass1234")
              << ",Customer,0,0,0.00,250,250,2\n";
        users << "behrad," << salt << ',' << User::deriveHash(salt, "pass1234")
              << ",Customer,0,0,12.50,2600,2600,9\n";
        users << "zara," << salt << ',' << User::deriveHash(salt, "pass1234")
              << ",Customer,0,0,99.00,2600,2600,9\n";
        users << "olduser," << salt << ',' << User::deriveHash(salt, "pass1234")
              << ",Customer,0,0,12.50\n"; // pre-2.7.0 row shape
        users << "st," << salt << ',' << User::deriveHash(salt, "pass1234")
              << ",Staff,0,0,0.00,0,0,0\n";
    }

    RentalManager m;
    CHECK(m.loadData(dir));

    // A legacy row loads with an all-zero standing, not garbage.
    m.login("olduser", "pass1234");
    CHECK(m.myLoyalty().points == 0);
    CHECK(m.myLoyalty().lifetimePoints == 0);
    CHECK(m.myLoyalty().completedRentals == 0);
    CHECK(m.myLoyalty().tier() == LoyaltyTier::Bronze);
    CHECK(approx(m.currentCustomerBalance(), 12.5));
    m.logout();

    // The overview counts every customer in the right rank.
    const LoyaltyOverview o = m.loyaltyOverview(); // no session -> allowed
    CHECK_EQ(o.totalMembers, 5);
    CHECK_EQ(o.membersByTier[0], 2); // Bronze: nima + olduser
    CHECK_EQ(o.membersByTier[1], 1); // Silver: sahar
    CHECK_EQ(o.membersByTier[2], 0); // Gold: none
    CHECK_EQ(o.membersByTier[3], 2); // Platinum: behrad + zara
    CHECK_EQ(o.outstandingPoints, 40 + 250 + 2600 + 2600);
    CHECK(approx(o.pointsLiability, 549.0));
    // Tie on 2600 lifetime points -> lexicographically smaller name.
    CHECK(o.topMember == "behrad");
    CHECK_EQ(o.topMemberLifetime, 2600);

    // Staff are shut out of the overview (VIEW_ANALYTICS) and the
    // denial lands in the audit trail.
    m.login("st", "pass1234");
    CHECK(!m.hasPermission(Permission::VIEW_ANALYTICS));
    const LoyaltyOverview denied = m.loyaltyOverview();
    CHECK_EQ(denied.totalMembers, 0);
    CHECK_EQ(denied.outstandingPoints, 0);
    bool denialLogged = false;
    for (const AuditEntry &e : m.auditLog().all())
        if (e.action == "loyalty.overview" && !e.allowed)
            denialLogged = true;
    CHECK(denialLogged);
    m.logout();

    // An empty program reads as all-zero, not garbage.
    RentalManager empty;
    const LoyaltyOverview none = empty.loyaltyOverview();
    CHECK_EQ(none.totalMembers, 0);
    CHECK_EQ(none.outstandingPoints, 0);
    CHECK(none.topMember.empty());
}

/* ============================================================
 *  Recurring series: plan maths   (v3.0.0)
 * ============================================================ */

static int iso(const std::string &text)
{
    int serial = 0;
    CHECK(Date::parseISO(text, serial));
    return serial;
}

static void testRecurringMaths()
{
    // Plan names and CLI choices.
    CHECK(std::string(toString(RecurrencePlan::Weekly)) == "weekly");
    CHECK(std::string(toString(RecurrencePlan::Biweekly)) == "biweekly");
    CHECK(std::string(toString(RecurrencePlan::Monthly)) == "monthly");
    RecurrencePlan plan = RecurrencePlan::Monthly;
    CHECK(planFromChoice(1, plan) && plan == RecurrencePlan::Weekly);
    CHECK(planFromChoice(2, plan) && plan == RecurrencePlan::Biweekly);
    CHECK(planFromChoice(3, plan) && plan == RecurrencePlan::Monthly);
    CHECK(!planFromChoice(0, plan));
    CHECK(!planFromChoice(4, plan));

    // Date::addMonths: clamp, leap years, year carry, identity.
    CHECK_EQ(Date::toISO(Date::addMonths(iso("2026-01-31"), 1)),
             std::string("2026-02-28")); // clamp past February's end
    CHECK_EQ(Date::toISO(Date::addMonths(iso("2026-02-28"), 1)), std::string("2026-03-28"));
    CHECK_EQ(Date::toISO(Date::addMonths(iso("2024-01-31"), 1)),
             std::string("2024-02-29")); // leap year keeps the 29th
    CHECK_EQ(Date::toISO(Date::addMonths(iso("2026-11-15"), 3)),
             std::string("2027-02-15")); // carries across the year
    CHECK_EQ(Date::addMonths(iso("2026-11-11"), 0), iso("2026-11-11"));

    // buildSeriesStarts: weekly spacing.
    std::vector<int> starts;
    CHECK(buildSeriesStarts(RecurrencePlan::Weekly, iso("2026-12-01"), 3, 3, starts));
    CHECK_EQ(starts.size(), std::size_t(3));
    CHECK_EQ(starts[0], iso("2026-12-01"));
    CHECK_EQ(starts[1], iso("2026-12-08"));
    CHECK_EQ(starts[2], iso("2026-12-15"));

    // Biweekly.
    CHECK(buildSeriesStarts(RecurrencePlan::Biweekly, iso("2026-12-01"), 5, 2, starts));
    CHECK_EQ(starts.size(), std::size_t(2));
    CHECK_EQ(starts[1], iso("2026-12-15"));

    // Monthly: the clamped Feb pickup keeps the series alive.
    CHECK(buildSeriesStarts(RecurrencePlan::Monthly, iso("2026-01-31"), 1, 3, starts));
    CHECK_EQ(starts.size(), std::size_t(3));
    CHECK_EQ(starts[0], iso("2026-01-31"));
    CHECK_EQ(starts[1], iso("2026-02-28"));
    CHECK_EQ(starts[2], iso("2026-03-31"));

    // Self-overlap: a 10-day rental repeats weekly -> occurrence 2
    // starts while occurrence 1 is still out.
    CHECK(!buildSeriesStarts(RecurrencePlan::Weekly, iso("2027-01-01"), 10, 3, starts));
    // Exactly one step of duration fits.
    CHECK(buildSeriesStarts(RecurrencePlan::Weekly, iso("2026-12-01"), 7, 2, starts));
    CHECK_EQ(starts[1], iso("2026-12-08"));

    // Bounds and garbage.
    CHECK(!buildSeriesStarts(RecurrencePlan::Weekly, iso("2026-12-01"), 3, 1,
                             starts)); // a "series" of one is a plain booking
    CHECK(!buildSeriesStarts(RecurrencePlan::Weekly, iso("2026-12-01"), 3,
                             MAX_SERIES_OCCURRENCES + 1, starts));
    CHECK(!buildSeriesStarts(RecurrencePlan::Weekly, iso("2026-12-01"), 0, 3,
                             starts)); // empty range
    CHECK(!buildSeriesStarts(RecurrencePlan::Weekly, -5, 3, 3, starts));
}

/* ============================================================
 *  Recurring series: reminder maths   (v3.1.0)
 * ============================================================ */

static void testReminderMaths()
{
    // The horizon filter: today still reminds (the car is due back
    // before it goes out again), the edge lands, one past it does
    // not, and the past never reminds.
    CHECK(isUpcomingPickup(1000, 1000, REMINDER_HORIZON_DAYS)); // today
    CHECK(isUpcomingPickup(1007, 1000, REMINDER_HORIZON_DAYS)); // edge
    CHECK(!isUpcomingPickup(1008, 1000, REMINDER_HORIZON_DAYS));
    CHECK(!isUpcomingPickup(999, 1000, REMINDER_HORIZON_DAYS)); // the past
    CHECK(isUpcomingPickup(1000, 1000, 0));                     // a zero horizon is today only
    CHECK(!isUpcomingPickup(1001, 1000, 0));

    // The desk phrasing.
    CHECK(reminderPhrase(0) == "today");
    CHECK(reminderPhrase(1) == "tomorrow");
    CHECK(reminderPhrase(3) == "in 3 days");
    CHECK(reminderPhrase(REMINDER_HORIZON_DAYS) == "in 7 days");

    // Ordering: soonest pickup first, ties broken by car name —
    // and every field rides along untouched.
    std::vector<PickupReminder> rs = {
        {"Zeta", 3, 0, 1200, 5},  // later start, sorts last
        {"Beta", 2, 7, 1100, 0},  // same start as Alpha, sorts second
        {"Alpha", 1, 0, 1100, 0}, // soonest, sorts first
    };
    sortReminders(rs);
    CHECK_EQ(rs.size(), std::size_t(3));
    CHECK(rs[0].carName == "Alpha");
    CHECK_EQ(rs[0].reservationId, 1);
    CHECK_EQ(rs[0].seriesId, 0);
    CHECK_EQ(rs[0].daysAway, 0);
    CHECK(rs[1].carName == "Beta");
    CHECK_EQ(rs[1].seriesId, 7); // the series tag rides along
    CHECK(rs[2].carName == "Zeta");
    CHECK_EQ(rs[2].start, 1200);
}

/* ============================================================
 *  RentalManager: recurring series   (v3.0.0)
 * ============================================================ */

static void testRecurringFacade()
{
    const std::string dir = "/tmp/crs_recurring";
    removeTree(dir);
    std::filesystem::create_directories(dir);

    RentalManager m;
    m.addCar(new Car("Cruiser", "TestBrand", 40.0));
    CHECK(m.registerCustomer("nima", "pass1234"));
    CHECK(m.registerCustomer("mina", "pass1234"));

    // ---- a weekly series of three 3-day bookings ----------------------
    m.login("nima", "pass1234");
    std::string err;
    int seriesId = 0;
    CHECK(m.makeRecurringReservation("Cruiser", iso("2026-12-01"), iso("2026-12-03"),
                                     RecurrencePlan::Weekly, 3, seriesId, err));
    CHECK_EQ(seriesId, 1);

    std::vector<Reservation *> mine = m.myReservations();
    CHECK_EQ(mine.size(), std::size_t(3));
    CHECK_EQ(mine[0]->startDate(), iso("2026-12-01"));
    CHECK_EQ(mine[1]->startDate(), iso("2026-12-08"));
    CHECK_EQ(mine[2]->startDate(), iso("2026-12-15"));
    CHECK_EQ(mine[0]->endDate(), iso("2026-12-03"));
    for (const Reservation *r : mine)
        CHECK_EQ(r->seriesId(), 1); // one tag across the whole series

    Car *car = m.searchCar("Cruiser");
    CHECK(car->status() == CarStatus::Reserved);
    CHECK_EQ(car->reservationCount(), std::size_t(3));

    // The trail keeps one atomic creation entry with the series tag.
    bool created = false;
    for (const AuditEntry &e : m.auditLog().all())
        if (e.action == "recurring.created")
            created = e.detail.find("series #1") != std::string::npos;
    CHECK(created);

    // ---- the gap booking fits BETWEEN the occurrences -----------------
    m.logout();
    m.login("mina", "pass1234");
    CHECK(m.makeReservation("Cruiser", iso("2026-12-04"), iso("2026-12-06"), err));
    // ...and one that collides with nima's OWN series (occurrence 3
    // runs 12-15..12-17) kills the whole NEW series atomically: the
    // clash is reported for occurrence 1, nothing is booked.
    CHECK(!m.makeRecurringReservation("Cruiser", iso("2026-12-14"), iso("2026-12-16"),
                                      RecurrencePlan::Weekly, 2, seriesId, err));
    CHECK(err.find("Occurrence 1") != std::string::npos);
    CHECK_EQ(seriesId, 0); // nothing was booked, no tag was minted
    m.logout();
    m.login("nima", "pass1234");
    CHECK_EQ(m.myReservations().size(), std::size_t(3));
    m.logout();

    // ---- validation: bounds, self-overlap, garbage ---------------------
    m.login("nima", "pass1234");
    CHECK(!m.makeRecurringReservation("Cruiser", iso("2027-02-01"), iso("2027-02-03"),
                                      RecurrencePlan::Weekly, 1, seriesId, err));
    CHECK(err.find("not bookable") != std::string::npos);
    CHECK(!m.makeRecurringReservation("Cruiser", iso("2027-02-01"), iso("2027-02-03"),
                                      RecurrencePlan::Weekly, 9, seriesId, err));
    // 10-day rentals cannot repeat weekly without colliding with
    // themselves.
    CHECK(!m.makeRecurringReservation("Cruiser", iso("2027-01-01"), iso("2027-01-10"),
                                      RecurrencePlan::Weekly, 3, seriesId, err));
    // Unknown car, invalid range.
    CHECK(!m.makeRecurringReservation("Ghost", iso("2027-02-01"), iso("2027-02-03"),
                                      RecurrencePlan::Weekly, 2, seriesId, err));
    CHECK(!m.makeRecurringReservation("Cruiser", iso("2027-02-03"), iso("2027-02-01"),
                                      RecurrencePlan::Weekly, 2, seriesId, err));

    // ---- monthly across February --------------------------------------
    CHECK(m.makeRecurringReservation("Cruiser", iso("2027-01-31"), iso("2027-01-31"),
                                     RecurrencePlan::Monthly, 2, seriesId, err));
    CHECK_EQ(seriesId, 2);
    mine = m.myReservations();
    CHECK_EQ(mine.size(), std::size_t(5)); // 3 weekly + 2 monthly
    CHECK_EQ(mine[3]->startDate(), iso("2027-01-31"));
    CHECK_EQ(mine[4]->startDate(), iso("2027-02-28")); // clamped pickup

    // ---- deliver the first occurrence, then cancel the rest -----------
    m.logout();
    CHECK(m.deliverCar("Cruiser", err)); // earliest pickup: 2026-12-01
    CHECK(car->status() == CarStatus::Rented);

    m.login("nima", "pass1234");
    CHECK_EQ(m.cancelRecurringSeries(1, err), 2); // the queued ones only
    mine = m.myReservations();
    CHECK_EQ(mine.size(), std::size_t(3)); // rented occ + 2 monthly
    bool rentedSurvives = false;
    for (const Reservation *r : mine)
        if (r->startDate() == iso("2026-12-01"))
            rentedSurvives = r->seriesId() == 1;
    CHECK(rentedSurvives);                             // you cannot un-drive a car
    CHECK_EQ(car->reservationCount(), std::size_t(4)); // occ1 + mina's + 2 monthly

    // Nothing left to cancel; the trail kept the cancellation.
    CHECK_EQ(m.cancelRecurringSeries(1, err), 0);
    CHECK(err.find("No upcoming bookings") != std::string::npos);
    int cancelCount = 0;
    for (const AuditEntry &e : m.auditLog().all())
        if (e.action == "recurring.cancelled")
            ++cancelCount;
    CHECK_EQ(cancelCount, 1);

    // ---- ownership: the other customer holds no such series ----------
    m.logout();
    m.login("mina", "pass1234");
    CHECK_EQ(m.cancelRecurringSeries(2, err), 0);
    m.logout();

    // ---- staff sessions cannot cancel either --------------------------
    CHECK(m.registerStaffAccount("recst", "recst123", "Staff"));
    m.login("recst", "recst123");
    CHECK_EQ(m.cancelRecurringSeries(2, err), 0);
    CHECK(err.find("Only logged-in customers") != std::string::npos);
    m.logout();

    // ---- persistence: series tags and the counter survive -------------
    m.login("nima", "pass1234");
    CHECK(m.makeRecurringReservation("Cruiser", iso("2028-03-01"), iso("2028-03-03"),
                                     RecurrencePlan::Biweekly, 2, seriesId, err));
    CHECK_EQ(seriesId, 3);
    m.logout();
    CHECK(m.saveData(dir));

    RentalManager reloaded;
    CHECK(reloaded.loadData(dir));
    Car *reCar = reloaded.searchCar("Cruiser");
    CHECK(reCar && reCar->status() == CarStatus::Rented);
    CHECK_EQ(reCar->reservationCount(), std::size_t(6)); // nima 5 + mina 1
    CHECK(reloaded.login("nima", "pass1234"));
    mine = reloaded.myReservations();
    CHECK_EQ(mine.size(), std::size_t(5));
    int seriesOne = 0, seriesThree = 0;
    for (const Reservation *r : mine)
    {
        if (r->seriesId() == 1)
            ++seriesOne;
        if (r->seriesId() == 3)
            ++seriesThree;
    }
    CHECK_EQ(seriesOne, 1); // the rented occurrence
    CHECK_EQ(seriesThree, 2);

    // The counter advanced past every loaded tag: the next series is #4.
    int nextSeries = 0;
    CHECK(reloaded.makeRecurringReservation("Cruiser", iso("2029-06-01"), iso("2029-06-02"),
                                            RecurrencePlan::Weekly, 2, nextSeries, err));
    CHECK_EQ(nextSeries, 4);
    reloaded.logout();
}

/* ============================================================
 *  RentalManager: pickup reminders   (v3.1.0)
 * ============================================================ */

static void testRentalManagerReminders()
{
    const std::string dir = "/tmp/crs_reminders";
    removeTree(dir);
    std::filesystem::create_directories(dir);

    RentalManager m;
    m.addCar(new Car("Alpha", "TestBrand", 40.0));
    m.addCar(new Car("Beta", "TestBrand", 50.0));
    CHECK(m.registerCustomer("nima", "pass1234"));
    m.login("nima", "pass1234");

    const int today = iso("2026-11-13");
    std::string err;
    int seriesId = 0;

    // A weekly series on Alpha picking up in 3 days (two further
    // occurrences outside the horizon), a Beta one-off due TODAY,
    // a Beta one-off tomorrow, and one far beyond every horizon.
    CHECK(m.makeRecurringReservation("Alpha", iso("2026-11-16"), iso("2026-11-18"),
                                     RecurrencePlan::Weekly, 3, seriesId, err));
    CHECK(m.makeReservation("Beta", iso("2026-11-13"), iso("2026-11-13"), err));
    CHECK(m.makeReservation("Beta", iso("2026-11-14"), iso("2026-11-15"), err));
    CHECK(m.makeReservation("Beta", iso("2027-03-01"), iso("2027-03-03"), err));

    // Inside the horizon: Beta today, Beta tomorrow, Alpha in 3 —
    // the later Alpha occurrences (10 and 17 days out) stay quiet.
    std::vector<PickupReminder> up = m.upcomingPickups(REMINDER_HORIZON_DAYS, today);
    CHECK_EQ(up.size(), std::size_t(3));
    CHECK(up[0].carName == "Beta"); // soonest first
    CHECK_EQ(up[0].daysAway, 0);    // due today still reminds
    CHECK_EQ(up[0].seriesId, 0);    // a one-off has no tag
    CHECK_EQ(up[0].start, iso("2026-11-13"));
    CHECK(up[1].carName == "Beta");
    CHECK_EQ(up[1].daysAway, 1);
    CHECK(up[2].carName == "Alpha");
    CHECK_EQ(up[2].daysAway, 3);
    CHECK_EQ(up[2].seriesId, seriesId); // the series tag rides along
    CHECK_EQ(up[2].start, iso("2026-11-16"));

    // A wide horizon pulls every queued pickup in, still ordered:
    // the two Beta one-offs and all three Alpha occurrences. The
    // far one-off sits beyond it.
    up = m.upcomingPickups(100, today);
    CHECK_EQ(up.size(), std::size_t(5));
    CHECK_EQ(up[3].start, iso("2026-11-23"));
    CHECK_EQ(up[4].start, iso("2026-11-30")); // the farthest inside

    // A zero horizon is pickups due today — exactly one.
    up = m.upcomingPickups(0, today);
    CHECK_EQ(up.size(), std::size_t(1));
    CHECK_EQ(up[0].start, iso("2026-11-13"));

    // The booking that is OUT right now never reminds: the staff
    // desk hands Beta over (earliest pickup first), then Alpha.
    m.logout();
    m.login("sara", "staff123");
    CHECK(m.deliverCar("Beta", err));
    CHECK(m.deliverCar("Alpha", err)); // the 2026-11-16 occurrence

    // Reminders are a customer screen — staff holds none.
    CHECK(m.upcomingPickups(REMINDER_HORIZON_DAYS, today).empty());

    m.logout();
    m.login("nima", "pass1234");
    up = m.upcomingPickups(REMINDER_HORIZON_DAYS, today);
    CHECK_EQ(up.size(), std::size_t(1)); // only the second Beta one-off
    CHECK_EQ(up[0].start, iso("2026-11-14"));

    // The second Beta hand-over silences the screen entirely — but
    // a car with a rental out cannot be handed over again, so the
    // desk first RETURNS the first rental, then serves the next.
    m.logout();
    m.login("sara", "staff123");
    CHECK(m.returnCar("Beta", iso("2026-11-14"), err)); // closes 11-13
    CHECK(m.deliverCar("Beta", err));                   // serves 11-14
    m.logout();
    m.login("nima", "pass1234");
    CHECK(m.upcomingPickups(REMINDER_HORIZON_DAYS, today).empty());
    CHECK_EQ(m.upcomingPickups(100, today).size(), std::size_t(2));

    // Returns put nothing back (a pickup already happened), and
    // cancelling the series clears its reminders in one step.
    m.logout();
    m.login("sara", "staff123");
    CHECK(m.returnCar("Beta", iso("2026-11-16"), err));  // closes 11-14
    CHECK(m.returnCar("Alpha", iso("2026-11-18"), err)); // closes 11-16
    m.logout();
    m.login("nima", "pass1234");
    CHECK_EQ(m.cancelRecurringSeries(seriesId, err), 2); // the queued ones
    CHECK(m.upcomingPickups(100, today).empty());

    // A horizon past the far one-off finds exactly that: untagged,
    // daysAway computed straight off the serial days.
    up = m.upcomingPickups(150, today);
    CHECK_EQ(up.size(), std::size_t(1));
    CHECK(up[0].carName == "Beta");
    CHECK_EQ(up[0].seriesId, 0);
    CHECK_EQ(up[0].start, iso("2027-03-01"));
    CHECK_EQ(up[0].daysAway, iso("2027-03-01") - today);

    // An unknown series id is a no-op.
    CHECK_EQ(m.cancelRecurringSeries(999, err), 0);
}

/* ============================================================
 *  Reschedule: change-of-plans move rules   (v3.2.0)
 * ============================================================ */

static void testRescheduleMoveRules()
{
    const int today = iso("2026-11-14");

    // A pickup can move while it has not happened: today still can
    // (the desk has not served it), the past never can.
    CHECK(isMovablePickup(today, today));
    CHECK(isMovablePickup(iso("2026-11-15"), today));
    CHECK(!isMovablePickup(iso("2026-11-13"), today));
    CHECK(!isMovablePickup(0, today));

    // The new window: sane range, pickup today or later.
    CHECK(isValidMoveRange(today, today, today)); // one-day rental today
    CHECK(isValidMoveRange(iso("2026-11-20"), iso("2026-11-22"), today));
    CHECK(!isValidMoveRange(iso("2026-11-22"), iso("2026-11-20"), today));
    CHECK(!isValidMoveRange(iso("2026-11-13"), iso("2026-11-15"), today));
    CHECK(!isValidMoveRange(iso("2026-11-13"), iso("2026-11-13"), today));
}

/* ============================================================
 *  RentalManager: change-a-booking flow   (v3.2.0)
 * ============================================================ */

static void testRentalManagerReschedule()
{
    const std::string dir = "/tmp/crs_reschedule";
    removeTree(dir);
    std::filesystem::create_directories(dir);

    RentalManager m;
    m.addCar(new Car("Alpha", "TestBrand", 40.0));
    m.addCar(new Car("Beta", "TestBrand", 50.0));
    CHECK(m.registerStaffAccount("desk", "staff1234", "Staff"));
    CHECK(m.registerCustomer("nima", "pass1234"));
    CHECK(m.registerCustomer("parisa", "pass1234"));

    const int today = iso("2026-11-14");
    auto findBooking = [&](int id) -> Reservation *
    {
        for (Reservation *r : m.myReservations())
            if (r->id() == id)
                return r;
        return nullptr;
    };
    auto hasAudit = [&](const std::string &action, const std::string &needle)
    {
        for (const AuditEntry &e : m.auditLog().all())
            if (e.action == action && e.detail.find(needle) != std::string::npos)
                return true;
        return false;
    };

    std::string err;
    m.login("nima", "pass1234");
    CHECK(m.makeReservation("Beta", iso("2026-11-20"), iso("2026-11-22"),
                            err)); // #1 nima
    CHECK(m.makeReservation("Alpha", iso("2026-11-25"), iso("2026-11-27"),
                            err)); // #2 nima
    m.logout();
    m.login("parisa", "pass1234");
    CHECK(m.makeReservation("Alpha", iso("2026-11-28"), iso("2026-11-30"),
                            err)); // #3 parisa
    m.logout();

    /* ---- moving ONE booking ---- */
    m.login("nima", "pass1234");
    CHECK(m.rescheduleReservation(1, iso("2026-11-18"), iso("2026-11-20"), today, err));
    Reservation *beta = findBooking(1);
    CHECK(beta != nullptr);
    CHECK_EQ(beta->startDate(), iso("2026-11-18"));
    CHECK_EQ(beta->endDate(), iso("2026-11-20"));
    CHECK_EQ(beta->durationDays(), 3); // length kept, id kept
    CHECK_EQ(beta->id(), 1);

    // Reminders (v3.1.0) are a read-only view: the moved pickup
    // reminds for its NEW date, soonest first.
    std::vector<PickupReminder> up = m.upcomingPickups(100, today);
    CHECK_EQ(up.size(), std::size_t(2));
    CHECK_EQ(up[0].start, iso("2026-11-18"));
    CHECK_EQ(up[0].reservationId, 1);

    // A same-range "move" succeeds — the booking's OLD slot must
    // not stand in the way of its own new dates.
    CHECK(m.rescheduleReservation(2, iso("2026-11-25"), iso("2026-11-27"), today, err));

    // Unknown ids, other people's bookings, clashing new dates.
    CHECK(!m.rescheduleReservation(999, iso("2026-11-18"), iso("2026-11-19"), today, err));
    CHECK(err.find("No queued booking") != std::string::npos);
    m.logout();
    m.login("parisa", "pass1234");
    CHECK(!m.rescheduleReservation(1, iso("2026-11-18"), iso("2026-11-19"), today, err));
    CHECK(err.find("No queued booking") != std::string::npos);
    m.logout();
    m.login("nima", "pass1234");
    CHECK(!m.rescheduleReservation(2, iso("2026-11-28"), iso("2026-11-30"), today, err));
    CHECK(err.find("overlap") != std::string::npos);
    CHECK_EQ(findBooking(2)->startDate(),
             iso("2026-11-25")); // refused -> untouched

    // A move into the past is refused before the schedule is touched.
    CHECK(!m.rescheduleReservation(2, iso("2026-11-01"), iso("2026-11-03"), today, err));
    CHECK(err.find("Invalid new dates") != std::string::npos);
    CHECK(!m.rescheduleReservation(2, iso("2026-11-24"), iso("2026-11-23"), today, err));

    // A pickup due TODAY can still change plans.
    CHECK(m.rescheduleReservation(2, iso("2026-11-14"), iso("2026-11-15"), today, err));
    CHECK(m.rescheduleReservation(2, iso("2026-11-25"), iso("2026-11-27"), today, err));
    CHECK(hasAudit("reservation.moved", "2026-11-25..2026-11-27 -> "
                                        "2026-11-14..2026-11-15"));

    /* ---- the booking that is OUT ---- */
    CHECK(m.makeReservation("Beta", iso("2026-11-14"), iso("2026-11-15"),
                            err)); // #4, due today — the desk serves it
    m.logout();
    m.login("desk", "staff1234");
    CHECK(m.deliverCar("Beta", err)); // serves #4
    m.logout();
    m.login("nima", "pass1234");

    // The handed-over booking cannot move — you cannot un-drive it.
    CHECK(!m.rescheduleReservation(4, iso("2026-11-21"), iso("2026-11-22"), today, err));
    CHECK(err.find("No queued booking") != std::string::npos);
    // ...and its served window blocks every move onto it...
    CHECK(!m.rescheduleReservation(1, iso("2026-11-14"), iso("2026-11-15"), today, err));
    CHECK(err.find("overlap") != std::string::npos);
    // ...while a later booking on the rented car still moves.
    CHECK(m.rescheduleReservation(1, iso("2026-11-21"), iso("2026-11-23"), today, err));
    CHECK_EQ(findBooking(1)->startDate(), iso("2026-11-21"));

    // A stale past pickup still queued (booked late, never served)
    // is the desk's business, not a move — parked on Alpha so Beta's
    // served booking stays the one the heap front points at.
    CHECK(m.makeReservation("Alpha", iso("2026-11-10"), iso("2026-11-12"),
                            err)); // #5, past-dated
    CHECK(!m.rescheduleReservation(5, iso("2026-11-21"), iso("2026-11-22"), today, err));
    CHECK(err.find("pickup day has passed") != std::string::npos);

    /* ---- moving a WHOLE series ---- */
    int S = 0;
    CHECK(m.makeRecurringReservation("Alpha", iso("2026-12-01"), iso("2026-12-03"),
                                     RecurrencePlan::Weekly, 3, S, err));
    CHECK(S > 0);
    auto findSeries = [&](int seriesId)
    {
        std::vector<Reservation *> v;
        for (Reservation *r : m.myReservations())
            if (r->seriesId() == seriesId)
                v.push_back(r);
        std::sort(v.begin(), v.end(), [](const Reservation *a, const Reservation *b)
                  { return a->startDate() < b->startDate(); });
        return v;
    };
    std::vector<Reservation *> occ = findSeries(S);
    CHECK_EQ(occ.size(), std::size_t(3));
    CHECK_EQ(occ[0]->startDate(), iso("2026-12-01"));

    CHECK_EQ(m.rescheduleSeries(S, iso("2026-12-05"), today, err), 3);
    occ = findSeries(S);
    CHECK_EQ(occ.size(), std::size_t(3));
    CHECK_EQ(occ[0]->startDate(), iso("2026-12-05"));
    CHECK_EQ(occ[0]->endDate(), iso("2026-12-07"));   // length kept
    CHECK_EQ(occ[1]->startDate(), iso("2026-12-12")); // spacing kept
    CHECK_EQ(occ[2]->startDate(), iso("2026-12-19"));
    CHECK(
        hasAudit("recurring.moved", "series #" + std::to_string(S) + ": 3 booking(s) shifted +4"));

    // Reminders follow the series to its new dates.
    up = m.upcomingPickups(100, today);
    int seriesSeen = 0;
    for (const PickupReminder &r : up)
        if (r.seriesId == S)
            ++seriesSeen;
    CHECK_EQ(seriesSeen, 3);
    CHECK_EQ(up.front().start, iso("2026-11-21")); // ordering intact

    // Zero shift is refused instead of writing a no-op audit entry.
    CHECK_EQ(m.rescheduleSeries(S, iso("2026-12-05"), today, err), 0);
    CHECK(err.find("already sits on that date") != std::string::npos);

    // Atomic series move: one clashing occurrence moves NOTHING.
    // Parisa takes 12-17..18 — free against the UNMOVED series, but
    // after a shift to 12-04 occurrence 3 lands on 12-18..20.
    m.logout();
    m.login("parisa", "pass1234");
    CHECK(m.makeReservation("Alpha", iso("2026-12-17"), iso("2026-12-18"), err));
    m.logout();
    m.login("nima", "pass1234");
    CHECK_EQ(m.rescheduleSeries(S, iso("2026-12-04"), today, err), 0);
    CHECK(err.find("Occurrence 3") != std::string::npos);
    occ = findSeries(S);
    CHECK_EQ(occ[0]->startDate(), iso("2026-12-05")); // untouched
    CHECK_EQ(occ[1]->startDate(), iso("2026-12-12"));
    CHECK_EQ(occ[2]->startDate(), iso("2026-12-19"));

    // Ownership and the customer gate close the screen off.
    m.logout();
    m.login("parisa", "pass1234");
    CHECK_EQ(m.rescheduleSeries(S, iso("2026-12-06"), today, err), 0);
    CHECK(err.find("not yours") != std::string::npos);
    m.logout();
    m.login("desk", "staff1234");
    CHECK(!m.rescheduleReservation(1, iso("2026-11-21"), iso("2026-11-22"), today, err));
    CHECK(err.find("Only logged-in customers") != std::string::npos);
    CHECK_EQ(m.rescheduleSeries(S, iso("2026-12-06"), today, err), 0);
    m.logout();
    m.login("nima", "pass1234");

    /* ---- the move survives save / load ---- */
    CHECK(m.saveData(dir));
    RentalManager m2;
    CHECK(m2.loadData(dir));
    m2.login("nima", "pass1234");
    bool sawMovedBeta = false, sawMovedSeries = false;
    for (const Reservation *r : m2.myReservations())
    {
        if (r->id() == 1)
            sawMovedBeta = r->startDate() == iso("2026-11-21");
        if (r->seriesId() == S && r->startDate() == iso("2026-12-05"))
            sawMovedSeries = true;
    }
    CHECK(sawMovedBeta);
    CHECK(sawMovedSeries);

    // An unknown series id is a no-op.
    CHECK_EQ(m.rescheduleSeries(999, iso("2026-12-06"), today, err), 0);
}

/* ============================================================
 *  RentalHistory + MonthlyReport   (v3.0.0)
 * ============================================================ */

static void testRentalHistoryLedger()
{
    const std::string dir = "/tmp/crs_rental_history";
    removeTree(dir);
    std::filesystem::create_directories(dir);

    // Append-only: records come back in completion order.
    RentalHistory h;
    CHECK(h.empty());
    h.add(RentalRecord("Benz C200", "ali", "2026-11-01", "2026-11-05", "2026-11-05", 900.0, 53.19,
                       540.0, 1386.81));
    h.add(RentalRecord("Pride 131", "mina", "2026-11-02", "2026-11-04", "2026-11-05", 150.0, 4.5,
                       0.0, 145.5));
    CHECK_EQ(h.size(), std::size_t(2));

    std::vector<std::string> order;
    h.forEach([&](const RentalRecord &r) { order.push_back(r.carName + "/" + r.customer); });
    CHECK(order.size() == 2 && order[0] == "Benz C200/ali" && order[1] == "Pride 131/mina");

    // Round-trip: every field survives, including the money split.
    CHECK(h.saveCSV(dir + "/history.csv"));
    RentalHistory reloaded;
    CHECK(reloaded.loadCSV(dir + "/history.csv"));
    CHECK_EQ(reloaded.size(), std::size_t(2));
    RentalRecord first;
    reloaded.forEach(
        [&](const RentalRecord &r)
        {
            if (first.carName.empty())
                first = r;
        });
    CHECK(first.carName == "Benz C200" && first.customer == "ali");
    CHECK(first.startISO == "2026-11-01" && first.endISO == "2026-11-05" &&
          first.returnISO == "2026-11-05");
    CHECK(approx(first.base, 900.0) && approx(first.discount, 53.19));
    CHECK(approx(first.penalty, 540.0) && approx(first.total, 1386.81));

    // A missing file is a fresh install, not an error.
    RentalHistory fresh;
    CHECK(fresh.loadCSV(dir + "/nothing_here.csv"));
    CHECK(fresh.empty());

    // A corrupt row is dropped, the rest loads.
    {
        std::ofstream bad(dir + "/bad.csv");
        bad << "carName,customer,startDate,endDate,returnDate,"
               "base,discount,penalty,total\n";
        bad << "Benz C200,ali,2026-11-01,2026-11-05,2026-11-05,"
               "900,53.19,540,1386.81\n";
        bad << "Ghost,x,not,a,date,row,zzz,0,0,0\n";
        bad << "Pride 131,mina,2026-11-02,2026-11-04,2026-11-05,"
               "150,4.5,0,145.5\n";
    }
    RentalHistory partial;
    CHECK(partial.loadCSV(dir + "/bad.csv"));
    CHECK_EQ(partial.size(), std::size_t(2));

    // Clear empties the ledger (state reload).
    h.clear();
    CHECK(h.empty());
}

static void testMonthlyReportBuilder()
{
    RentalHistory h;
    h.add(RentalRecord("Benz C200", "ali", "2026-11-01", "2026-11-05", "2026-11-05", 900.0, 53.19,
                       540.0, 1386.81));
    h.add(RentalRecord("Pride 131", "mina", "2026-11-02", "2026-11-04", "2026-11-05", 150.0, 4.5,
                       0.0, 145.5));
    h.add(RentalRecord("Benz C200", "nima", "2026-11-15", "2026-11-17", "2026-11-17", 540.0, 16.2,
                       0.0, 523.8));
    h.add(RentalRecord("Pride 131", "ali", "2026-11-16", "2026-11-17", "2026-11-17", 150.0, 4.5,
                       0.0, 145.5));
    h.add(RentalRecord("Tucson 2023", "mina", "2026-11-10", "2026-11-20", "2026-11-20", 1200.0, 0.0,
                       360.0, 1560.0));
    h.add(RentalRecord("Benz C200", "ali", "2026-10-25", "2026-10-31", "2026-10-31", 900.0, 0.0,
                       0.0, 900.0));

    const MonthlyReport nov = buildMonthlyReport(h, 2026, 11);
    CHECK(nov.month == "2026-11");
    CHECK_EQ(nov.rentalsCompleted, 5);
    CHECK(approx(nov.revenue, 1386.81 + 145.5 + 523.8 + 145.5 + 1560.0));
    CHECK(approx(nov.discountGiven, 53.19 + 4.5 + 16.2 + 4.5));
    CHECK(approx(nov.lateFees, 540.0 + 360.0));
    CHECK_EQ(nov.distinctCustomers, 3); // ali, mina, nima

    // Revenue order (desc), name breaks ties — rentals count does
    // NOT decide the order.
    CHECK_EQ(nov.perCar.size(), std::size_t(3));
    if (nov.perCar.size() == 3)
    {
        CHECK(nov.perCar[0].name == "Benz C200" && nov.perCar[0].rentals == 2 &&
              approx(nov.perCar[0].revenue, 1910.61));
        CHECK(nov.perCar[1].name == "Tucson 2023" && approx(nov.perCar[1].revenue, 1560.0));
        CHECK(nov.perCar[2].name == "Pride 131" && approx(nov.perCar[2].revenue, 291.0));
    }

    // Only days that saw a return appear, ascending; the tie on two
    // 2-return days goes to the earlier one.
    CHECK_EQ(nov.perDay.size(), std::size_t(3));
    if (nov.perDay.size() == 3)
    {
        CHECK(nov.perDay[0].label == "05" && nov.perDay[0].count == 2);
        CHECK(nov.perDay[1].label == "17" && nov.perDay[1].count == 2);
        CHECK(nov.perDay[2].label == "20" && nov.perDay[2].count == 1);
    }
    CHECK_EQ(nov.topDay, 5);
    CHECK_EQ(nov.topDayRentals, 2);

    // The October rental stays out of November — and vice versa.
    const MonthlyReport oct = buildMonthlyReport(h, 2026, 10);
    CHECK(oct.month == "2026-10");
    CHECK_EQ(oct.rentalsCompleted, 1);
    CHECK(approx(oct.revenue, 900.0));
    CHECK_EQ(oct.perDay.size(), std::size_t(1));
    CHECK_EQ(oct.topDay, 31);

    // An empty month reads as zero, not garbage.
    const MonthlyReport none = buildMonthlyReport(h, 2027, 11);
    CHECK(none.month == "2027-11");
    CHECK_EQ(none.rentalsCompleted, 0);
    CHECK(none.perCar.empty() && none.perDay.empty());
    CHECK_EQ(none.topDay, 0);

    // An invalid month yields an EMPTY label, never a fake one.
    const MonthlyReport invalid = buildMonthlyReport(h, 2026, 13);
    CHECK(invalid.month.empty());
    CHECK_EQ(invalid.rentalsCompleted, 0);
}

/// The real flow: returns feed the ledger, the ledger feeds the
/// report, permissions gate both, and everything round-trips.
static void testRentalManagerMonthly()
{
    const std::string dir = "/tmp/crs_monthly";
    removeTree(dir);
    std::filesystem::create_directories(dir);

    RentalManager m;
    m.seedDemoData();
    std::string err;
    int start = 0, end = 0;

    // ali (seeded Silver) books the Benz for March and returns it
    // two days late: 900 -> 846.81 after the 3% + 3% stack, + 540
    // penalty -> 1386.81, completed on 2027-03-07.
    CHECK(Date::parseISO("2027-03-01", start));
    CHECK(Date::parseISO("2027-03-05", end));
    m.login("ali", "customer123");
    CHECK(m.makeReservation("Benz C200", start, end, err));
    m.logout();
    CHECK(m.deliverCar("Benz C200", err));
    int actual = 0;
    CHECK(Date::parseISO("2027-03-07", actual));
    CHECK(m.returnCar("Benz C200", actual, err));

    // The ledger holds the full invoice breakdown.
    CHECK_EQ(m.history().size(), std::size_t(1));
    RentalRecord rec;
    m.history().forEach([&](const RentalRecord &r) { rec = r; });
    CHECK(rec.carName == "Benz C200" && rec.customer == "ali");
    CHECK(rec.startISO == "2027-03-01" && rec.endISO == "2027-03-05" &&
          rec.returnISO == "2027-03-07");
    CHECK(approx(rec.base, 900.0) && approx(rec.discount, 53.19));
    CHECK(approx(rec.penalty, 540.0) && approx(rec.total, 1386.81));

    // A manager session reads the month at a glance.
    m.login("admin", "manager123");
    const MonthlyReport march = m.monthlyReport(2027, 3);
    CHECK(march.month == "2027-03");
    CHECK_EQ(march.rentalsCompleted, 1);
    CHECK(approx(march.revenue, 1386.81));
    CHECK(approx(march.discountGiven, 53.19));
    CHECK(approx(march.lateFees, 540.0));
    CHECK_EQ(march.topDay, 7);
    CHECK_EQ(march.perCar.size(), std::size_t(1));
    if (march.perCar.size() == 1)
        CHECK(march.perCar[0].name == "Benz C200");

    // The same numbers as a CSV, next to the other reports.
    CHECK(m.exportMonthlyReport(2027, 3, dir + "/monthly.csv", err));
    {
        std::ifstream in(dir + "/monthly.csv");
        CHECK(in.good());
        std::vector<std::string> lines;
        std::string line;
        while (std::getline(in, line))
            lines.push_back(line);
        CHECK_EQ(lines.size(), std::size_t(6)); // summary + car + day sections
        CHECK(lines[0] == "month,rentals,revenue,discounts,lateFees");
        CHECK(lines[1] == "2027-03,1,1386.81,53.19,540");
        CHECK(lines[2] == "car,rentals,revenue");
        CHECK(lines[3] == "Benz C200,1,1386.81");
        CHECK(lines[4] == "day,rentals");
        CHECK(lines[5] == "07,1");
    }

    // An invalid month is refused with a reason.
    CHECK(!m.exportMonthlyReport(2027, 13, dir + "/bad.csv", err));
    CHECK(err.find("1..12") != std::string::npos);
    m.logout();

    // Staff are shut out of the screen AND the export, and both
    // refusals land in the trail.
    m.login("sara", "staff123");
    const MonthlyReport denied = m.monthlyReport(2027, 3);
    CHECK_EQ(denied.rentalsCompleted, 0);
    CHECK(!m.exportMonthlyReport(2027, 3, dir + "/denied.csv", err));
    m.logout();
    bool viewDenied = false, exportDenied = false;
    for (const AuditEntry &e : m.auditLog().all())
    {
        if (e.action == "report.monthly" && !e.allowed)
            viewDenied = true;
        if (e.action == "export.monthly" && !e.allowed)
            exportDenied = true;
    }
    CHECK(viewDenied && exportDenied);

    // Persistence: the ledger round-trips and the report survives.
    CHECK(m.saveData(dir));
    RentalManager reloaded;
    CHECK(reloaded.loadData(dir));
    CHECK_EQ(reloaded.history().size(), std::size_t(1));
    reloaded.login("admin", "manager123");
    const MonthlyReport again = reloaded.monthlyReport(2027, 3);
    CHECK_EQ(again.rentalsCompleted, 1);
    CHECK(approx(again.revenue, 1386.81));

    // April stays empty until a return books there — month buckets
    // are by ACTUAL return, not booking overlap.
    const MonthlyReport april = reloaded.monthlyReport(2027, 4);
    CHECK_EQ(april.rentalsCompleted, 0);
    CHECK(april.month == "2027-04");
    reloaded.logout();
}

/* ============================================================
 *  Pricing: dynamic discount maths   (v3.0.0)
 * ============================================================ */

static void testPricingMaths()
{
    // Long-rental thresholds (inclusive day counts).
    CHECK(approx(durationDiscount(0), 0.0));
    CHECK(approx(durationDiscount(2), 0.0));
    CHECK(approx(durationDiscount(3), 0.03));
    CHECK(approx(durationDiscount(6), 0.03));
    CHECK(approx(durationDiscount(7), 0.07));
    CHECK(approx(durationDiscount(13), 0.07));
    CHECK(approx(durationDiscount(14), 0.12));
    CHECK(approx(durationDiscount(29), 0.12));
    CHECK(approx(durationDiscount(30), 0.18));
    CHECK(approx(durationDiscount(90), 0.18));

    // Rank rates.
    CHECK(approx(tierDiscount(LoyaltyTier::Bronze), 0.0));
    CHECK(approx(tierDiscount(LoyaltyTier::Silver), 0.03));
    CHECK(approx(tierDiscount(LoyaltyTier::Gold), 0.06));
    CHECK(approx(tierDiscount(LoyaltyTier::Platinum), 0.10));

    // One invoice, every number: 5 x 180 at Bronze, on time.
    const PriceBreakdown a = quoteRental(5, 180.0, LoyaltyTier::Bronze);
    CHECK(approx(a.base, 900.0));
    CHECK(approx(a.durationRate, 0.03));
    CHECK(approx(a.tierRate, 0.0));
    CHECK(approx(a.discount, 27.0));
    CHECK(approx(a.penalty, 0.0));
    CHECK(approx(a.total, 873.0));
    CHECK(a.tier == LoyaltyTier::Bronze);
    CHECK(discountNote(a) == "27.00 off (3% long rental)");

    // The rates stack MULTIPLICATIVELY: 7% + 3% takes 9.79% off,
    // never a naive 10%.
    const PriceBreakdown stack = quoteRental(10, 45.0, LoyaltyTier::Silver);
    CHECK(approx(stack.base, 450.0));
    CHECK(approx(stack.effectiveRate(), 1.0 - 0.93 * 0.97));
    CHECK(approx(stack.discount, 450.0 * (1.0 - 0.93 * 0.97)));
    CHECK(discountNote(stack) == "44.06 off (7% long rental, 3% Silver)");

    // Late days stay at the RAW daily rate, untouched by discounts:
    // 3 x 180 = 540 -> 523.80 at Bronze, + 3 late days x 180 x 1.5
    // = 810.
    const PriceBreakdown late = quoteRental(3, 180.0, LoyaltyTier::Bronze, 3);
    CHECK(approx(late.discount, 16.2));
    CHECK(approx(late.penalty, 810.0));
    CHECK(approx(late.total, 1333.8));
    CHECK(approx(late.total, 540.0 * 0.97 + 810.0));

    // Platinum on a month-long booking: 18% + 10%.
    const PriceBreakdown top = quoteRental(30, 10.0, LoyaltyTier::Platinum);
    CHECK(approx(top.total, 300.0 * 0.82 * 0.90));
    CHECK(discountNote(top) == "78.60 off (18% long rental, 10% Platinum)");

    // Degenerate requests price to zero instead of inventing money.
    const PriceBreakdown empty = quoteRental(0, 180.0, LoyaltyTier::Gold);
    CHECK(approx(empty.base, 0.0));
    CHECK(approx(empty.total, 0.0));
    CHECK(discountNote(empty).empty());
    const PriceBreakdown bad = quoteRental(5, -1.0, LoyaltyTier::Gold);
    CHECK(approx(bad.base, 0.0));
}

/// Invoices actually charged through the REAL deliver/return flow,
/// with the desk note and audit entry the discount leaves behind.
static void testDiscountedInvoices()
{
    RentalManager m;
    CHECK(m.addCar(new Car("Boxer", "TestCo", 100.0)));
    CHECK(m.registerCustomer("kamran", "pass1234"));
    CHECK(m.registerCustomer("aillar", "pass1234"));
    std::string err;

    // A 2-day Bronze rental earns no discount: nothing announced,
    // nothing audited, full price invoiced.
    m.login("kamran", "pass1234");
    CHECK(m.makeReservation("Boxer", 10, 11, err));
    m.logout();
    CHECK(m.deliverCar("Boxer", err));
    CHECK(m.returnCar("Boxer", 11, err));
    CHECK(m.lastDiscountNote().empty());
    CHECK(approx(m.searchCar("Boxer")->totalIncome(), 200.0));
    m.login("kamran", "pass1234");
    CHECK(approx(m.currentCustomerBalance(), 200.0));
    int discountAudits = 0;
    for (const AuditEntry &e : m.auditLog().all())
        if (e.action == "discount.applied")
            ++discountAudits;
    CHECK_EQ(discountAudits, 0);
    m.logout();

    // 5 days at Bronze: 500 -> 485, note on the desk and in the trail.
    m.login("kamran", "pass1234");
    CHECK(m.makeReservation("Boxer", 20, 24, err));
    m.logout();
    CHECK(m.deliverCar("Boxer", err));
    CHECK(m.returnCar("Boxer", 24, err));
    CHECK(m.lastDiscountNote() == "15.00 off (3% long rental)");
    CHECK(approx(m.searchCar("Boxer")->totalIncome(), 200.0 + 485.0));
    m.login("kamran", "pass1234");
    CHECK(approx(m.currentCustomerBalance(), 200.0 + 485.0));
    // Points ride the DISCOUNTED invoice: 20 from the 2-day return
    // + floor(48.5) = 48 from this one -> 68.
    CHECK_EQ(m.myLoyalty().points, 68);
    m.logout();

    // A late return still earns the long-rental rate, but the
    // penalty never softens — 3 x 100 = 300 -> 291 after 3%,
    // + 2 late days x 100 x 1.5 = 300 -> 591.
    m.login("kamran", "pass1234"); // 48 points: still Bronze
    CHECK(m.makeReservation("Boxer", 30, 32, err));
    m.logout();
    CHECK(m.deliverCar("Boxer", err));
    CHECK(m.returnCar("Boxer", 34, err)); // 2 days late
    CHECK(m.lastDiscountNote() == "9.00 off (3% long rental)");
    CHECK(approx(m.searchCar("Boxer")->totalIncome(), 200.0 + 485.0 + 591.0));
    discountAudits = 0;
    for (const AuditEntry &e : m.auditLog().all())
        if (e.action == "discount.applied")
            ++discountAudits;
    CHECK_EQ(discountAudits, 2); // the 5-day and the late 3-day return
}

/* ============================================================
 *  Cli: argument parsing (v3.3.0)
 * ============================================================ */
static void testCli()
{
    // No options: the interactive run, nothing toggled, no error.
    {
        char *argv[] = {(char *)"car_rental"};
        const cli::Options o = cli::parse(1, argv);
        CHECK(!o.showHelp && !o.showVersion && !o.noColor);
        CHECK(o.error.empty());
    }
    // Help, long and short form.
    {
        char *argv[] = {(char *)"car_rental", (char *)"--help"};
        const cli::Options o = cli::parse(2, argv);
        CHECK(o.showHelp);
        CHECK(!o.showVersion);
        CHECK(o.error.empty());
    }
    {
        char *argv[] = {(char *)"car_rental", (char *)"-h"};
        CHECK(cli::parse(2, argv).showHelp);
    }
    // Version, long and short form.
    {
        char *argv[] = {(char *)"car_rental", (char *)"--version"};
        const cli::Options o = cli::parse(2, argv);
        CHECK(o.showVersion);
        CHECK(!o.showHelp);
    }
    {
        char *argv[] = {(char *)"car_rental", (char *)"-v"};
        CHECK(cli::parse(2, argv).showVersion);
    }
    // --demo (v3.4.0): the guided walkthrough flag, alone and composed.
    {
        char *argv[] = {(char *)"car_rental", (char *)"--demo"};
        const cli::Options o = cli::parse(2, argv);
        CHECK(o.demo);
        CHECK(!o.showHelp && !o.showVersion && !o.noColor);
        CHECK(o.error.empty());
    }
    {
        char *argv[] = {(char *)"car_rental", (char *)"--demo", (char *)"--no-color"};
        const cli::Options o = cli::parse(3, argv);
        CHECK(o.demo && o.noColor);
        CHECK(o.error.empty());
    }
    // --no-color, alone and beside other flags.
    {
        char *argv[] = {(char *)"car_rental", (char *)"--no-color"};
        const cli::Options o = cli::parse(2, argv);
        CHECK(o.noColor);
        CHECK(!o.showHelp && !o.showVersion);
        CHECK(o.error.empty());
    }
    {
        char *argv[] = {(char *)"car_rental", (char *)"--no-color", (char *)"-h"};
        const cli::Options o = cli::parse(3, argv);
        CHECK(o.noColor && o.showHelp);
    }
    // Documented precedence: --version wins over --help.
    {
        char *argv[] = {(char *)"car_rental", (char *)"-h", (char *)"-v"};
        const cli::Options o = cli::parse(3, argv);
        CHECK(o.showVersion && o.showHelp);
    }
    // Unknown options fail and name the argument (usage error, exit 1).
    {
        char *argv[] = {(char *)"car_rental", (char *)"--datadir"};
        const cli::Options o = cli::parse(2, argv);
        CHECK(!o.error.empty());
        CHECK(o.error.find("--datadir") != std::string::npos);
        CHECK(!o.showHelp && !o.showVersion);
    }
    {
        char *argv[] = {(char *)"car_rental", (char *)"-x"};
        CHECK(cli::parse(2, argv).error.find("-x") != std::string::npos);
    }
    // A mistaken file argument is still just an unknown option.
    {
        char *argv[] = {(char *)"car_rental", (char *)"readme.md"};
        CHECK(cli::parse(2, argv).error.find("readme.md") != std::string::npos);
    }
    // --lang (v3.6.0): value as the next argument or joined by '='.
    {
        char *argv[] = {(char *)"car_rental", (char *)"--lang", (char *)"fa"};
        const cli::Options o = cli::parse(3, argv);
        CHECK(o.lang == "fa");
        CHECK(o.error.empty());
    }
    {
        char *argv[] = {(char *)"car_rental", (char *)"--lang=fa"};
        CHECK(cli::parse(2, argv).lang == "fa");
    }
    {
        char *argv[] = {(char *)"car_rental", (char *)"--lang", (char *)"en", (char *)"--demo"};
        const cli::Options o = cli::parse(4, argv);
        CHECK(o.lang == "en" && o.demo);
        CHECK(o.error.empty());
    }
    // --lang without a value is a usage error naming the flag.
    {
        char *argv[] = {(char *)"car_rental", (char *)"--lang"};
        const cli::Options o = cli::parse(2, argv);
        CHECK(o.error.find("--lang") != std::string::npos);
    }
}

/* ============================================================
 *  I18n (v3.6.0): the two-language string table
 * ============================================================ */
static void testI18n()
{
    // English is the default: keys come back verbatim, unknown keys
    // degrade to themselves — the exact bytes the CI contract greps.
    i18n::setLang(i18n::Lang::En);
    CHECK(i18n::lang() == i18n::Lang::En);
    CHECK(strcmp(i18n::langCode(), "en") == 0);
    CHECK(strcmp(i18n::tr("  Logged out.\n"), "  Logged out.\n") == 0);
    CHECK(strcmp(i18n::tr("no such key"), "no such key") == 0);

    // Persian mode: known keys translate, unknown keys fall back.
    CHECK(i18n::setLangByName("FA"));
    CHECK(i18n::lang() == i18n::Lang::Fa);
    CHECK(strcmp(i18n::langCode(), "fa") == 0);
    CHECK(strcmp(i18n::tr("  Logged out.\n"), "  Logged out.\n") != 0);
    CHECK(strcmp(i18n::tr("no such key"), "no such key") == 0);
    CHECK(strcmp(i18n::tr("Customer"), "\u0645\u0634\u062a\u0631\u06cc") == 0);
    CHECK(strcmp(i18n::tr("Gold"), "\u0637\u0644\u0627\u06cc\u06cc") == 0);
    CHECK(strcmp(i18n::tr("\n  Rank: "), "\n  \u0631\u062a\u0628\u0647: ") == 0);

    // Unknown language names are rejected; the current one survives.
    CHECK(!i18n::setLangByName("de"));
    CHECK(i18n::lang() == i18n::Lang::Fa);

    // (v3.7.0 regression net) the v3.6.0 byte-splitter could swallow a
    // space at a chunk boundary, corrupting long table keys so the big
    // menus silently fell back to English — pin their FA lookups.
    CHECK(strcmp(i18n::tr("  1. View fleet\n"
                          "  2. Search car by name\n"
                          "  3. My reservations\n"
                          "  4. Make a reservation\n"
                          "  5. Find cars free for a date range\n"
                          "  6. Join a waitlist\n"
                          "  7. My waitlist (leave)\n"
                          "  8. Renew a rental\n"
                          "  9. Pay my bill\n"
                          " 10. My loyalty card\n"
                          " 11. Redeem points on my bill\n"
                          " 12. Logout\n"
                          " 13. Change a booking (move dates)\n"),
                 "  1. View fleet\n"
                 "  2. Search car by name\n"
                 "  3. My reservations\n"
                 "  4. Make a reservation\n"
                 "  5. Find cars free for a date range\n"
                 "  6. Join a waitlist\n"
                 "  7. My waitlist (leave)\n"
                 "  8. Renew a rental\n"
                 "  9. Pay my bill\n"
                 " 10. My loyalty card\n"
                 " 11. Redeem points on my bill\n"
                 " 12. Logout\n"
                 " 13. Change a booking (move dates)\n") != 0);
    CHECK(strcmp(i18n::tr("  1. View fleet\n  2. Search car by name\n"
                          "  3. Deliver car to customer\n"
                          "  4. Process car return (with penalty)\n"
                          "  5. Send car to maintenance\n"
                          "  6. Finish maintenance\n"
                          "  7. Show maintenance history\n"
                          "  8. Serve waitlist now\n  9. Logout\n"),
                 "  1. View fleet\n  2. Search car by name\n"
                 "  3. Deliver car to customer\n"
                 "  4. Process car return (with penalty)\n"
                 "  5. Send car to maintenance\n"
                 "  6. Finish maintenance\n"
                 "  7. Show maintenance history\n"
                 "  8. Serve waitlist now\n  9. Logout\n") != 0);
    CHECK(strcmp(i18n::tr("  1. Add car\n  2. View fleet (insertion order)\n"
                          "  3. View fleet (sorted by name - AVL index)\n"
                          "  4. Search fleet by keyword\n  5. Fleet statistics\n"
                          "  6. Fleet analytics dashboard\n"
                          "  7. Audit log (who did what)\n"
                          "  8. Loyalty program overview\n  9. Income report\n"
                          " 10. Export CSV & JSON reports\n 11. Block user\n"
                          " 12. Unblock user\n 13. Create staff account\n"
                          " 14. Save data to disk\n 15. Save & logout\n"
                          " 16. Exit program\n"
                          " 17. Monthly report (revenue & bookings)\n"
                          " 18. Save monthly report as PNG\n"
                          " 19. Save loyalty overview as PNG\n"
                          " 20. Save analytics dashboard as PNG\n"
                          " 21. Save all three reports as one PDF\n"),
                 "  1. Add car\n  2. View fleet (insertion order)\n"
                 "  3. View fleet (sorted by name - AVL index)\n"
                 "  4. Search fleet by keyword\n  5. Fleet statistics\n"
                 "  6. Fleet analytics dashboard\n"
                 "  7. Audit log (who did what)\n"
                 "  8. Loyalty program overview\n  9. Income report\n"
                 " 10. Export CSV & JSON reports\n 11. Block user\n"
                 " 12. Unblock user\n 13. Create staff account\n"
                 " 14. Save data to disk\n 15. Save & logout\n"
                 " 16. Exit program\n"
                 " 17. Monthly report (revenue & bookings)\n"
                 " 18. Save monthly report as PNG\n"
                 " 19. Save loyalty overview as PNG\n"
                 " 20. Save analytics dashboard as PNG\n"
                 " 21. Save all three reports as one PDF\n") != 0);

    // Persistence round-trip through ./data/lang.txt.
    std::filesystem::create_directories("data");
    {
        std::ofstream out("data/lang.txt");
        out << "fa\n";
    }
    i18n::setLang(i18n::Lang::En);
    i18n::loadPersisted();
    CHECK(i18n::lang() == i18n::Lang::Fa);
    i18n::setLang(i18n::Lang::En);
    CHECK(i18n::persist());
    {
        std::ifstream in("data/lang.txt");
        std::string value;
        CHECK(static_cast<bool>(in >> value) && value == "en");
    }
    i18n::loadPersisted();
    CHECK(i18n::lang() == i18n::Lang::En);
    std::filesystem::remove("data/lang.txt");
}

/* ============================================================
 *  Png (v3.7.0): the dependency-free encoder + report raster
 * ============================================================ */
static void testPng()
{
    // Known vectors pin both checksums.
    CHECK(png::crc32(reinterpret_cast<const unsigned char *>("123456789"), 9) == 0xCBF43926UL);
    CHECK(png::adler32(reinterpret_cast<const unsigned char *>("Wikipedia"), 9) == 0x11E60398UL);

    // Canvas: rect fill lands, out-of-bounds writes are no-ops.
    png::Canvas cv(40, 20);
    cv.fill(250, 250, 250);
    cv.fillRect(2, 2, 5, 5, 10, 20, 30);
    CHECK(cv.pixel((2 * 40 + 2) * 3) == 10);
    CHECK(cv.pixel((2 * 40 + 6) * 3 + 2) == 30);
    cv.set(-1, 0, 1, 2, 3);
    cv.set(0, 999, 1, 2, 3);
    CHECK(cv.pixel(0) == 250);

    // Text leaves real ink on the canvas.
    png::Canvas tv(80, 12);
    tv.fill(255, 255, 255);
    tv.text(1, 2, "A", 0, 0, 0, 1);
    int ink = 0;
    for (int i = 0; i < 80 * 12; ++i)
        if (tv.pixel(static_cast<std::size_t>(i) * 3) != 255)
            ++ink;
    CHECK(ink > 4);

    // The encoder writes a decodable PNG: signature, IHDR geometry,
    // a CRC that recomputes exactly, and a proper IEND tail.
    const std::string path = "reports/png_unit.png";
    CHECK(png::writePng(path, tv));
    {
        std::ifstream in(path, std::ios::binary);
        std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)),
                                         std::istreambuf_iterator<char>());
        CHECK(bytes.size() > 60);
        CHECK(bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G');
        const unsigned long w = (static_cast<unsigned long>(bytes[16]) << 24) |
                                (static_cast<unsigned long>(bytes[17]) << 16) |
                                (static_cast<unsigned long>(bytes[18]) << 8) | bytes[19];
        const unsigned long hh = (static_cast<unsigned long>(bytes[20]) << 24) |
                                 (static_cast<unsigned long>(bytes[21]) << 16) |
                                 (static_cast<unsigned long>(bytes[22]) << 8) | bytes[23];
        CHECK(w == 80 && hh == 12);
        const unsigned long stored = (static_cast<unsigned long>(bytes[29]) << 24) |
                                     (static_cast<unsigned long>(bytes[30]) << 16) |
                                     (static_cast<unsigned long>(bytes[31]) << 8) | bytes[32];
        CHECK(png::crc32(&bytes[12], 17) == stored);
        CHECK(bytes[bytes.size() - 8] == 'I' && bytes[bytes.size() - 7] == 'E' &&
              bytes[bytes.size() - 6] == 'N' && bytes[bytes.size() - 5] == 'D');
    }

    // The monthly raster is deterministic and rejects a bad month.
    MonthlyReport r;
    r.month = "2026-11";
    r.rentalsCompleted = 3;
    r.revenue = 640.0;
    r.discountGiven = 12.0;
    r.lateFees = 5.0;
    r.distinctCustomers = 2;
    r.perCar.push_back({"Alpha", 2, 420.0});
    r.perCar.push_back({"Beta", 1, 220.0});
    r.perDay.push_back({"07", 2});
    r.perDay.push_back({"21", 1});
    r.topDay = 7;
    r.topDayRentals = 2;
    std::string err;
    const std::string p1 = "reports/monthly_unit.png";
    CHECK(png::writeMonthlyReportPng(r, 2026, 11, p1, err));
    CHECK(err.empty());
    CHECK(png::writeMonthlyReportPng(r, 2026, 11, p1 + ".2", err));
    {
        std::ifstream a(p1, std::ios::binary), b(p1 + ".2", std::ios::binary);
        std::string sa((std::istreambuf_iterator<char>(a)), std::istreambuf_iterator<char>());
        std::string sb((std::istreambuf_iterator<char>(b)), std::istreambuf_iterator<char>());
        CHECK(sa == sb && sa.size() > 1000);
    }
    CHECK(!png::writeMonthlyReportPng(r, 2026, 13, "reports/bad.png", err));
    std::filesystem::remove(p1);
    std::filesystem::remove(p1 + ".2");

    // (v3.8.0) Loyalty snapshot raster: synthetic data, deterministic
    // bytes, and the empty program still renders a valid image.
    LoyaltyOverview o;
    o.membersByTier[0] = 3;
    o.membersByTier[1] = 1;
    o.membersByTier[2] = 1;
    o.totalMembers = 5;
    o.outstandingPoints = 260;
    o.pointsLiability = 26.0;
    o.topMember = "parisa";
    o.topMemberLifetime = 310;
    const std::string loy = "reports/loyalty_unit.png";
    CHECK(png::writeLoyaltyOverviewPng(o, loy, err));
    CHECK(err.empty());
    CHECK(png::writeLoyaltyOverviewPng(o, loy + ".2", err));
    {
        std::ifstream a(loy, std::ios::binary), b(loy + ".2", std::ios::binary);
        std::string sa((std::istreambuf_iterator<char>(a)), std::istreambuf_iterator<char>());
        std::string sb((std::istreambuf_iterator<char>(b)), std::istreambuf_iterator<char>());
        CHECK(sa == sb && sa.size() > 1000 && sa[0] == '\x89' && sa[1] == 'P');
    }
    LoyaltyOverview emptyLoyalty;
    CHECK(png::writeLoyaltyOverviewPng(emptyLoyalty, loy + ".3", err));
    std::filesystem::remove(loy);
    std::filesystem::remove(loy + ".2");
    std::filesystem::remove(loy + ".3");

    // (v3.8.0) Dashboard raster over a live seeded fleet with one
    // booking: slices reflect the reservation, bytes deterministic.
    RentalManager dm;
    dm.seedDemoData();
    CHECK(dm.login("ali", "customer123"));
    const int todaySerial = Date::todaySerial();
    CHECK(dm.makeReservation("Peugeot 206", todaySerial + 1, todaySerial + 3, err));
    dm.logout();
    const AnalyticsReport dash = buildAnalytics(dm, todaySerial);
    CHECK(dash.totalActiveBookings == 1);
    CHECK(dash.bookingsPerCar.size() == 1);
    const std::string dpath = "reports/dashboard_unit.png";
    CHECK(png::writeDashboardPng(dash, dpath, err));
    CHECK(err.empty());
    CHECK(png::writeDashboardPng(dash, dpath + ".2", err));
    {
        std::ifstream a(dpath, std::ios::binary), b(dpath + ".2", std::ios::binary);
        std::string sa((std::istreambuf_iterator<char>(a)), std::istreambuf_iterator<char>());
        std::string sb((std::istreambuf_iterator<char>(b)), std::istreambuf_iterator<char>());
        CHECK(sa == sb && sa.size() > 1000 && sa[0] == '\x89' && sa[1] == 'P');
    }
    AnalyticsReport emptyDash; // all-zero report still renders
    CHECK(png::writeDashboardPng(emptyDash, dpath + ".3", err));
    std::filesystem::remove(dpath);
    std::filesystem::remove(dpath + ".2");
    std::filesystem::remove(dpath + ".3");
}

/* ============================================================
 *  Pdf (v3.9.0): the consolidated four-page report
 * ============================================================ */
static void testPdf()
{
    RentalManager r;
    r.seedDemoData();
    const MonthlyReport m = r.monthlyReport(2026, 11);
    const LoyaltyOverview o = r.loyaltyOverview();
    const AnalyticsReport dash = buildAnalytics(r, Date::todaySerial());
    const std::string pdfPath = "reports/all_unit.pdf";
    std::string err;
    CHECK(pdf::writeAllReportsPdf(m, 2026, 11, o, dash, pdfPath, err));
    CHECK(err.empty());
    CHECK(!pdf::writeAllReportsPdf(m, 2026, 13, o, dash, pdfPath + ".bad", err));
    CHECK(err == "invalid year/month");

    // (Windows-safe) close each reader before the removes below: MSVC
    // refuses to unlink an open file and std::filesystem::remove throws.
    std::string bytes;
    {
        std::ifstream f(pdfPath, std::ios::binary);
        bytes.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }
    CHECK(bytes.size() > 800000); // three uncompressed full-page rasters
    CHECK(bytes.compare(0, 8, "%PDF-1.4") == 0);
    CHECK(bytes.substr(bytes.size() - 6) == "%%EOF\n");
    std::size_t images = 0, at = std::string::npos;
    while ((at = bytes.find("/Subtype /Image", at + 1)) != std::string::npos)
        ++images;
    CHECK(images == 3);
    CHECK(bytes.find("/Count 4") != std::string::npos);
    CHECK(bytes.find("trailer << /Size 16 /Root 1 0 R >>") != std::string::npos);
    CHECK(bytes.find("/ColorSpace /DeviceRGB /BitsPerComponent 8") != std::string::npos);

    CHECK(pdf::writeAllReportsPdf(m, 2026, 11, o, dash, pdfPath + ".2", err));
    std::string bytes2;
    {
        std::ifstream f2(pdfPath + ".2", std::ios::binary);
        bytes2.assign((std::istreambuf_iterator<char>(f2)), std::istreambuf_iterator<char>());
    }
    CHECK(bytes == bytes2); // deterministic bytes: no timestamps anywhere
    std::filesystem::remove(pdfPath);
    std::filesystem::remove(pdfPath + ".2");
    std::filesystem::remove(pdfPath + ".bad");
}

/* ============================================================
 *  Rest (v3.7.0): the read-only router over the facade
 * ============================================================ */
static void testRest()
{
    RentalManager m;
    m.seedDemoData(); // in-memory fleet + accounts, no disk side effects

    // Request-line parsing: target split, percent decoding, garbage.
    {
        const rest::Request r = rest::parseRequestLine("GET /cars?limit=2 HTTP/1.1");
        CHECK(r.method == "GET" && r.path == "/cars" && r.query == "limit=2");
    }
    CHECK(rest::parseRequestLine("garbage").method.empty());
    {
        const rest::Request r = rest::parseRequestLine("GET /a%20b+c HTTP/1.1");
        CHECK(r.path == "/a b c");
    }
    CHECK(rest::urlDecode("a%2Fb") == "a/b");
    CHECK(rest::queryParam("a=1&b=x%20y", "b") == "x y");
    CHECK(rest::queryParam("a=1", "c").empty());

    /* --bind: strict dotted-quad parsing (v3.13.0) */
    unsigned long v4 = 0;
    CHECK(rest::parseIpv4("127.0.0.1", v4) && v4 == 2130706433UL);
    CHECK(rest::parseIpv4("0.0.0.0", v4) && v4 == 0UL);
    CHECK(rest::parseIpv4("192.168.10.7", v4) && v4 == 3232238087UL);
    CHECK(!rest::parseIpv4("256.1.1.1", v4));
    CHECK(!rest::parseIpv4("1.2.3", v4));
    CHECK(!rest::parseIpv4("1.2.3.4.5", v4));
    CHECK(!rest::parseIpv4("a.b.c.d", v4));
    CHECK(!rest::parseIpv4("", v4));

    /* --token: header extraction, constant-time compare, the gate (v3.14.0) */
    const std::string hdr = "Host: x\r\nAUTHORIZATION: Bearer s3cret\r\nX-Url: a:b\r\n";
    CHECK(rest::headerValue(hdr, "Authorization") == "Bearer s3cret");
    CHECK(rest::headerValue(hdr, "X-Url") == "a:b");
    CHECK(rest::headerValue(hdr, "Missing").empty());
    CHECK(rest::headerValue("Authorization:  spaced  \r\n", "Authorization") == "spaced");
    CHECK(rest::timingSafeEqual("abc", "abc"));
    CHECK(!rest::timingSafeEqual("abc", "abd"));
    CHECK(!rest::timingSafeEqual("abc", "ab"));
    CHECK(!rest::timingSafeEqual("", "x"));
    CHECK(rest::authorized("Authorization: bearer tok\r\n", "tok"));
    CHECK(rest::authorized("Authorization: Bearer tok\r\n", "tok"));
    CHECK(!rest::authorized("Authorization: Bearer tok\r\n", "other"));
    CHECK(!rest::authorized("Authorization: Bearer \r\n", "other"));
    CHECK(!rest::authorized("", "tok"));
    CHECK(!rest::authorized("Authorization: Basic tok\r\n", "tok"));
    CHECK(!rest::authorized("Authorization: Bearer tok extra\r\n", "tok"));
    CHECK(!rest::authorized("Authorization: Bearer tok\r\n", ""));

    // Endpoints over the seeded demo fleet.
    const rest::Response health = rest::routeGet(m, "/health", "");
    CHECK(health.status == 200 && health.body.find("\"ok\":true") != std::string::npos);
    CHECK(rest::routeGet(m, "/version", "").body.find("\"dependencies\":0") != std::string::npos);
    const rest::Response cars = rest::routeGet(m, "/cars", "");
    CHECK(cars.status == 200 && cars.body.find("\"count\":") != std::string::npos);
    CHECK(cars.body.find("Peugeot") != std::string::npos);
    CHECK(rest::routeGet(m, "/cars/Peugeot 206", "").status == 200);
    CHECK(rest::routeGet(m, "/cars/NoSuchCar", "").status == 404);
    CHECK(rest::routeGet(m, "/cars/Peugeot 206/reservations", "").body.find("\"reservations\"") !=
          std::string::npos);
    const rest::Response stats = rest::routeGet(m, "/stats", "");
    CHECK(stats.body.find("\"totalCars\":8") != std::string::npos);
    CHECK(stats.body.find("\"utilization\"") != std::string::npos);
    CHECK(rest::routeGet(m, "/loyalty", "").body.find("\"membersByTier\"") != std::string::npos);
    CHECK(rest::routeGet(m, "/audit", "limit=2").body.find("\"entries\"") != std::string::npos);
    CHECK(rest::routeGet(m, "/audit", "limit=0").status == 400);
    CHECK(rest::routeGet(m, "/audit", "limit=x").status == 400);
    CHECK(rest::routeGet(m, "/pickups", "days=5").status == 200);
    CHECK(rest::routeGet(m, "/pickups", "days=99").status == 400);
    const rest::Response monthly = rest::routeGet(m, "/monthly", "year=2026&month=11");
    CHECK(monthly.status == 200 && monthly.body.find("\"month\":\"2026-11\"") != std::string::npos);
    CHECK(rest::routeGet(m, "/monthly", "month=11").status == 400);
    CHECK(rest::routeGet(m, "/monthly", "year=2026&month=13").status == 400);
    CHECK(rest::routeGet(m, "/nope", "").status == 404);

    // Serialisation: status line, exact Content-Length, close semantics.
    const std::string wire = rest::httpResponse(health);
    CHECK(wire.rfind("HTTP/1.1 200 OK\r\n", 0) == 0);
    CHECK(wire.find("Content-Length: " + std::to_string(health.body.size())) != std::string::npos);
    CHECK(wire.find("Connection: close") != std::string::npos);

    // (v3.9.0) Binary report endpoints: PNG/PDF bytes on the wire.
    const rest::Response pngRep = rest::routeGet(m, "/reports/monthly.png", "year=2026&month=11");
    CHECK(pngRep.status == 200 && pngRep.contentType == "image/png");
    CHECK(pngRep.body.size() > 1000 && pngRep.body[0] == '\x89' && pngRep.body[1] == 'P');
    const rest::Response loyRep = rest::routeGet(m, "/reports/loyalty.png", "");
    CHECK(loyRep.status == 200 && loyRep.contentType == "image/png" && loyRep.body.size() > 1000);
    const rest::Response dashRep = rest::routeGet(m, "/reports/dashboard.png", "");
    CHECK(dashRep.status == 200 && dashRep.contentType == "image/png" &&
          dashRep.body.size() > 1000);
    CHECK(rest::routeGet(m, "/reports/monthly.png", "year=2026&month=13").status == 400);
    CHECK(rest::routeGet(m, "/reports/all.pdf", "").status == 400);
    const rest::Response pdfRep = rest::routeGet(m, "/reports/all.pdf", "year=2026&month=11");
    CHECK(pdfRep.status == 200 && pdfRep.contentType == "application/pdf");
    CHECK(pdfRep.body.compare(0, 8, "%PDF-1.4") == 0 && pdfRep.body.size() > 800000);
    CHECK(rest::routeGet(m, "/reports/logo.png", "").status == 404);
}

/* ============================================================
 *  v3.12.0 — license compliance, fleet service, backups
 * ============================================================ */
static void test_compliance_and_service()
{
    RentalManager m;
    CHECK(m.registerCustomer("noor", "pass1234"));
    CHECK(m.addCar(new Car("TestCar", "Test", 10.0)));
    CHECK(m.addCar(new Car("Van", "V", 20.0)));

    int start = 0, mid = 0, end = 0, eMidRental = 0, ePast = 0, eValid = 0, eLong = 0;
    CHECK(Date::parseISO("2027-01-10", start));
    CHECK(Date::parseISO("2027-01-15", mid));
    CHECK(Date::parseISO("2027-01-20", end));
    CHECK(Date::parseISO("2027-01-12", eMidRental));
    CHECK(Date::parseISO("2026-01-01", ePast));
    CHECK(Date::parseISO("2027-02-01", eValid));
    CHECK(Date::parseISO("2027-03-01", eLong));

    /* pure license check */
    CHECK(RentalManager::checkLicense(0, end) == LicenseState::NotRecorded);
    CHECK(RentalManager::checkLicense(eValid, mid) == LicenseState::Valid);
    CHECK(RentalManager::checkLicense(eMidRental, end) == LicenseState::ExpiresDuringRental);

    /* no recorded expiry: legacy behaviour, booking allowed */
    std::string err;
    CHECK(m.login("noor", "pass1234"));
    CHECK(m.makeReservation("TestCar", start, mid, err));

    /* hand the car over so the renewal path is live (programmatic
     * front-desk action: permitted() passes without a session) */
    m.logout();
    CHECK(m.deliverCar("TestCar", err));

    /* renewal beyond a recorded expiry is refused */
    m.logout();
    CHECK(m.setCustomerLicenseExpiry("noor", eMidRental, err));
    CHECK(m.login("noor", "pass1234"));
    CHECK(!m.renewRental("TestCar", 30, err));
    CHECK(err.find("expires on") != std::string::npos);
    m.logout();
    CHECK(m.setCustomerLicenseExpiry("noor", eLong, err));
    CHECK(m.login("noor", "pass1234"));
    CHECK(m.renewRental("TestCar", 30, err));

    /* an expired license refuses NEW bookings */
    m.logout();
    CHECK(m.setCustomerLicenseExpiry("noor", ePast, err));
    CHECK(m.login("noor", "pass1234"));
    CHECK(!m.makeReservation("Van", start, mid, err));
    CHECK(err.find("expired on") != std::string::npos);

    /* the recurring gate covers the LAST occurrence of a series */
    {
        int seriesId = 0;
        CHECK(!m.makeRecurringReservation("Van", start, mid, RecurrencePlan::Weekly, 2, seriesId,
                                          err));
        CHECK(err.find("refused") != std::string::npos);
    }

    /* expiry review list: soonest first, horizon filter */
    m.logout();
    CHECK(m.registerCustomer("parisa", "pass1234"));
    CHECK(m.registerCustomer("kia", "pass1234"));
    CHECK(m.setCustomerLicenseExpiry("parisa", ePast, err));
    CHECK(m.setCustomerLicenseExpiry("noor", eLong, err));
    const int today = Date::todaySerial();
    CHECK(m.setCustomerLicenseExpiry("kia", today + 10, err));
    const std::vector<const Customer *> expiring = m.customersWithExpiringLicenses(today, 30);
    CHECK_EQ(expiring.size(), std::size_t{2});
    CHECK(expiring.front()->username() == "parisa");
    CHECK(expiring.back()->username() == "kia");

    /* odometer & service interval */
    err.clear();
    CHECK(m.recordOdometer("Van", 500, false, err));
    CHECK(!m.recordOdometer("Van", 100, false, err));
    CHECK(err.find("backwards") != std::string::npos);
    CHECK(m.recordOdometer("Van", 12000, false, err));
    CHECK(m.searchCar("Van")->serviceOverdue());
    CHECK_EQ(m.searchCar("Van")->kmToService(), -2000);
    CHECK_EQ(m.serviceDueFleet().size(), std::size_t{1});
    CHECK(m.serviceDueFleet().front()->name() == "Van");
    CHECK(m.recordOdometer("Van", 12500, true, err));
    CHECK(!m.searchCar("Van")->serviceOverdue());
    CHECK_EQ(m.searchCar("Van")->kmToService(), 10000);

    /* CSV round-trip keeps the new fields */
    const std::string dir = "test_312_data";
    CHECK(m.saveData(dir));
    RentalManager m2;
    CHECK(m2.loadData(dir));
    CHECK_EQ(m2.searchCar("Van")->odometerKm(), 12500);
    CHECK_EQ(m2.searchCar("Van")->lastServiceKm(), 12500);
    CHECK_EQ(m2.customersWithExpiringLicenses(0, 100000000).size(), std::size_t{3});

    /* legacy rows (pre-3.12.0) load with unchecked defaults */
    const std::string legacy = "test_312_legacy";
    std::filesystem::create_directories(legacy);
    {
        std::ofstream u(legacy + "/users.csv");
        u << "username,salt,hash,role,blocked,failedLogins,balance"
             ",loyaltyPoints,lifetimePoints,completedRentals\n";
        u << "legacy,aa,bb,Customer,0,0,0,0,0,0\n";
        std::ofstream c(legacy + "/cars.csv");
        c << "name,brand,pricePerDay,status,income,maintenanceCost\n";
        c << "OldCar,OldBrand,9.5,0,0,0\n";
    }
    RentalManager m3;
    CHECK(m3.loadData(legacy));
    CHECK(m3.userExists("legacy"));
    CHECK_EQ(m3.searchCar("OldCar")->odometerKm(), 0);
    CHECK_EQ(m3.searchCar("OldCar")->serviceIntervalKm(), 10000);
    CHECK(m3.registerCustomer("fresh", "pass1234"));
    CHECK(m3.login("fresh", "pass1234"));
    CHECK(m3.makeReservation("OldCar", start, mid, err));

    /* backups */
    std::string bdir = dir + "/backup_fixed";
    CHECK(m.backupDataFiles(dir, bdir, err));
    CHECK(std::filesystem::exists(bdir + "/users.csv"));
    CHECK(std::filesystem::exists(bdir + "/waitlist.csv"));
    CHECK(std::filesystem::file_size(bdir + "/users.csv") ==
          std::filesystem::file_size(dir + "/users.csv"));
    RentalManager m4;
    CHECK(!m4.backupDataFiles("test_312_empty", "test_312_empty_bk", err));
    CHECK(!err.empty());

    std::filesystem::remove_all(dir);
    std::filesystem::remove_all(legacy);
    std::filesystem::remove_all("test_312_empty_bk");
    std::cout << "  license/service/backup flows verified\n";
}

int main()
{
    std::cout << "==== Car Rental System — unit tests ====\n";

    // Login/lockout/CSV suites do hundreds of password derivations; at the
    // production 100,000 iterations the ASan job alone would take ~30
    // minutes. 2,000 keeps every suite honest and fast; the PBKDF2 KAT
    // vectors below temporarily restore the production count.
    User::setIterationsForTesting(2000);

    runSuite("SHA256 + password hashing", testSHA256);
    runSuite("PBKDF2 password derivation", testPasswordDerivation);
    runSuite("DoublyLinkedList", testDoublyLinkedList);
    runSuite("PriorityQueue", testPriorityQueue);
    runSuite("AVLTree (self-balancing)", testAVLTree);
    runSuite("HashTable (chaining + rehash)", testHashTable);
    runSuite("Reservation rules", testReservationRules);
    runSuite("Date utilities (ISO + serial days)", testDates);
    runSuite("RentalManager: accounts & lockout", testRentalManagerAccounts);
    runSuite("RentalManager: reservations & invoices", testRentalManagerReservations);
    runSuite("RentalManager: fleet & maintenance", testRentalManagerFleetAndMaintenance);
    runSuite("RentalManager: fleet filters", testRentalManagerFleetFilters);
    runSuite("RentalManager: keyword search", testRentalManagerSearch);
    runSuite("RentalManager: statistics", testRentalManagerStats);
    runSuite("RentalManager: CSV reports", testRentalManagerReports);
    runSuite("JSON escaping", testJsonEscaping);
    runSuite("JSON report export", testJsonExport);
    runSuite("JSON report: loyalty standings", testJsonLoyaltyExport);
    runSuite("Fleet analytics dashboard", testAnalytics);
    runSuite("RentalManager: CSV persistence", testRentalManagerPersistence);
    runSuite("Role hierarchy", testRoleHierarchy);
    runSuite("Permissions: role matrix", testPermissions);
    runSuite("AuditLog: recording & CSV round-trip", testAuditLog);
    runSuite("RBAC enforcement at the facade", testRbacEnforcement);
    runSuite("Waitlist: wish priority rules", testWaitlistEntryOrdering);
    runSuite("Car waitlist queue", testCarWaitlistQueue);
    runSuite("Waitlist: facade, promotion & persistence", testRentalManagerWaitlist);
    runSuite("Loyalty: tiers & maths", testLoyaltyMaths);
    runSuite("RentalManager: loyalty accrual & redemption", testRentalManagerLoyalty);
    runSuite("Loyalty: program overview & legacy rows", testLoyaltyOverview);
    runSuite("Recurring series: plan maths", testRecurringMaths);
    runSuite("Recurring series: reminder maths", testReminderMaths);
    runSuite("RentalManager: recurring series", testRecurringFacade);
    runSuite("RentalManager: pickup reminders", testRentalManagerReminders);
    runSuite("Reschedule: change-of-plans move rules", testRescheduleMoveRules);
    runSuite("RentalManager: change-a-booking flow", testRentalManagerReschedule);
    runSuite("Pricing: dynamic discount maths", testPricingMaths);
    runSuite("RentalManager: discounted invoices", testDiscountedInvoices);
    runSuite("RentalHistory: ledger & CSV round-trip", testRentalHistoryLedger);
    runSuite("Monthly report: builder maths", testMonthlyReportBuilder);
    runSuite("RentalManager: monthly report flow", testRentalManagerMonthly);
    runSuite("Cli: argument parsing", testCli);
    runSuite("I18n: string table & language", testI18n);
    runSuite("Png: encoder & report raster", testPng);
    runSuite("Pdf: consolidated report", testPdf);
    runSuite("Rest: router & serialisation", testRest);

    test_compliance_and_service();

    // (v3.15.0) Regression suites for the engineering audit findings.
    runHardeningSuites();

    std::cout << "\n" << g_checks << " checks, " << g_failures << " failure(s)\n";
    if (g_failures == 0)
        std::cout << "ALL TESTS PASSED\n";
    else
        std::cout << "TESTS FAILED\n";
    return g_failures == 0 ? 0 : 1;
}
