/**
 * ============================================================
 *  Rest — router + hand-rolled HTTP server (implementation)
 * ============================================================
 *  The router builds JSON with the same jsonEscape() the report
 *  writer uses, so a car named `a"b` cannot break a payload. The
 *  socket loop is deliberately boring: accept, read one request,
 *  answer, close — one connection at a time is plenty for a
 *  local dashboard.
 * ============================================================
 */
#include "RestServer.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <thread>

#include "Analytics.h" // NamedCount
#include "AuditLog.h"  // AuditEntry
#include "Car.h"
#include "Csv.h" // strict integer parsing of query values
#include "Date.h"
#include "JsonExport.h" // jsonEscape
#include "Loyalty.h"    // LoyaltyOverview, tier names
#include "MonthlyReport.h"
#include "Pdf.h" // consolidated report bytes
#include "Png.h" // Canvas, render*, encodePng
#include "RentalManager.h"
#include "SHA256.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#else
#ifndef __EMSCRIPTEN__
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif
#endif

namespace rest
{

namespace
{

std::string num(double value)
{
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2) << value;
    return oss.str();
}

std::string jstr(const std::string &value)
{
    return "\"" + jsonEscape(value) + "\"";
}

Response json(int status, const std::string &body)
{
    Response r;
    r.status = status;
    r.body = body;
    return r;
}

Response errorJson(int status, const std::string &message)
{
    return json(status, "{\"error\":" + jstr(message) + "}");
}

const char *statusText(int status)
{
    switch (status)
    {
    case 200:
        return "OK";
    case 400:
        return "Bad Request";
    case 401:
        return "Unauthorized";
    case 403:
        return "Forbidden";
    case 404:
        return "Not Found";
    case 405:
        return "Method Not Allowed";
    case 408:
        return "Request Timeout";
    case 431:
        return "Request Header Fields Too Large";
    case 500:
        return "Internal Server Error";
    default:
        return status < 400 ? "OK" : "Error";
    }
}

/// Strict query integer: the whole value must be a number ("1e3" and
/// "12abc" used to be read as 1 and 12 by std::stoi).
bool queryInt(const std::string &text, int &out)
{
    return csv::parseInt(text, out);
}

} // namespace

/* ---------------- request parsing ---------------- */

Request parseRequestLine(const std::string &line)
{
    Request r;
    std::istringstream in(line);
    std::string target, version;
    if (!(in >> r.method >> target >> version))
        return Request(); // empty method = malformed
    const std::size_t q = target.find('?');
    if (q == std::string::npos)
    {
        r.path = urlDecode(target);
    }
    else
    {
        r.path = urlDecode(target.substr(0, q));
        r.query = target.substr(q + 1);
    }
    if (r.path.empty() || r.path[0] != '/')
        return Request();
    return r;
}

std::string urlDecode(const std::string &text)
{
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] == '%' && i + 2 < text.size())
        {
            const std::string hex = text.substr(i + 1, 2);
            const char *digits = "0123456789abcdefABCDEF";
            if (hex.size() == 2 && hex.find_first_not_of(digits) == std::string::npos)
            {
                out.push_back(static_cast<char>(std::stoi(hex, nullptr, 16)));
                i += 2;
                continue;
            }
        }
        out.push_back(text[i] == '+' ? ' ' : text[i]);
    }
    return out;
}

std::string queryParam(const std::string &query, const std::string &key)
{
    std::size_t start = 0;
    while (start <= query.size())
    {
        const std::size_t amp = query.find('&', start);
        const std::string pair =
            query.substr(start, amp == std::string::npos ? std::string::npos : amp - start);
        const std::size_t eq = pair.find('=');
        if (eq != std::string::npos && pair.substr(0, eq) == key)
            return urlDecode(pair.substr(eq + 1));
        if (amp == std::string::npos)
            break;
        start = amp + 1;
    }
    return "";
}

/* ---------------- endpoints ---------------- */

