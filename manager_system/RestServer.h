/**
 * ============================================================
 *  Rest — read-only REST layer over the RentalManager (v3.7.0)
 * ============================================================
 *  A tiny HTTP server on plain sockets (POSIX / Winsock, both
 *  hand-rolled — still zero dependencies) that exposes the same
 *  numbers the manager's screens render, as JSON:
 *
 *    GET /health                    liveness + version
 *    GET /version                   version metadata
 *    GET /cars                      the fleet, name-sorted
 *    GET /cars/{name}               one car (404 when absent)
 *    GET /cars/{name}/reservations  live bookings on one car
 *    GET /stats                     FleetStats + waitlist depth
 *    GET /loyalty                   the program snapshot
 *    GET /audit?limit=N             newest audit entries (cap 500)
 *    GET /pickups?days=N            upcoming pickups fleet-wide (1..30)
 *    GET /monthly?year=Y&month=M    the monthly report
 *    GET /reports/monthly.png?year=Y&month=M   monthly as image
 *    GET /reports/loyalty.png       the loyalty raster as image
 *    GET /reports/dashboard.png     the dashboard raster as image
 *    GET /reports/all.pdf?year=Y&month=M   one consolidated PDF
 *
 *  Design contract:
 *    - READ-ONLY on purpose: mutations stay in the TUI where every
 *      change is validated, priced and audited interactively;
 *    - the router (routeGet) is pure — no sockets — so the unit
 *      suite tests every endpoint without networking;
 *    - the server binds 127.0.0.1 unless --bind names another
 *      numeric IPv4 (`--bind=0.0.0.0 --serve=8080` is what a
 *      `docker run -p` publish needs);
 *    - --token=SECRET switches on authenticated mode: every GET
 *      except /health must carry "Authorization: Bearer SECRET"
 *      (v3.14.0). The comparison is constant-time, the token never
 *      reaches a log line, and 401 answers carry a
 *      WWW-Authenticate: Bearer challenge;
 *    - runs with NO logged-in session, and the facade's permission
 *      gates pass through exactly in that programmatic mode — the
 *      same lane the JSON/CSV exports use. The router takes a
 *      `const RentalManager &` (v3.15.0), so the network layer cannot
 *      call a mutating facade method even by mistake;
 *    - hardened socket loop (v3.15.0): per-call I/O timeouts plus a
 *      10 s deadline for the header block (one idle client used to
 *      block everyone), partial sends retried, SIGPIPE ignored,
 *      route exceptions answered with 500, request lines sanitised
 *      before they reach the log, no-store / nosniff headers, and in
 *      open loopback mode a Host-header check against DNS rebinding;
 *      SIGINT / SIGTERM stop the server cleanly (docker stop);
 *    - the WebAssembly build has no sockets: serve() reports it is
 *      unavailable there (parse/route still compile and are tested).
 * ============================================================
 */
#ifndef REST_SERVER_H
#define REST_SERVER_H

#include <string>

class RentalManager;

namespace rest
{

struct Request
{
    std::string method;
    std::string path;
    std::string query;
};

/// Parse "GET /cars?a=1 HTTP/1.1". An empty method marks a
/// malformed line (the caller answers 400).
Request parseRequestLine(const std::string &line);

/// %XX and '+' decoding for path segments and query values.
std::string urlDecode(const std::string &text);

/// Lookup one key in an "a=1&b=2" query string ("" when absent).
std::string queryParam(const std::string &query, const std::string &key);

/// Parse a dotted-quad IPv4 into its host-order value ("127.0.0.1"
/// -> 2130706433). Strict: four octets, 0..255, digits only — no
/// inet_pton dependency on either platform. (v3.13.0)
bool parseIpv4(const std::string &text, unsigned long &hostOrderOut);

/// Value of one header ("Authorization") in a raw header block.
/// Case-insensitive name, leading spaces and the trailing \r are
/// stripped; "" when the header is absent. (v3.14.0)
std::string headerValue(const std::string &headers, const std::string &name);

/// Constant-time equality: no early exit on the first differing
/// byte, so probing the token byte-by-byte gains an attacker
/// nothing. (v3.14.0)
bool timingSafeEqual(const std::string &a, const std::string &b);

/// The authenticated-mode gate: true when the header block carries
/// exactly "Authorization: Bearer <expectedToken>" (scheme
/// case-insensitive per RFC 7235, single optional space). (v3.14.0)
bool authorized(const std::string &headers, const std::string &expectedToken);

struct Response
{
    int status = 200;
    std::string body;
    std::string contentType = "application/json; charset=utf-8";
};

/// The pure router: every GET endpoint, no sockets involved.
Response routeGet(const RentalManager &manager, const std::string &path, const std::string &query);

/// True for a 127.0.0.0/8 address (host byte order). (v3.15.0)
bool isLoopback(unsigned long hostOrder);

/// DNS-rebinding guard used in open loopback mode: the Host header
/// must name a loopback host - localhost, [::1] or 127.x.x.x, with an
/// optional port. An absent header (HTTP/1.0) passes. (v3.15.0)
bool hostAllowed(const std::string &hostHeader);

/// Control characters become '?' and the text is capped at 200 bytes,
/// so a decoded request path cannot forge log lines or emit terminal
/// escape sequences. (v3.15.0)
std::string sanitizeForLog(const std::string &text);

/// Serialise a Response as a full HTTP/1.1 reply.
std::string httpResponse(const Response &response);

/// Run the server until SIGINT/SIGTERM (POSIX) - returns 0 then, 1 with
/// a reason in `errorOut` when it cannot start.
int serve(const RentalManager &manager, int port, const std::string &bindAddress,
          const std::string &apiToken, std::string &errorOut);

} // namespace rest

#endif // REST_SERVER_H
