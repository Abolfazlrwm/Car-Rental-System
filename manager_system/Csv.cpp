#include "Csv.h"

#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace csv
{

namespace
{

bool isAsciiSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

std::string trimmed(const std::string &text)
{
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && isAsciiSpace(text[begin]))
        ++begin;
    while (end > begin && isAsciiSpace(text[end - 1]))
        --end;
    return text.substr(begin, end - begin);
}

} // namespace

std::string escape(const std::string &field)
{
    const bool edgeSpace = !field.empty() && (field.front() == ' ' || field.front() == '\t' ||
                                              field.back() == ' ' || field.back() == '\t');
    if (!edgeSpace && field.find_first_of(",\"\r\n") == std::string::npos)
        return field; // plain field: byte-identical to the historic output

    std::string out;
    out.reserve(field.size() + 2);
    out += '"';
    for (const char c : field)
    {
        if (c == '"')
            out += "\"\"";
        else
            out += c;
    }
    out += '"';
    return out;
}

std::string escapeForSpreadsheet(const std::string &field)
{
    if (!field.empty())
    {
        const char first = field.front();
        if (first == '=' || first == '+' || first == '-' || first == '@' || first == '\t' ||
            first == '\r')
            return escape("'" + field);
    }
    return escape(field);
}

std::string joinEscaped(const std::vector<std::string> &fields)
{
    std::string out;
    for (std::size_t i = 0; i < fields.size(); ++i)
    {
        if (i)
            out += ',';
        out += fields[i];
    }
    return out;
}

std::string formatNumber(double value)
{
    if (!std::isfinite(value) || value == 0.0)
        return "0"; // also folds -0 into 0
    char buf[64];
    for (int precision = 15; precision <= 17; ++precision)
    {
        std::snprintf(buf, sizeof buf, "%.*g", precision, value);
        if (std::strtod(buf, nullptr) == value)
            break;
    }
    return buf;
}

std::string formatMoney(double value)
{
    if (!std::isfinite(value))
        return "0";
    // From 2^46 on, adjacent binary64 values are at least 1/64 apart.
    // Scaling to cents cannot add precision; it can change the amount or overflow.
    constexpr double centResolutionLimit = 0x1p46;
    if (std::abs(value) >= centResolutionLimit)
        return formatNumber(value);
    return formatNumber(std::round(value * 100.0) / 100.0);
}

/// Trim ASCII whitespace by moving pointers - no copy (these run for
/// every numeric field of every row on load).
static void trimBounds(const char *&begin, const char *&end)
{
    while (begin < end && isAsciiSpace(*begin))
        ++begin;
    while (end > begin && isAsciiSpace(end[-1]))
        --end;
}

bool parseInt(const std::string &text, int &out)
{
    const char *begin = text.c_str();
    const char *end = begin + text.size();
    trimBounds(begin, end);
    if (begin == end)
        return false;
    char *stop = nullptr;
    errno = 0;
    const long long value = std::strtoll(begin, &stop, 10);
    if (stop != end || errno == ERANGE || value < INT_MIN || value > INT_MAX)
        return false;
    out = static_cast<int>(value);
    return true;
}

bool parseDouble(const std::string &text, double &out)
{
    const char *begin = text.c_str();
    const char *end = begin + text.size();
    trimBounds(begin, end);
    if (begin == end)
        return false;
    char *stop = nullptr;
    errno = 0;
    const double value = std::strtod(begin, &stop);
    if (stop != end || errno == ERANGE || !std::isfinite(value))
        return false;
    out = value;
    return true;
}

Reader::Reader(std::istream &in)
{
    // Bulk read through the stream buffer (an istreambuf_iterator copy
    // appends one character at a time).
    std::ostringstream all;
    all << in.rdbuf();
    buffer_ = all.str();
    // Tolerate a UTF-8 byte-order mark (spreadsheet "Save as CSV UTF-8").
    if (buffer_.compare(0, 3, "\xEF\xBB\xBF") == 0)
        pos_ = 3;
}

bool Reader::next(std::vector<std::string> &fields)
{
    fields.clear();
    const std::size_t n = buffer_.size();
    if (pos_ >= n)
        return false;

    ++line_;
    recordLine_ = line_;

    std::string field;
    bool inQuotes = false;
    bool afterQuote = false; // the current field was quoted and closed

    while (pos_ < n)
    {
        const char ch = buffer_[pos_++];
        if (inQuotes)
        {
            if (ch == '"')
            {
                if (pos_ < n && buffer_[pos_] == '"')
                {
                    field += '"';
                    ++pos_;
                }
                else
                {
                    inQuotes = false;
                    afterQuote = true;
                }
            }
            else
            {
                if (ch == '\n')
                    ++line_;
                field += ch;
            }
            continue;
        }
        if (ch == '\r')
        {
            if (pos_ < n && buffer_[pos_] == '\n')
                continue;            // CRLF: the LF ends the record
            fields.push_back(field); // lone CR (classic Mac) ends it too
            return true;
        }
        if (ch == '\n')
        {
            fields.push_back(field);
            return true;
        }
        if (ch == ',')
        {
            fields.push_back(field);
            field.clear();
            afterQuote = false;
            continue;
        }
        if (ch == '"' && field.empty() && !afterQuote)
        {
            inQuotes = true;
            continue;
        }
        field += ch; // lenient: stray quotes inside a bare field stay literal
    }
    fields.push_back(field); // last record without a final newline (or unterminated quote)
    return true;
}

bool isBlankRecord(const std::vector<std::string> &fields)
{
    for (const std::string &f : fields)
        if (!trimmed(f).empty())
            return false;
    return true;
}

} // namespace csv
