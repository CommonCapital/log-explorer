// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace logx {

/// The contents of a file, mapped into memory so that nothing is copied and only the
/// parts in use are read. Reads standard input into memory for "-".
class File {
public:
    /// Throws std::system_error if the file cannot be read.
    explicit File(const std::string& path);
    ~File();
    File(const File&) = delete;
    File& operator=(const File&) = delete;

    std::string_view contents() const { return contents_; }

private:
    std::string_view contents_;
    std::string buffer_;
    void* mapping_ = nullptr;
};

enum class Format { csv, json, text };

/// How the bytes are divided into records and columns.
struct Table {
    std::string_view contents;
    Format format = Format::text;
    char delimiter = ',';
    bool quotes = true;                 ///< Whether " protects delimiters and line breaks.
    std::vector<std::string> columns;   ///< Empty for JSON, where every record can differ.
    std::size_t first_record = 0;       ///< Everything before this is the header.

    std::string_view header() const { return contents.substr(0, first_record); }
};

/// Guesses the format from the beginning of the contents.
Format guess_format(std::string_view contents);
char guess_delimiter(std::string_view contents);
/// Reads the header, if the format has one.
Table open_table(std::string_view contents, Format format, char delimiter, bool quotes);

/// Finds records and reads the wanted columns from them.
class Reader {
public:
    /// Throws std::invalid_argument if a wanted column does not exist.
    Reader(const Table& table, const std::vector<std::string>& wanted);

    /// The end of the record starting at `begin`, after its line break. `plain` promises
    /// that the record contains no quotes.
    std::size_t record_end(std::size_t begin, bool plain) const;

    /// Reads the record in [begin, end). False if it is blank or not valid.
    bool read(std::size_t begin, std::size_t end, bool plain);

    std::string_view record() const { return record_; }  ///< Without the line break.
    /// One value per wanted column, empty if missing. Valid until the next read.
    std::span<const std::string_view> fields() const { return fields_; }

    std::uint64_t invalid = 0;     ///< Records that could not be read.
    std::vector<char> seen;        ///< Whether any record had each wanted column.

private:
    void read_csv(bool plain);
    bool read_json();
    std::string_view unquote(std::string_view field, std::string& scratch) const;

    const Table& table_;
    std::vector<std::string> wanted_;
    std::vector<std::size_t> slot_of_column_;  // Up to the last wanted column.
    std::string_view record_;
    std::vector<std::string_view> fields_;
    std::vector<std::string> scratch_;  // Holds values that differ from the file's bytes.
    std::string key_;
};

}  // namespace logx