Response routeGet(const RentalManager &manager, const std::string &path, const std::string &query)
{
    if (path == "/health")
        return json(200, "{\"ok\":true,\"service\":\"car-rental\",\"live\":true}");

    if (path == "/version")
        return json(200, "{\"name\":\"Car Rental Management System\",\"c++\":\"C++17\","
                         "\"dependencies\":0}");

    if (path == "/cars")
    {
        std::ostringstream oss;
        oss << "{\"count\":";
        std::size_t count = 0;
        std::ostringstream cars;
        manager.forEachCarSorted(
            [&](const Car *car)
            {
                if (count++)
                    cars << ",";
                cars << "{\"name\":" << jstr(car->name()) << ",\"brand\":" << jstr(car->brand())
                     << ",\"pricePerDay\":" << num(car->pricePerDay())
                     << ",\"status\":" << jstr(toString(car->status()))
                     << ",\"reservations\":" << car->reservationCount()
                     << ",\"waitlisted\":" << car->waitlistCount()
                     << ",\"netRevenue\":" << num(car->netRevenue()) << "}";
            });
        oss << count << ",\"cars\":[" << cars.str() << "]}";
        return json(200, oss.str());
    }

    // /cars/{name} and /cars/{name}/reservations
    if (path.rfind("/cars/", 0) == 0 && path.size() > 6)
    {
        std::string rest = path.substr(6);
        const bool wantReservations =
            rest.size() > 13 && rest.substr(rest.size() - 13) == "/reservations";
        std::string name = wantReservations ? rest.substr(0, rest.size() - 13) : rest;
        const Car *car = manager.findCar(name);
        if (car == nullptr)
            return errorJson(404, "car not found");
        if (wantReservations)
        {
            std::ostringstream oss;
            oss << "{\"car\":" << jstr(car->name()) << ",\"count\":" << car->reservationCount()
                << ",\"reservations\":[";
            bool first = true;
            car->forEachReservation(
                [&](const Reservation *r)
                {
                    if (!first)
                        oss << ",";
                    first = false;
                    oss << "{\"id\":" << r->id()
                        << ",\"start\":" << jstr(Date::toISO(r->startDate()))
                        << ",\"end\":" << jstr(Date::toISO(r->endDate()))
                        << ",\"days\":" << r->durationDays() << ",\"seriesId\":" << r->seriesId()
                        << "}";
                });
            oss << "]}";
            return json(200, oss.str());
        }
        std::ostringstream oss;
        oss << "{\"name\":" << jstr(car->name()) << ",\"brand\":" << jstr(car->brand())
            << ",\"pricePerDay\":" << num(car->pricePerDay())
            << ",\"status\":" << jstr(toString(car->status()))
            << ",\"reservations\":" << car->reservationCount()
            << ",\"waitlisted\":" << car->waitlistCount()
            << ",\"totalIncome\":" << num(car->totalIncome())
            << ",\"maintenanceCost\":" << num(car->maintenanceCost())
            << ",\"netRevenue\":" << num(car->netRevenue()) << "}";
        return json(200, oss.str());
    }

    if (path == "/stats")
    {
        const FleetStats s = manager.computeStats();
        std::ostringstream oss;
        oss << "{\"totalCars\":" << s.totalCars << ",\"availableCars\":" << s.availableCars
            << ",\"reservedCars\":" << s.reservedCars << ",\"rentedCars\":" << s.rentedCars
            << ",\"maintenanceCars\":" << s.maintenanceCars
            << ",\"activeBookings\":" << s.activeBookings
            << ",\"waitlistedCustomers\":" << manager.totalWaitlisted()
            << ",\"utilization\":" << s.utilization << ",\"grossIncome\":" << num(s.grossIncome)
            << ",\"maintenanceSpend\":" << num(s.maintenanceSpend)
            << ",\"netRevenue\":" << num(s.netRevenue) << ",\"topEarner\":" << jstr(s.topEarner)
            << "}";
        return json(200, oss.str());
    }

    if (path == "/loyalty")
    {
        const LoyaltyOverview o = manager.loyaltyOverview();
        std::ostringstream oss;
        oss << "{\"totalMembers\":" << o.totalMembers
            << ",\"outstandingPoints\":" << o.outstandingPoints
            << ",\"pointsLiability\":" << num(o.pointsLiability)
            << ",\"membersByTier\":{\"Bronze\":" << o.membersByTier[0]
            << ",\"Silver\":" << o.membersByTier[1] << ",\"Gold\":" << o.membersByTier[2]
            << ",\"Platinum\":" << o.membersByTier[3] << "}"
            << ",\"topMember\":" << jstr(o.topMember)
            << ",\"topMemberLifetime\":" << o.topMemberLifetime << "}";
        return json(200, oss.str());
    }

    if (path == "/audit")
    {
        int limit = 50;
        const std::string want = queryParam(query, "limit");
        if (!want.empty() && !queryInt(want, limit))
            return errorJson(400, "limit must be an integer");
        if (limit < 1 || limit > 500)
            return errorJson(400, "limit must be between 1 and 500");
        const std::vector<AuditEntry> tail =
            manager.auditLog().recent(static_cast<std::size_t>(limit));
        std::ostringstream oss;
        oss << "{\"count\":" << tail.size() << ",\"entries\":[";
        for (std::size_t i = 0; i < tail.size(); ++i)
        {
            if (i)
                oss << ",";
            oss << "{\"date\":" << jstr(tail[i].date) << ",\"actor\":" << jstr(tail[i].actor)
                << ",\"action\":" << jstr(tail[i].action) << ",\"detail\":" << jstr(tail[i].detail)
                << "}";
        }
        oss << "]}";
        return json(200, oss.str());
    }

    if (path == "/pickups")
    {
        int days = 7;
        const std::string want = queryParam(query, "days");
        if (!want.empty() && !queryInt(want, days))
            return errorJson(400, "days must be an integer");
        if (days < 1 || days > 30)
            return errorJson(400, "days must be between 1 and 30");
        // (v3.15.0) The fleet-wide desk view. The customer-only view this
        // used before needs a logged-in customer, which a server never
        // has - the endpoint always answered an empty list.
        const std::vector<PickupReminder> pickups =
            manager.upcomingPickupsFleet(days, Date::todaySerial());
        std::ostringstream oss;
        oss << "{\"days\":" << days << ",\"count\":" << pickups.size() << ",\"pickups\":[";
        for (std::size_t i = 0; i < pickups.size(); ++i)
        {
            if (i)
                oss << ",";
            oss << "{\"id\":" << pickups[i].reservationId << ",\"car\":" << jstr(pickups[i].carName)
                << ",\"start\":" << jstr(Date::toISO(pickups[i].start))
                << ",\"daysAway\":" << pickups[i].daysAway
                << ",\"seriesId\":" << pickups[i].seriesId << "}";
        }
        oss << "]}";
        return json(200, oss.str());
    }

    if (path == "/monthly")
    {
        const std::string yearText = queryParam(query, "year");
        const std::string monthText = queryParam(query, "month");
        if (yearText.empty() || monthText.empty())
            return errorJson(400, "year and month are required");
        int year = 0, month = 0;
        if (!queryInt(yearText, year) || !queryInt(monthText, month))
            return errorJson(400, "year and month must be integers");
        if (month < 1 || month > 12 || year < 1)
            return errorJson(400, "month must be 1..12 and year positive");
        const MonthlyReport r = manager.monthlyReport(year, month);
        std::ostringstream oss;
        oss << "{\"month\":" << jstr(r.month) << ",\"rentalsCompleted\":" << r.rentalsCompleted
            << ",\"revenue\":" << num(r.revenue) << ",\"discountGiven\":" << num(r.discountGiven)
            << ",\"lateFees\":" << num(r.lateFees)
            << ",\"distinctCustomers\":" << r.distinctCustomers << ",\"topDay\":" << r.topDay
            << ",\"topDayRentals\":" << r.topDayRentals << ",\"perCar\":[";
        for (std::size_t i = 0; i < r.perCar.size(); ++i)
        {
            if (i)
                oss << ",";
            oss << "{\"name\":" << jstr(r.perCar[i].name) << ",\"rentals\":" << r.perCar[i].rentals
                << ",\"revenue\":" << num(r.perCar[i].revenue) << "}";
        }
        oss << "],\"perDay\":[";
        for (std::size_t i = 0; i < r.perDay.size(); ++i)
        {
            if (i)
                oss << ",";
            oss << "{\"day\":" << jstr(r.perDay[i].label) << ",\"count\":" << r.perDay[i].count
                << "}";
        }
        oss << "]}";
        return json(200, oss.str());
    }

    // (v3.9.0) Binary report endpoints: the very renderers the TUI
    // and the consolidated PDF use, served straight from memory.
    if (path == "/reports/monthly.png" || path == "/reports/all.pdf")
    {
        const std::string yearText = queryParam(query, "year");
        const std::string monthText = queryParam(query, "month");
        if (yearText.empty() || monthText.empty())
            return errorJson(400, "year and month are required");
        int year = 0, month = 0;
        if (!queryInt(yearText, year) || !queryInt(monthText, month))
            return errorJson(400, "year and month must be integers");
        if (month < 1 || month > 12 || year < 1)
            return errorJson(400, "month must be 1..12 and year positive");
        const MonthlyReport r = manager.monthlyReport(year, month);
        std::string err;
        if (path == "/reports/monthly.png")
        {
            png::Canvas cv(1, 1);
            png::renderMonthlyReport(r, year, month, cv, err);
            const std::vector<unsigned char> bytes = png::encodePng(cv);
            Response resp;
            resp.contentType = "image/png";
            resp.body.assign(bytes.begin(), bytes.end());
            return resp;
        }
        std::string bytes;
        pdf::buildAllReportsPdf(r, year, month, manager.loyaltyOverview(),
                                buildAnalytics(manager, Date::todaySerial()), bytes, err);
        Response resp;
        resp.contentType = "application/pdf";
        resp.body = bytes;
        return resp;
    }

    if (path == "/reports/loyalty.png" || path == "/reports/dashboard.png")
    {
        png::Canvas cv(1, 1);
        std::string err;
        if (path == "/reports/loyalty.png")
            png::renderLoyaltyOverview(manager.loyaltyOverview(), cv, err);
        else
            png::renderDashboard(buildAnalytics(manager, Date::todaySerial()), cv, err);
        const std::vector<unsigned char> bytes = png::encodePng(cv);
        Response resp;
        resp.contentType = "image/png";
        resp.body.assign(bytes.begin(), bytes.end());
        return resp;
    }

    return errorJson(404, "unknown endpoint");
}

