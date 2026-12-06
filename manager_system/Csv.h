#ifndef CSV_H
#define CSV_H

#include <cstddef>
#include <istream>
#include <string>
#include <vector>

/**
 * ============================================================
 *  csv — the one CSV codec every data file goes through (v3.15.0)
 * ============================================================
 *  Before v3.15.0 each loader split lines on ',' by hand and each
 *  writer streamed raw values. A comma in a car name corrupted
 *  cars.csv (and crashed the next start), and a self-registered
 *  username such as `eve,<salt>,<hash>,Manager,...` injected a whole
 *  Manager row into users.csv. This module is the single, tested
 *  answer:
 *
 *    - escape(): RFC 4180 quoting — a field is wrapped in double
 *      quotes when it contains a comma, a quote, CR/LF or edge
 *      whitespace, and embedded quotes are doubled. Plain fields
 *      stay byte-identical to the pre-3.15.0 output, so old and new
 *      files diff cleanly;
 *    - escapeForSpreadsheet(): the same, plus OWASP CSV-injection
 *      neutralisation for report cells a manager opens in Excel /
 *      LibreOffice (a leading = + - @ TAB or CR gets a ' prefix);
 *    - Reader: a streaming RFC 4180 parser — quoted fields may hold
 *      commas, quotes and line breaks; CRLF files (hand-edited on
 *      Windows) and a UTF-8 BOM are tolerated;
 *    - formatNumber(): the shortest decimal that round-trips the
 *      double exactly (the default 6-significant-digit stream
 *      formatting silently rounded 123456.78 to 123457 on every
 *      save);
 *    - parseInt()/parseDouble(): strict, exception-free parsers —
 *      the whole field must be a number, NaN/Inf are refused.
 * ============================================================
 */
namespace csv
{

/// RFC 4180 encoding of one field (see the header comment).
std::string escape(const std::string &field);

/// escape() plus formula neutralisation for exported reports: a
/// field starting with = + - @ TAB or CR is prefixed with a single
/// quote, so a spreadsheet shows it as text instead of evaluating it.
std::string escapeForSpreadsheet(const std::string &field);

/// Join already-escaped fields with commas (no trailing newline).
std::string joinEscaped(const std::vector<std::string> &fields);

/// Shortest decimal representation that parses back to exactly
/// `value` (C locale, '.' separator). NaN/Inf, which have no place in
/// a data file, are written as "0"; -0 is written as "0".
std::string formatNumber(double value);

/// Money for human-facing reports (CSV exports, report.json): rounded
/// to cents, then printed like formatNumber — "846.81", "540", "1.9".
/// Unlike the old 6-significant-digit stream output it never drops
/// whole units (123456.78 stays 123456.78, not 123457), and unlike
/// formatNumber it hides binary noise (19 x 0.1 prints as 1.9).
/// State files keep formatNumber's exact representation instead.
std::string formatMoney(double value);

/// Strict integer parse: optional surrounding ASCII whitespace, an
/// optional sign and digits only, within int range. False otherwise.
bool parseInt(const std::string &text, int &out);

/// Strict decimal parse: surrounding ASCII whitespace allowed, the
/// rest must be a finite number. False for NaN, Inf, overflow and
/// trailing garbage.
bool parseDouble(const std::string &text, double &out);

/// RFC 4180 record reader. The whole input is taken into memory once
/// (data files are small) and parsed by index - per-character
/// istream::get() calls made a 10,000-row load measurably slower.
class Reader
{
  public:
    explicit Reader(std::istream &in);

    /// Read the next record into `fields`. Returns false at end of
    /// input. An empty physical line yields one empty field.
    bool next(std::vector<std::string> &fields);

    /// 1-based physical line on which the last record started.
    std::size_t recordLine() const { return recordLine_; }

  private:
    std::string buffer_;
    std::size_t pos_ = 0;
    std::size_t line_ = 0;
    std::size_t recordLine_ = 0;
};

/// True when a record carries no data (an empty or blank line).
bool isBlankRecord(const std::vector<std::string> &fields);

} // namespace csv

#endif // CSV_H
