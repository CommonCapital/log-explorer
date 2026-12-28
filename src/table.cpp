// SPDX-License-Identifier: MIT
#include "table.hpp"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <system_error>

namespace logx {
namespace {

constexpr std::size_t none = static_cast<std::size_t>(-1);

std::string_view trim_line_break(std::string_view line) {
    if (!line.empty() && line.back() == '\n') line.remove_suffix(1);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    return line;
}

/// End of a line, after its line break.
std::size_t line_end(std::string_view text, std::size_t begin) {
    const void* found = std::memchr(text.data() + begin, '\n', text.size() - begin);
    if (found == nullptr) return text.size();
    return static_cast<std::size_t>(static_cast<const char*>(found) - text.data()) + 1;
}

/// Calls on_field(column number, text) for each field until it returns false.
template <typename F>
void split(std::string_view record, char delimiter, bool quotes, F&& on_field) {
    std::size_t begin = 0;
    bool quoted = false;
    for (std::size_t i = 0, column = 0;; ++i) {
        if (i == record.size() || (record[i] == delimiter && !quoted)) {
            if (!on_field(column++, record.substr(begin, i - begin)) || i == record.size()) return;
            begin = i + 1;
        } else if (quotes && record[i] == '"') {
            quoted = !quoted;
        }
    }
}

void append_utf8(std::string& out, unsigned code) {
    const auto byte = [&](unsigned value) { out += static_cast<char>(value); };
    if (code < 0x80) {
        byte(code);
    } else if (code < 0x800) {
        byte(0xC0 | code >> 6);
        byte(0x80 | (code & 0x3F));
    } else if (code < 0x10000) {
        byte(0xE0 | code >> 12);
        byte(0x80 | (code >> 6 & 0x3F));
        byte(0x80 | (code & 0x3F));
    } else {
        byte(0xF0 | code >> 18);
        byte(0x80 | (code >> 12 & 0x3F));
        byte(0x80 | (code >> 6 & 0x3F));
        byte(0x80 | (code & 0x3F));
    }
}

/// Decodes the inside of a JSON string.
void unescape_json(std::string_view text, std::string& out) {
    out.clear();
    const auto hex = [&](std::size_t at, unsigned& code) {
        if (at + 4 > text.size()) return false;
        code = 0;
        for (std::size_t i = at; i < at + 4; ++i) {
            const char c = text[i];
            const int value = c >= '0' && c <= '9'   ? c - '0'
                              : c >= 'a' && c <= 'f' ? c - 'a' + 10
                              : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                                     : -1;
            if (value < 0) return false;
            code = code * 16 + static_cast<unsigned>(value);
        }
        return true;
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\\' || i + 1 == text.size()) {
            out += text[i];
            continue;
        }
        const char c = text[++i];
        unsigned code = 0, low = 0;
        if (c == 'u' && hex(i + 1, code)) {
            i += 4;
            if (code >= 0xD800 && code < 0xDC00 && text.substr(i + 1, 2) == "\\u" &&
                hex(i + 3, low) && low >= 0xDC00 && low < 0xE000) {
                code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                i += 6;
            } else if (code >= 0xD800 && code < 0xE000) {
                code = 0xFFFD;  // Half of a pair
            }
            append_utf8(out, code);
        } else {
            constexpr std::string_view from = "bfnrt", to = "\b\f\n\r\t";
            const std::size_t at = from.find(c);
            out += at == std::string_view::npos ? c : to[at];
        }
    }
}

}  // namespace

File::File(const std::string& path) {
    const auto fail = [&] { throw std::system_error(errno, std::generic_category(), path); };
    if (path == "-") {
        std::array<char, 65536> bytes;
        ssize_t n;
        while ((n = ::read(STDIN_FILENO, bytes.data(), bytes.size())) != 0) {
            if (n > 0) buffer_.append(bytes.data(), static_cast<std::size_t>(n));
            else if (errno != EINTR) fail();
        }
        contents_ = buffer_;
        return;
    }
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) fail();
    struct stat info {};
    int error = ::fstat(fd, &info) != 0 ? errno : S_ISREG(info.st_mode) ? 0 : EINVAL;
    const auto size = static_cast<std::size_t>(info.st_size);
    if (error == 0 && size > 0) {
        void* const mapped = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (mapped == MAP_FAILED) {
            error = errno;
        } else {
            mapping_ = mapped;
            contents_ = {static_cast<const char*>(mapped), size};
        }
    }
    ::close(fd);
    errno = error;
    if (error != 0) fail();
}