std::string httpResponse(const Response &response)
{
    std::ostringstream oss;
    oss << "HTTP/1.1 " << response.status << " " << statusText(response.status)
        << "\r\nContent-Type: " << response.contentType;
    if (response.status == 401) // RFC 7235 challenge for the auth gate
        oss << "\r\nWWW-Authenticate: Bearer";
    if (response.status == 405) // RFC 9110: name the methods that work
        oss << "\r\nAllow: GET";
    // (v3.15.0) Responses carry business and audit data: never cache
    // them, and never let a browser sniff them into something else.
    oss << "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff"
        << "\r\nContent-Length: " << response.body.size() << "\r\nConnection: close\r\n\r\n"
        << response.body;
    return oss.str();
}

/* ---------------- socket loop ---------------- */

bool parseIpv4(const std::string &text, unsigned long &hostOrderOut)
{
    unsigned long value = 0;
    int octets = 0;
    std::size_t i = 0;
    while (i < text.size())
    {
        unsigned long octet = 0;
        int digits = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9')
        {
            octet = octet * 10 + static_cast<unsigned long>(text[i] - '0');
            if (octet > 255)
                return false;
            ++digits;
            ++i;
        }
        if (digits == 0 || digits > 3)
            return false;
        value = value * 256 + octet;
        ++octets;
        if (octets < 4)
        {
            if (i >= text.size() || text[i] != '.')
                return false;
            ++i;
        }
    }
    if (octets != 4)
        return false;
    hostOrderOut = value;
    return true;
}

