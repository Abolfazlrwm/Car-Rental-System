#ifndef VALIDATION_H
#define VALIDATION_H

#include <cstddef>
#include <string>

/**
 * ============================================================
 *  validation — input rules for every identifier and amount
 *  that enters the system (v3.15.0)
 * ============================================================
 *  The facade applies these rules to NEW data only (registration,
 *  account creation, fleet edits, maintenance logs). Data loaded from
 *  older files keeps loading as it is — tightening a rule never
 *  locks an existing account out.
 *
 *    username  1..32 bytes; ASCII letters, digits, '.', '_', '-' or
 *              any well-formed non-ASCII UTF-8 letter (Persian
 *              names work); must start with a letter, digit or
 *              non-ASCII character — so it can never begin a
 *              spreadsheet formula (= + - @) — and holds no spaces,
 *              commas, quotes or control characters
 *    password  8..128 bytes (NIST SP 800-63B minimum); any bytes
 *              except NUL and line breaks
 *    car name  1..40 bytes of well-formed UTF-8 without control
 *    / brand   characters or edge whitespace (commas are fine — the
 *              CSV layer quotes them)
 *    rate      a finite daily rate, 0 < rate <= 100,000
 *    cost      a finite amount, 0 <= cost <= 10,000,000
 *    note      free text (maintenance description) up to 200 bytes
 *              of UTF-8 without control characters
 *
 *  Control characters are refused everywhere because names are
 *  echoed on other users' terminals: an ESC byte in a username
 *  would let a customer inject terminal escape sequences into the
 *  manager's console.
 * ============================================================
 */
namespace validation
{

constexpr std::size_t MAX_USERNAME_BYTES = 32;
constexpr std::size_t MIN_PASSWORD_BYTES = 8;
constexpr std::size_t MAX_PASSWORD_BYTES = 128;
constexpr std::size_t MAX_CAR_NAME_BYTES = 40;
constexpr std::size_t MAX_NOTE_BYTES = 200;
constexpr double MAX_DAILY_RATE = 100000.0;
constexpr double MAX_COST = 10000000.0;

/// Well-formed UTF-8 (no overlongs, no surrogates, <= U+10FFFF).
bool isWellFormedUtf8(const std::string &text);

/// True when the text holds an ASCII control character (0x00-0x1F, 0x7F).
bool hasControlCharacter(const std::string &text);

bool isValidUsername(const std::string &username, std::string &reason);
bool isValidPassword(const std::string &password, std::string &reason);

/// Car names and brands share one rule; `what` names the field in
/// the reason ("Car name", "Brand").
bool isValidLabel(const std::string &text, const char *what, std::string &reason);

bool isValidDailyRate(double rate, std::string &reason);
bool isValidCost(double cost, std::string &reason);
bool isValidNote(const std::string &note, std::string &reason);

} // namespace validation

#endif // VALIDATION_H