File::~File() {
    if (mapping_ != nullptr) ::munmap(mapping_, contents_.size());
}

Format guess_format(std::string_view contents) {
    const std::size_t first = contents.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return Format::text;
    if (contents[first] == '{') return Format::json;
    // Log lines often start with a date or a bracket, but column names do not.
    if ((contents[first] >= '0' && contents[first] <= '9') || contents[first] == '[') {
        return Format::text;
    }
    // CSV if most of the first records have as many fields as the header.
    const char delimiter = guess_delimiter(contents.substr(first));
    for (const bool quotes : {true, false}) {
        Table table;
        table.contents = contents;
        table.format = Format::csv;
        table.quotes = quotes;
        const Reader reader(table, {});
        std::size_t expected = 0, records = 0, same = 0;
        for (std::size_t begin = first; records < 10 && begin < contents.size();) {
            const std::size_t end = reader.record_end(begin, false);
            const auto record = trim_line_break(contents.substr(begin, end - begin));
            begin = end;
            if (record.empty()) continue;
            std::size_t fields = 0;
            split(record, delimiter, quotes, [&](std::size_t, auto) {
                ++fields;
                return true;
            });
            if (records++ == 0) expected = fields;
            else if (fields == expected) ++same;
        }
        if (expected > 1 && 2 * same >= records - 1) return Format::csv;
    }
    return Format::text;
}

char guess_delimiter(std::string_view contents) {
    const std::string_view line = contents.substr(0, std::min(contents.find('\n'), contents.size()));
    char best = ',';
    std::ptrdiff_t most = 0;
    for (const char c : {',', '\t', ';', '|'}) {
        const auto count = std::count(line.begin(), line.end(), c);
        if (count > most) {
            most = count;
            best = c;
        }
    }
    return best;
}

Table open_table(std::string_view contents, Format format, char delimiter, bool quotes) {
    Table table;
    table.contents = contents;
    table.format = format;
    table.delimiter = delimiter;
    table.quotes = quotes && format == Format::csv;
    const std::size_t start = contents.starts_with("\xEF\xBB\xBF") ? 3 : 0;  // Byte order mark
    table.first_record = start;
    if (format == Format::text) {
        table.columns = {"line"};
    } else if (format == Format::csv && start < contents.size()) {
        table.first_record = Reader(table, {}).record_end(start, false);
        const std::string_view header =
            trim_line_break(contents.substr(start, table.first_record - start));
        split(header, delimiter, table.quotes, [&](std::size_t, std::string_view name) {
            std::string text(name);
            if (table.quotes && text.size() >= 2 && text.front() == '"' && text.back() == '"') {
                text = text.substr(1, text.size() - 2);
                for (std::size_t i = 0; (i = text.find("\"\"", i)) != std::string::npos; ++i) {
                    text.erase(i, 1);
                }
            }
            table.columns.push_back(std::move(text));
            return true;
        });
    }
    return table;
}

Reader::Reader(const Table& table, const std::vector<std::string>& wanted)
    : seen(wanted.size()),
      table_(table),
      wanted_(wanted),
      fields_(wanted.size()),
      scratch_(wanted.size()) {
    if (table.format == Format::json) return;
    for (std::size_t slot = 0; slot < wanted.size(); ++slot) {
        const auto found = std::find(table.columns.begin(), table.columns.end(), wanted[slot]);
        if (found == table.columns.end()) {
            std::string message = "there is no column '" + wanted[slot] + "'. Columns:";
            for (const std::string& name : table.columns) message += " " + name;
            throw std::invalid_argument(message);
        }
        const auto column = static_cast<std::size_t>(found - table.columns.begin());
        if (slot_of_column_.size() <= column) slot_of_column_.resize(column + 1, none);
        slot_of_column_[column] = slot;
        seen[slot] = 1;
    }
}

std::size_t Reader::record_end(std::size_t begin, bool plain) const {
    const std::string_view all = table_.contents;
    if (plain || !table_.quotes) return line_end(all, begin);
    // Jump from line break to line break, until the quotes before one are balanced.
    bool quoted = false;
    for (std::size_t at = begin; at < all.size();) {
        const std::size_t end = line_end(all, at);
        const auto line = all.substr(at, end - at);
        quoted ^= std::count(line.begin(), line.end(), '"') % 2 != 0;
        if (!quoted) return end;
        at = end;
    }
    return all.size();
}