std::string headerValue(const std::string &headers, const std::string &name)
{
    std::size_t lineStart = 0;
    while (lineStart < headers.size())
    {
        const std::size_t lineEnd = headers.find('\n', lineStart);
        const std::size_t lineLen =
            (lineEnd == std::string::npos ? headers.size() : lineEnd) - lineStart;
        std::string line = headers.substr(lineStart, lineLen);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.pop_back();
        if (line.size() > name.size() + 1 && line[name.size()] == ':')
        {
            bool match = true;
            for (std::size_t i = 0; i < name.size() && match; ++i)
                match = std::tolower(static_cast<unsigned char>(line[i])) ==
                        std::tolower(static_cast<unsigned char>(name[i]));
            if (match)
            {
                std::size_t v = name.size() + 1;
                while (v < line.size() && line[v] == ' ')
                    ++v;
                return line.substr(v);
            }
        }
        if (lineEnd == std::string::npos)
            break;
        lineStart = lineEnd + 1;
    }
    return "";
}

bool timingSafeEqual(const std::string &a, const std::string &b)
{
    return constantTimeEquals(a, b); // one implementation, shared with passwords
}

bool authorized(const std::string &headers, const std::string &expectedToken)
{
    if (expectedToken.empty())
        return false;
    std::string value = headerValue(headers, "Authorization");
    if (value.size() < 7)
        return false;
    for (int i = 0; i < 7; ++i) // scheme is case-insensitive (RFC 7235)
        if (std::tolower(static_cast<unsigned char>(value[i])) !=
            std::tolower(static_cast<unsigned char>("Bearer "[i])))
            return false;
    std::size_t t = 7;
    while (t < value.size() && value[t] == ' ')
        ++t;
    return timingSafeEqual(value.substr(t), expectedToken);
}

