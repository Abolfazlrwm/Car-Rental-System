#include "RentalHistory.h"

#include <fstream>
#include <sstream>

#include "AtomicFile.h"
#include "Csv.h"
#include "Date.h"

/* ============================================================
 *  CSV round-trip (data/rental_history.csv, v3.0.0)
 * ============================================================ */

std::string RentalHistory::toCSV() const
{
    std::ostringstream out;
    out << "carName,customer,startDate,endDate,returnDate,"
           "base,discount,penalty,total\n";
    for (const RentalRecord &r : records_)
    {
        out << csv::joinEscaped({csv::escape(r.carName), csv::escape(r.customer),
                                 csv::escape(r.startISO), csv::escape(r.endISO),
                                 csv::escape(r.returnISO), csv::formatNumber(r.base),
                                 csv::formatNumber(r.discount), csv::formatNumber(r.penalty),
                                 csv::formatNumber(r.total)})
            << '\n';
    }
    return out.str();
}

bool RentalHistory::saveCSV(const std::string &path) const
{
    std::string error;
    return writeFileAtomically(path, toCSV(), error);
}

bool RentalHistory::loadCSV(const std::string &path, std::size_t *skippedOut)
{
    records_.clear();
    std::size_t skipped = 0;

    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        if (skippedOut)
            *skippedOut = 0;
        return true; // fresh install: an empty ledger is a valid state
    }

    csv::Reader reader(file);
    std::vector<std::string> f;
    reader.next(f); // header
    while (reader.next(f))
    {
        if (csv::isBlankRecord(f))
            continue;
        // A corrupt row is dropped, not fatal — same rule as every
        // other loader in this project.
        double base = 0.0, discount = 0.0, penalty = 0.0, total = 0.0;
        if (f.size() < 9 || f[0].empty() || !Date::isISODate(f[4]) ||
            !csv::parseDouble(f[5], base) || !csv::parseDouble(f[6], discount) ||
            !csv::parseDouble(f[7], penalty) || !csv::parseDouble(f[8], total))
        {
            ++skipped;
            continue;
        }
        records_.emplace_back(f[0], f[1], f[2], f[3], f[4], base, discount, penalty, total);
    }
    if (skippedOut)
        *skippedOut = skipped;
    return true;
}