std::string_view Reader::unquote(std::string_view field, std::string& scratch) const {
    if (field.find('"') == std::string_view::npos) return field;
    scratch.clear();
    bool quoted = false;
    for (std::size_t i = 0; i < field.size(); ++i) {
        if (field[i] != '"') {
            scratch += field[i];
        } else if (quoted && i + 1 < field.size() && field[i + 1] == '"') {
            scratch += '"';
            ++i;
        } else {
            quoted = !quoted;
        }
    }
    return scratch;
}

void Reader::read_csv(bool plain) {
    const bool quotes = table_.quotes && !plain;
    std::size_t next = 0;
    if (slot_of_column_.empty()) return;
    split(record_, table_.delimiter, quotes, [&](std::size_t column, std::string_view field) {
        const std::size_t slot = slot_of_column_[column];
        if (slot != none) fields_[slot] = quotes ? unquote(field, scratch_[slot]) : field;
        next = column + 1;
        return next < slot_of_column_.size();
    });
    for (; next < slot_of_column_.size(); ++next) {  // The record has too few fields.
        if (slot_of_column_[next] != none) fields_[slot_of_column_[next]] = {};
    }
}

bool Reader::read_json() {
    std::fill(fields_.begin(), fields_.end(), std::string_view{});
    const std::string_view text = record_;
    std::size_t at = 0, missing = wanted_.size();
    const auto skip_space = [&] {
        while (at < text.size() && (text[at] == ' ' || text[at] == '\t')) ++at;
        return at < text.size();
    };
    // Reads the inside of a string whose opening quote is at `at`.
    const auto string = [&](std::string_view& out, bool& escaped) {
        const std::size_t begin = ++at;
        escaped = false;
        for (; at < text.size() && text[at] != '"'; ++at) {
            if (text[at] == '\\') {
                escaped = true;
                ++at;
            }
        }
        if (at >= text.size()) return false;
        out = text.substr(begin, at++ - begin);
        return true;
    };

    if (!skip_space() || text[at] != '{') return false;
    ++at;
    if (skip_space() && text[at] == '}') return true;
    while (missing > 0) {
        std::string_view key, value;
        bool escaped = false;
        if (!skip_space() || text[at] != '"' || !string(key, escaped)) return false;
        if (escaped) {
            unescape_json(key, key_);
            key = key_;
        }
        if (!skip_space() || text[at++] != ':' || !skip_space()) return false;
        escaped = false;
        if (text[at] == '"') {
            if (!string(value, escaped)) return false;
        } else {  // A number, a word, or a nested value, which is kept as it is.
            const std::size_t begin = at;
            int depth = 0;
            for (; at < text.size(); ++at) {
                const char c = text[at];
                if (c == '"') {
                    std::string_view inner;
                    bool ignored;
                    if (!string(inner, ignored)) return false;
                    --at;
                } else if (c == '{' || c == '[') {
                    ++depth;
                } else if (depth == 0 && (c == ',' || c == '}')) {
                    break;
                } else if (c == '}' || c == ']') {
                    --depth;
                }
            }
            value = text.substr(begin, at - begin);
            while (!value.empty() && value.back() == ' ') value.remove_suffix(1);
            if (value.empty()) return false;
            if (value == "null") value = {};
        }
        const auto found = std::find(wanted_.begin(), wanted_.end(), key);
        if (found != wanted_.end()) {
            const auto slot = static_cast<std::size_t>(found - wanted_.begin());
            if (escaped) {
                unescape_json(value, scratch_[slot]);
                value = scratch_[slot];
            }
            fields_[slot] = value;
            seen[slot] = 1;
            --missing;
        }
        if (!skip_space()) return false;
        if (text[at] == '}') return true;
        if (text[at++] != ',') return false;
    }
    return true;
}

bool Reader::read(std::size_t begin, std::size_t end, bool plain) {
    record_ = trim_line_break(table_.contents.substr(begin, end - begin));
    if (record_.empty()) return false;
    switch (table_.format) {
        case Format::text:
            for (std::string_view& field : fields_) field = record_;
            return true;
        case Format::csv: read_csv(plain); return true;
        case Format::json:
            if (read_json()) return true;
            ++invalid;
            return false;
    }
    return false;
}

}  // namespace logx