bool isLoopback(unsigned long hostOrder)
{
    return (hostOrder >> 24) == 127UL;
}

bool hostAllowed(const std::string &hostHeader)
{
    if (hostHeader.empty())
        return true; // HTTP/1.0 clients send no Host - nothing to rebind
    std::string host;
    for (const char c : hostHeader)
        host += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::string name;
    if (host.front() == '[') // IPv6 literal, optional :port after ']'
    {
        const std::size_t close = host.find(']');
        if (close == std::string::npos)
            return false;
        name = host.substr(0, close + 1);
    }
    else
    {
        const std::size_t colon = host.rfind(':');
        name = colon == std::string::npos ? host : host.substr(0, colon);
    }
    if (name == "localhost" || name == "[::1]")
        return true;
    unsigned long address = 0;
    return parseIpv4(name, address) && isLoopback(address);
}

std::string sanitizeForLog(const std::string &text)
{
    std::string out;
    out.reserve(text.size() < 200 ? text.size() : 200);
    for (const char c : text)
    {
        if (out.size() >= 200)
        {
            out += "...";
            break;
        }
        const auto u = static_cast<unsigned char>(c);
        out += (u < 0x20 || u == 0x7F) ? '?' : c;
    }
    return out;
}

namespace
{

#ifndef __EMSCRIPTEN__
#ifdef _WIN32
using socket_t = SOCKET;
const socket_t kInvalidSocket = INVALID_SOCKET;
#define CLOSESOCK closesocket
#else
using socket_t = int;
const socket_t kInvalidSocket = -1;
#define CLOSESOCK ::close
#endif

#ifdef MSG_NOSIGNAL
const int kSendFlags = MSG_NOSIGNAL; // Linux: a vanished peer is EPIPE, not SIGPIPE
#else
const int kSendFlags = 0;
#endif

// The server handles one connection at a time (a local, read-only
// dashboard API; put a reverse proxy in front of anything exposed), so
// these bound how long a single slow or silent client can hold it.
constexpr int kRecvTimeoutSeconds = 2;     // per recv call
constexpr int kSendTimeoutSeconds = 5;     // per send call
constexpr int kRequestDeadlineSeconds = 5; // whole header block
constexpr std::size_t kMaxRequestBytes = 8192;

#ifndef _WIN32
volatile std::sig_atomic_t g_stopRequested = 0;
extern "C" void onStopSignal(int)
{
    g_stopRequested = 1;
}
#endif

/// Per-connection timeouts: one idle client used to block the
/// single-threaded server for everyone, forever.
void setTimeouts(socket_t s)
{
#ifdef _WIN32
    const DWORD recvMs = kRecvTimeoutSeconds * 1000;
    const DWORD sendMs = kSendTimeoutSeconds * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&recvMs), sizeof recvMs);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char *>(&sendMs), sizeof sendMs);
