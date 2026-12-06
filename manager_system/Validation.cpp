#include "Validation.h"

#include <cmath>
#include <string>

namespace validation
{

bool isWellFormedUtf8(const std::string &text)
{
    const auto *s = reinterpret_cast<const unsigned char *>(text.data());
    const std::size_t n = text.size();
    std::size_t i = 0;
    while (i < n)
    {
        const unsigned char lead = s[i];
        if (lead < 0x80)
        {
            ++i;
            continue;
        }
        std::size_t extra = 0;
        unsigned long codePoint = 0;
        if (lead >= 0xC2 && lead <= 0xDF)
        {
            extra = 1;
            codePoint = lead & 0x1Fu;
        }
        else if (lead >= 0xE0 && lead <= 0xEF)
        {
            extra = 2;
            codePoint = lead & 0x0Fu;
        }
        else if (lead >= 0xF0 && lead <= 0xF4)
        {
            extra = 3;
            codePoint = lead & 0x07u;
        }
        else
        {
            return false; // continuation byte as lead, overlong C0/C1, or > F4
        }
        if (i + extra >= n)
            return false; // truncated sequence
        for (std::size_t k = 1; k <= extra; ++k)
        {
            const unsigned char next = s[i + k];
            if ((next & 0xC0u) != 0x80u)
                return false;
            codePoint = (codePoint << 6) | (next & 0x3Fu);
        }
        if ((extra == 2 && codePoint < 0x800) || (extra == 3 && codePoint < 0x10000))
            return false; // overlong encoding
        if (codePoint >= 0xD800 && codePoint <= 0xDFFF)
            return false; // UTF-16 surrogate half
        if (codePoint > 0x10FFFF)
            return false;
        i += extra + 1;
    }
    return true;
}

bool hasControlCharacter(const std::string &text)
{
    for (const char c : text)
    {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7F)
            return true;
    }
    return false;
}

bool isValidUsername(const std::string &username, std::string &reason)
{
    if (username.empty())
    {
        reason = "Username cannot be empty.";
        return false;
    }
    if (username.size() > MAX_USERNAME_BYTES)
    {
        reason =
            "Username is too long (at most " + std::to_string(MAX_USERNAME_BYTES) + " characters).";
        return false;
    }
    if (!isWellFormedUtf8(username))
    {
        reason = "Username is not valid UTF-8 text.";
        return false;
    }
    for (std::size_t i = 0; i < username.size(); ++i)
    {
        const auto u = static_cast<unsigned char>(username[i]);
        const bool asciiAlnum =
            (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z');
        const bool punctuation = u == '.' || u == '_' || u == '-';
        const bool nonAscii = u >= 0x80;
        if (i == 0 && !asciiAlnum && !nonAscii)
        {
            reason = "Username must start with a letter or a digit.";
            return false;
        }
        if (!asciiAlnum && !punctuation && !nonAscii)
        {
            reason = "Username may only use letters, digits, '.', '_' and '-'.";
            return false;
        }
    }
    return true;
}

bool isValidPassword(const std::string &password, std::string &reason)
{
    if (password.size() < MIN_PASSWORD_BYTES)
    {
        reason = "Password must be at least " + std::to_string(MIN_PASSWORD_BYTES) + " characters.";
        return false;
    }
    if (password.size() > MAX_PASSWORD_BYTES)
    {
        reason =
            "Password is too long (at most " + std::to_string(MAX_PASSWORD_BYTES) + " characters).";
        return false;
    }
    for (const char c : password)
    {
        if (c == '\0' || c == '\n' || c == '\r')
        {
            reason = "Password cannot contain line breaks or NUL bytes.";
            return false;
        }
    }
    return true;
}

bool isValidLabel(const std::string &text, const char *what, std::string &reason)
{
    const std::string field = what;
    if (text.empty())
    {
        reason = field + " cannot be empty.";
        return false;
    }
    if (text.size() > MAX_CAR_NAME_BYTES)
    {
        reason =
            field + " is too long (at most " + std::to_string(MAX_CAR_NAME_BYTES) + " characters).";
        return false;
    }
    if (hasControlCharacter(text) || !isWellFormedUtf8(text))
    {
        reason = field + " contains invalid characters.";
        return false;
    }
    if (text.front() == ' ' || text.back() == ' ')
    {
        reason = field + " cannot start or end with a space.";
        return false;
    }
    return true;
}

bool isValidDailyRate(double rate, std::string &reason)
{
    if (!std::isfinite(rate) || rate <= 0.0 || rate > MAX_DAILY_RATE)
    {
        reason = "Daily rate must be a number above 0 and at most 100000.";
        return false;
    }
    return true;
}

bool isValidCost(double cost, std::string &reason)
{
    if (!std::isfinite(cost) || cost < 0.0)
    {
        reason = "Cost cannot be negative.";
        return false;
    }
    if (cost > MAX_COST)
    {
        reason = "Cost is unrealistically high (at most 10000000).";
        return false;
    }
    return true;
}

bool isValidNote(const std::string &note, std::string &reason)
{
    if (note.size() > MAX_NOTE_BYTES)
    {
        reason =
            "Description is too long (at most " + std::to_string(MAX_NOTE_BYTES) + " characters).";
        return false;
    }
    if (hasControlCharacter(note) || !isWellFormedUtf8(note))
    {
        reason = "Description contains invalid characters.";
        return false;
    }
    return true;
}

} // namespace validation
