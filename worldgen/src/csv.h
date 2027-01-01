#pragma once

// Strict reading of the library's tables: every problem is found and named.

#include <functional>
#include <string>
#include <vector>

namespace worldgen {

std::vector<std::string> split(const std::string& text, char mark);

// Reads one line; each problem found is added to a list with the line's number.
class TableLine {
   public:
    TableLine(std::vector<std::string> fields, std::size_t number,
              std::vector<std::string>& problems);

    void problem(const std::string& what) const;
    const std::string& text(std::size_t i) const { return fields_[i]; }
    std::string word(std::size_t i, const char* what) const;
    double number(const std::string& text, const char* what, double low, double high) const;
    double number(std::size_t i, const char* what, double low, double high) const {
        return number(fields_[i], what, low, high);
    }
    std::size_t choice(const std::string& text, const char* what,
                       const std::vector<std::string>& names) const;
    unsigned bits(std::size_t i, const char* what, const std::vector<std::string>& names) const;

   private:
    std::vector<std::string> fields_;
    std::size_t number_;
    std::vector<std::string>* problems_;
};

// Calls `line` for each line below the header, skipping blank lines and comments.
// The first field is a key that may appear only once. Throws WorldGenError with
// all problems; `what` names the table in it.
void read_table(const std::string& text, const std::string& what, const std::string& header,
                const std::function<void(const TableLine&)>& line);

}  // namespace worldgen
