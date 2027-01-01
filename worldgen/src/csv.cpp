#include "csv.h"

#include <algorithm>
#include <cstdlib>
#include <set>
#include <sstream>
#include <utility>

#include "worldgen/world_spec.h"

namespace worldgen {

std::vector<std::string> split(const std::string& text, char mark) {
    std::vector<std::string> out(1);
    for (const char c : text) {
        if (c == mark)
            out.emplace_back();
        else
            out.back() += c;
    }
    return out;
}

TableLine::TableLine(std::vector<std::string> fields, std::size_t number,
                     std::vector<std::string>& problems)
    : fields_(std::move(fields)), number_(number), problems_(&problems) {}

void TableLine::problem(const std::string& what) const {
    problems_->push_back("line " + std::to_string(number_) + ": " + what);
}

std::string TableLine::word(std::size_t i, const char* what) const {
    const std::string& s = fields_[i];
    if (s.empty() ||
        s.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos)
        problem(std::string(what) + " must be made of a-z, 0-9 and _");
    return s;
}

double TableLine::number(const std::string& text, const char* what, double low, double high) const {
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (text.empty() || *end != '\0' || !(value >= low && value <= high)) {
        std::ostringstream out;
        out << what << " must be a number from " << low << " to " << high;
        problem(out.str());
        return low;
    }
    return value;
}

std::size_t TableLine::choice(const std::string& text, const char* what,
                              const std::vector<std::string>& names) const {
    const auto it = std::find(names.begin(), names.end(), text);
    if (it == names.end()) {
        problem("unknown " + std::string(what) + " '" + text + "'");
        return 0;
    }
    return static_cast<std::size_t>(it - names.begin());
}

unsigned TableLine::bits(std::size_t i, const char* what,
                         const std::vector<std::string>& names) const {
    unsigned out = 0;
    if (!fields_[i].empty()) {
        for (const std::string& name : split(fields_[i], '|'))
            out |= 1u << choice(name, what, names);
    }
    return out;
}

void read_table(const std::string& text, const std::string& what, const std::string& header,
                const std::function<void(const TableLine&)>& line) {
    const std::size_t width = split(header, ',').size();
    std::vector<std::string> problems;
    std::set<std::string> keys;
    std::istringstream in(text);
    std::string row;
    bool started = false;
    for (std::size_t number = 1; std::getline(in, row); ++number) {
        if (!row.empty() && row.back() == '\r')
            row.pop_back();
        if (row.empty() || row[0] == '#')
            continue;
        if (!started) {
            if (row != header)
                throw WorldGenError(what + " must start with the columns " + header);
            started = true;
            continue;
        }
        std::vector<std::string> fields = split(row, ',');
        const std::string key = fields[0];
        const std::size_t count = fields.size();
        const TableLine read(std::move(fields), number, problems);
        if (count != width) {
            read.problem("needs " + std::to_string(width) + " fields");
            continue;
        }
        if (!keys.insert(key).second)
            read.problem("'" + key + "' is listed twice");
        line(read);
    }
    if (!started)
        problems.emplace_back("the table is empty");
    if (!problems.empty()) {
        std::string all = what + " cannot be used:";
        for (const std::string& p : problems)
            all += "\n  " + p;
        throw WorldGenError(all);
    }
}

}  // namespace worldgen