#else
    timeval recvTv{};
    recvTv.tv_sec = kRecvTimeoutSeconds;
    timeval sendTv{};
    sendTv.tv_sec = kSendTimeoutSeconds;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &recvTv, sizeof recvTv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &sendTv, sizeof sendTv);
#endif
#ifdef SO_NOSIGPIPE
    int on = 1; // macOS/BSD: same purpose as MSG_NOSIGNAL
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
}

/// send() may write less than asked (large PNG/PDF bodies on a slow
/// link); loop until everything is out or the peer is gone.
bool sendAll(socket_t s, const std::string &data)
{
    std::size_t sent = 0;
    while (sent < data.size())
    {
        const std::size_t chunk = std::min<std::size_t>(data.size() - sent, 1U << 20);
        const int n =
            static_cast<int>(send(s, data.data() + sent, static_cast<int>(chunk), kSendFlags));
        if (n <= 0)
            return false;
        sent += static_cast<std::size_t>(n);
    }
    return true;
}
#endif

} // namespace

int serve(const RentalManager &manager, int port, const std::string &bindAddress,
          const std::string &apiToken, std::string &errorOut)
{
#ifdef __EMSCRIPTEN__
    (void)manager;
    (void)port;
    (void)bindAddress;
    (void)apiToken;
    errorOut = "the REST server is not available in the WebAssembly build";
    return 1;
#else
    // A numeric IPv4, strictly parsed — the loopback default keeps
    // the server private unless --bind deliberately widens it.
    unsigned long hostOrder = 0;
    if (!parseIpv4(bindAddress, hostOrder))
    {
        errorOut = "bind address must be a numeric IPv4 (e.g. 127.0.0.1 or 0.0.0.0)";
        return 1;
    }
    const bool loopbackOnly = isLoopback(hostOrder);
    // Open mode on loopback: a malicious web page can still reach the
    // port through the visitor's browser via DNS rebinding; requiring a
    // loopback Host header defeats that. With a token, or on a public
    // bind, the guard is not needed / would break legitimate host names.
    const bool hostGuard = apiToken.empty() && loopbackOnly;

    std::ostringstream banner;
    banner << "[REST] listening on http://" << bindAddress << ":" << port
           << " — Ctrl-C to stop\n[REST] auth: ";
    if (!apiToken.empty())
        banner << "Bearer token required (GET /health stays open)";
    else if (loopbackOnly)
        banner << "open, loopback only (requests must name a loopback Host)";
    else
        banner << "OPEN on a non-loopback address";
    banner << "\n";
    std::cout << banner.str();
    if (apiToken.empty() && !loopbackOnly)
        std::cerr << "[REST] WARNING: no token - anyone who can reach " << bindAddress << ":"
                  << port << " can read the fleet, customer and audit data.\n"
                  << "[REST]          Set CRS_API_TOKEN (or --token) for any non-local use.\n";

#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
    {
        errorOut = "WSAStartup failed";
        return 1;
    }
#else
    // A client that resets mid-response must not kill the process.
    std::signal(SIGPIPE, SIG_IGN);
    // SIGINT/SIGTERM end the loop cleanly (docker stop sends SIGTERM to
    // PID 1, which has no default handler); no SA_RESTART, so a blocked
    // accept() returns EINTR and the flag is seen at once.
    g_stopRequested = 0;
    struct sigaction stop{};
    stop.sa_handler = onStopSignal;
    sigemptyset(&stop.sa_mask);
    stop.sa_flags = 0;
    sigaction(SIGINT, &stop, nullptr);
    sigaction(SIGTERM, &stop, nullptr);
#endif

    const socket_t fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd == kInvalidSocket)
    {
        errorOut = "socket() failed";
        return 1;
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&one), sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(hostOrder); // 127.0.0.1 unless --bind says otherwise
    addr.sin_port = htons(static_cast<unsigned short>(port));
    if (bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0)
    {
        errorOut = "bind() failed — is the port already taken?";
        CLOSESOCK(fd);
        return 1;
    }
    if (listen(fd, 16) != 0)
    {
        errorOut = "listen() failed";
        CLOSESOCK(fd);
        return 1;
    }

    for (;;)
    {
#ifndef _WIN32
        if (g_stopRequested)
            break;
#endif
        const socket_t conn = accept(fd, nullptr, nullptr);
        if (conn == kInvalidSocket)
        {
#ifndef _WIN32
            if (g_stopRequested)
                break;
            if (errno == EINTR)
                continue;
#endif
            // e.g. out of file descriptors: back off instead of spinning
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        setTimeouts(conn);

        // Read the header block under a total deadline: per-call
        // timeouts alone let a client trickle one byte every few
        // seconds and hold the server for hours.
        std::string request;
        bool complete = false;
        bool tooLarge = false;
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::seconds(kRequestDeadlineSeconds);
        char buf[2048];
        for (;;)
        {
            const int got = static_cast<int>(recv(conn, buf, sizeof buf, 0));
            if (got <= 0)
                break;
            request.append(buf, static_cast<std::size_t>(got));
            if (request.find("\r\n\r\n") != std::string::npos)
            {
                complete = true;
                break;
            }
            if (request.size() > kMaxRequestBytes)
            {
                tooLarge = true;
                break;
            }
            if (std::chrono::steady_clock::now() > deadline)
                break;
        }
        if (request.empty())
        {
            CLOSESOCK(conn); // connected and said nothing (TCP probe)
            continue;
        }

        const std::size_t lineEnd = request.find("\r\n");
        const Request req =
            parseRequestLine(request.substr(0, lineEnd == std::string::npos ? 0 : lineEnd));
        Response resp;
        if (tooLarge)
            resp = errorJson(431, "request headers too large");
        else if (!complete)
            resp = errorJson(408, "request incomplete or too slow");
        else if (req.method.empty())
            resp = errorJson(400, "malformed request");
        else if (req.method != "GET")
            resp = errorJson(405, "read-only API: GET only");
        else if (hostGuard && !hostAllowed(headerValue(request, "Host")))
            resp = errorJson(403, "Host not allowed: open mode only answers loopback names "
                                  "(DNS-rebinding guard); use http://127.0.0.1:" +
                                      std::to_string(port) + " or set a token");
        else if (!apiToken.empty() && req.path != "/health" && !authorized(request, apiToken))
            resp = errorJson(401, "missing or invalid bearer token");
        else
        {
            try
            {
                resp = routeGet(manager, req.path, req.query);
            }
            catch (const std::exception &)
            {
                resp = errorJson(500, "internal error");
            }
            catch (...)
            {
                resp = errorJson(500, "internal error");
            }
        }
        sendAll(conn, httpResponse(resp));
        CLOSESOCK(conn);
        // The path is URL-decoded: %0a or %1b must not reach the
        // operator's terminal as a fake log line or an escape sequence.
        std::printf("[REST] %s %s -> %d\n",
                    sanitizeForLog(req.method.empty() ? "-" : req.method).c_str(),
                    sanitizeForLog(req.path.empty() ? "-" : req.path).c_str(), resp.status);
        std::fflush(stdout);
    }

    std::printf("[REST] shutting down\n");
    std::fflush(stdout);
    CLOSESOCK(fd);
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
#endif
}

} // namespace rest
