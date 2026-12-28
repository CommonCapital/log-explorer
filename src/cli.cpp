// SPDX-License-Identifier: MIT
#include "cli.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>
#include <optional>
#include <ostream>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "summary.hpp"
#include "text.hpp"

namespace logx {
namespace {

constexpr std::string_view usage = R"(Usage: logx FILE [options]

Reads CSV, TSV, JSON lines and plain text. Use - for standard input.

What to look at:
  -w, --where CONDITION  only records that match, for example
                         'status >= 500 and path contains "/api"'
What to show (matching records, unless one of these is given):
  -c, --count            how many there are
  -b, --by COLUMN        how many there are for each value of a column
  -s, --stats COLUMN     range, mean and percentiles of a column; works with --by
  -p, --plot COLUMN      chart of how many there are over a time or number column
  -i, --info             the format, the columns and the first records
Details:
  -o, --only A,B         show only these columns, as CSV
  -n, --limit N          at most N records, or N groups with --by (default 20 groups)
      --format NAME      csv, tsv, json or text, instead of guessing
      --no-quotes        treat " in CSV like any other letter
      --threads N        default: one per processor core

In conditions: = != < <= > >= contains, and, or, not, ( ). Text comparisons such as
time >= "2026-12-28T10:00" are alphabetical. Plain text has one column, called line.
Write names with spaces in backticks: `response time` > 5
)";

struct Options {
    std::string file, where, by, stats, plot, format;
    std::vector<std::string> only;
    bool count = false, info = false, quotes = true;
    std::optional<std::uint64_t> limit;
};

struct Hash {
    using is_transparent = void;
    std::size_t operator()(std::string_view text) const {
        return std::hash<std::string_view>{}(text);
    }
};
template <typename T>
using Groups = std::unordered_map<std::string, T, Hash, std::equal_to<>>;

std::vector<std::string> split_list(std::string_view text) {
    std::vector<std::string> out;
    for (std::size_t begin = 0; begin <= text.size();) {
        const std::size_t end = std::min(text.find(',', begin), text.size());
        if (end > begin) out.emplace_back(text.substr(begin, end - begin));
        begin = end + 1;
    }
    return out;
}

Options parse_options(const std::vector<std::string>& args, ScanOptions& scan_options) {
    Options o;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const auto is = [&](std::string_view a, std::string_view b) { return arg == a || arg == b; };
        const auto value = [&]() -> const std::string& {
            if (i + 1 == args.size()) throw std::invalid_argument(arg + " needs a value");
            return args[++i];
        };
        const auto number = [&] {
            const std::string& text = value();
            std::uint64_t n = 0;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), n);
            if (error != std::errc() || end != text.data() + text.size() || n == 0) {
                throw std::invalid_argument("'" + text + "' is not a positive whole number");
            }
            return n;
        };
        if (is("-w", "--where")) o.where = value();
        else if (is("-c", "--count")) o.count = true;
        else if (is("-b", "--by")) o.by = value();
        else if (is("-s", "--stats")) o.stats = value();
        else if (is("-p", "--plot")) o.plot = value();
        else if (is("-i", "--info")) o.info = true;
        else if (is("-o", "--only")) o.only = split_list(value());
        else if (is("-n", "--limit")) o.limit = number();
        else if (arg == "--format") o.format = value();
        else if (arg == "--no-quotes") o.quotes = false;
        else if (arg == "--threads") scan_options.threads = std::min<std::uint64_t>(number(), 1024);
        else if (arg.size() > 1 && arg[0] == '-') throw std::invalid_argument("unknown option " + arg);
        else if (o.file.empty()) o.file = arg;
        else throw std::invalid_argument("only one file can be read at a time");
    }
    if (o.file.empty()) throw std::invalid_argument("which file? See logx --help");
    if (int(o.count) + int(o.info) + int(!o.plot.empty()) + int(!o.by.empty() || !o.stats.empty()) +
            int(!o.only.empty()) > 1) {
        throw std::invalid_argument(
            "--count, --by or --stats, --plot, --only and --info cannot be combined");
    }
    return o;
}

/// Makes text from the file safe and short enough for a table.
std::string label(std::string_view text, std::size_t width = 40) {
    if (text.empty()) return "(empty)";
    std::string out;
    std::size_t letters = 0;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if ((byte & 0xC0) != 0x80 && ++letters > width) return out + "...";
        out += byte < 32 || byte == 127 ? '?' : c;
    }
    return out;
}
std::size_t letters(std::string_view text) {
    return static_cast<std::size_t>(std::count_if(text.begin(), text.end(), [](char c) {
        return (static_cast<unsigned char>(c) & 0xC0) != 0x80;
    }));
}

/// Percentiles are about 1% off, so showing more digits would be misleading.
double three_digits(double value) {
    std::array<char, 32> text;
    std::snprintf(text.data(), text.size(), "%.2e", value);
    return std::strtod(text.data(), nullptr);
}

/// Prints rows with the first column on the left and the others aligned to the right.
void print_table(std::ostream& out, const std::vector<std::vector<std::string>>& rows) {
    std::vector<std::size_t> widths;
    for (const auto& row : rows) {
        widths.resize(std::max(widths.size(), row.size()));
        for (std::size_t i = 0; i < row.size(); ++i) widths[i] = std::max(widths[i], letters(row[i]));
    }
    for (const auto& row : rows) {
        for (std::size_t i = 0; i < row.size(); ++i) {
            const std::string space(widths[i] - letters(row[i]), ' ');
            if (i == 0) out << row[i] << space;
            else out << "  " << space << row[i];
        }
        out << '\n';
    }
}

void append_csv(std::string& out, std::string_view field) {
    if (field.find_first_of(",\"\r\n") == std::string_view::npos) {
        out += field;
        return;
    }
    out += '"';
    for (const char c : field) {
        if (c == '"') out += '"';
        out += c;
    }
    out += '"';
}

class Query {
public:
    Query(const Options& options, const Table& table, ScanOptions scan_options, std::ostream& out,
          std::ostream& err)
        : o_(options), table_(table), scan_options_(scan_options), out_(out), err_(err) {
        if (!o_.where.empty()) filter_ = Filter(o_.where, columns_);
    }

    void run() {
        if (o_.info) info();
        else if (o_.count) count();
        else if (!o_.by.empty() || !o_.stats.empty()) groups();
        else if (!o_.plot.empty()) plot();
        else records();
    }

private:
    using Fields = std::span<const std::string_view>;

    template <typename Result, typename OnRecord, typename Merge>
    void scan(OnRecord&& on_record, Merge&& merge, bool quiet = false) {
        const ScanReport report = logx::scan<Result>(table_, columns_, filter_, scan_options_,
                                                     on_record, merge);
        if (quiet) return;
        if (report.invalid > 0) {
            err_ << "Note: skipped " << format_count(report.invalid) << " damaged records.\n";
        }
        if (report.unbalanced_quotes) {
            err_ << "Note: the number of \" in the file is odd, so records may be joined by "
                    "mistake. Try --no-quotes.\n";
        }
        for (std::size_t i = 0; i < report.seen.size(); ++i) {
            if (!report.seen[i]) {
                err_ << "Note: no record that was read has a value called '" << columns_.names()[i]
                     << "'.\n";
            }
        }
    }

    void info() {
        constexpr std::array names{"CSV", "JSON lines", "plain text"};
        out_ << "Format:  " << names[static_cast<std::size_t>(table_.format)] << ", "
             << format_count(table_.contents.size()) << " bytes\n";
        if (!table_.columns.empty()) {
            out_ << "Columns:";
            for (const std::string& name : table_.columns) out_ << ' ' << label(name);
            out_ << '\n';
        }
        out_ << "First records:\n";
        const Reader reader(table_, {});
        std::size_t at = table_.first_record;
        for (int i = 0; i < 3 && at < table_.contents.size(); ++i) {
            const std::size_t end = reader.record_end(at, false);
            out_ << "  " << label(table_.contents.substr(at, end - at - (end > at + 1)), 200) << '\n';
            at = end;
        }
    }

    void count() {
        std::uint64_t total = 0;
        scan<std::uint64_t>([](std::uint64_t& n, std::string_view, Fields) { ++n; },
                            [&](std::uint64_t n) {
                                total += n;
                                return true;
                            });
        out_ << total << '\n';
    }

    void records() {
        struct Lines {
            std::string text;
            std::vector<std::size_t> ends;
        };
        std::vector<std::size_t> slots;
        std::string header(o_.only.empty() ? table_.header() : "");
        for (const std::string& name : o_.only) {
            slots.push_back(columns_.slot(name));
            if (slots.size() > 1) header += ',';
            append_csv(header, name);
        }
        if (!slots.empty()) header += '\n';
        (void)Reader(table_, columns_.names());  // Reports an unknown column, before any output.
        out_ << header;
        std::uint64_t left = o_.limit.value_or(std::numeric_limits<std::uint64_t>::max());
        scan<Lines>(
            [&](Lines& lines, std::string_view record, Fields fields) {
                if (lines.ends.size() >= left) return;
                if (slots.empty()) lines.text += record;
                for (std::size_t i = 0; i < slots.size(); ++i) {
                    if (i > 0) lines.text += ',';
                    append_csv(lines.text, fields[slots[i]]);
                }
                lines.text += '\n';
                lines.ends.push_back(lines.text.size());
            },
            [&](Lines& lines) {
                if (lines.ends.size() > left) lines.text.resize(lines.ends[left - 1]);
                left -= std::min<std::uint64_t>(left, lines.ends.size());
                out_ << lines.text;
                return left > 0 && out_.good();
            });
    }

    void groups() {
        struct Group {
            std::uint64_t count = 0;
            Summary summary;
        };
        const bool grouped = !o_.by.empty(), stats = !o_.stats.empty();
        const std::size_t by = grouped ? columns_.slot(o_.by) : 0;
        const std::size_t value = stats ? columns_.slot(o_.stats) : 0;
        Groups<Group> all;
        scan<Groups<Group>>(
            [&](Groups<Group>& groups, std::string_view, Fields fields) {
                const std::string_view key = grouped ? fields[by] : std::string_view("all");
                auto found = groups.find(key);
                if (found == groups.end()) found = groups.emplace(std::string(key), Group{}).first;
                ++found->second.count;
                if (stats) {
                    if (const auto number = parse_number(fields[value])) {
                        found->second.summary.add(*number);
                    }
                }
            },
            [&](Groups<Group>& groups) {
                for (auto& [key, group] : groups) {
                    Group& into = all[key];
                    into.count += group.count;
                    into.summary.merge(group.summary);
                }
                return true;
            });

        std::vector<const Groups<Group>::value_type*> sorted;
        for (const auto& entry : all) sorted.push_back(&entry);
        std::sort(sorted.begin(), sorted.end(), [](const auto* a, const auto* b) {
            if (a->second.count != b->second.count) return a->second.count > b->second.count;
            return a->first < b->first;
        });
        const std::size_t shown =
            std::min<std::size_t>(sorted.size(), static_cast<std::size_t>(o_.limit.value_or(20)));
        std::vector<std::vector<std::string>> rows{{grouped ? label(o_.by) : label(o_.stats), "count"}};
        if (stats) {
            for (const char* name : {"min", "mean", "median", "p95", "p99", "max"}) {
                rows[0].emplace_back(name);
            }
        }
        std::uint64_t not_numbers = 0;
        for (const auto* entry : sorted) {
            if (stats) not_numbers += entry->second.count - entry->second.summary.count();
        }
        for (std::size_t i = 0; i < shown; ++i) {
            const Group& group = sorted[i]->second;
            auto& row = rows.emplace_back();
            row = {label(sorted[i]->first), format_count(group.count)};
            if (!stats) continue;
            const Summary& s = group.summary;
            if (s.count() == 0) {
                row.insert(row.end(), 6, "-");
            } else {
                row.push_back(format_number(s.min()));
                row.push_back(format_number(s.mean()));
                for (const double share : {0.5, 0.95, 0.99}) {
                    row.push_back(format_number(three_digits(s.percentile(share))));
                }
                row.push_back(format_number(s.max()));
            }
        }
        print_table(out_, rows);
        if (shown < sorted.size()) {
            err_ << "Showing " << shown << " of " << format_count(sorted.size())
                 << " groups. Use --limit for more.\n";
        }
        if (not_numbers > 0) {
            err_ << "Note: " << format_count(not_numbers) << " records have no number in '"
                 << label(o_.stats) << "'. They are counted, but not in the other figures.\n";
        }
    }

    void plot() {
        struct Range {
            std::uint64_t count = 0;
            double low = std::numeric_limits<double>::infinity();
            double high = -std::numeric_limits<double>::infinity();
            void add(double value) {
                ++count;
                low = std::min(low, value);
                high = std::max(high, value);
            }
            void merge(const Range& other) {
                count += other.count;
                low = std::min(low, other.low);
                high = std::max(high, other.high);
            }
        };
        struct Ranges {
            Range numbers, times;
            std::uint64_t total = 0;
        };
        const std::size_t slot = columns_.slot(o_.plot);
        // First pass: is it numbers or times, and from where to where?
        Ranges all;
        scan<Ranges>(
            [&](Ranges& ranges, std::string_view, Fields fields) {
                ++ranges.total;
                if (const auto number = parse_number(fields[slot])) ranges.numbers.add(*number);
                else if (const auto time = parse_time(fields[slot])) ranges.times.add(*time);
            },
            [&](Ranges& ranges) {
                all.total += ranges.total;
                all.numbers.merge(ranges.numbers);
                all.times.merge(ranges.times);
                return true;
            });
        const bool time = all.times.count > all.numbers.count;
        const Range range = time ? all.times : all.numbers;
        if (range.count == 0) {
            err_ << "There is nothing to plot: no record has a number or a time in '"
                 << label(o_.plot) << "'.\n";
            return;
        }
        const double step = pick_step(range.high - range.low, time);
        const double start = std::floor(range.low / step) * step;
        const auto bars = static_cast<std::size_t>(std::floor((range.high - start) / step)) + 1;
        const auto bar_of = [&](double value) {
            return std::min(bars - 1, static_cast<std::size_t>(std::max(0.0, (value - start) / step)));
        };

        // Second pass: count.
        std::vector<std::uint64_t> counts(bars);
        scan<std::vector<std::uint64_t>>(
            [&](std::vector<std::uint64_t>& part, std::string_view, Fields fields) {
                const auto value = time ? parse_time(fields[slot]) : parse_number(fields[slot]);
                if (!value) return;
                part.resize(bars);
                ++part[bar_of(*value)];
            },
            [&](const std::vector<std::uint64_t>& part) {
                for (std::size_t i = 0; i < part.size(); ++i) counts[i] += part[i];
                return true;
            },
            true);

        const std::uint64_t most = *std::max_element(counts.begin(), counts.end());
        const bool dates = time && (step >= 86400 || std::floor(range.low / 86400) !=
                                                         std::floor(range.high / 86400));
        std::vector<std::pair<std::string, std::string>> labels;
        std::size_t left = 0, middle = 0;
        for (std::size_t i = 0; i < bars; ++i) {
            const double at = start + static_cast<double>(i) * step;
            labels.emplace_back(time ? format_time(at, dates, step < 60) : format_number(at),
                                format_count(counts[i]));
            left = std::max(left, labels[i].first.size());
            middle = std::max(middle, labels[i].second.size());
        }
        out_ << label(o_.plot) << ", from each value up to the next"
             << (time && !dates ? " (" + format_time(range.low, true, false).substr(0, 10) + ")" : "")
             << '\n';
        for (std::size_t i = 0; i < bars; ++i) {
            // Eighths of a character, and at least one so that nothing looks like zero.
            constexpr int width = 50;
            auto eighths = static_cast<int>(std::lround(static_cast<double>(counts[i]) * width * 8 /
                                                        static_cast<double>(most)));
            if (counts[i] > 0) eighths = std::max(eighths, 1);
            std::string bar;
            for (; eighths >= 8; eighths -= 8) bar += "\u2588";
            constexpr std::array<const char*, 8> parts{"", "\u258F", "\u258E", "\u258D",
                                                       "\u258C", "\u258B", "\u258A", "\u2589"};
            bar += parts[static_cast<std::size_t>(eighths)];
            out_ << std::string(left - labels[i].first.size(), ' ') << labels[i].first << "  "
                 << std::string(middle - labels[i].second.size(), ' ') << labels[i].second
                 << (bar.empty() ? "" : "  ") << bar << '\n';
        }
        if (range.count < all.total) {
            err_ << "Note: " << format_count(all.total - range.count)
                 << " records are left out because '" << label(o_.plot) << "' is not a "
                 << (time ? "time" : "number") << " in them.\n";
        }
    }

    /// A round step that divides the range into about 10 to 25 bars.
    static double pick_step(double range, bool time) {
        constexpr double most_bars = 24;
        if (time) {
            for (const double step : {1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0, 120.0, 300.0, 600.0,
                                      900.0, 1800.0, 3600.0, 7200.0, 10800.0, 21600.0, 43200.0}) {
                if (range / step <= most_bars) return step;
            }
            return std::ceil(range / most_bars / 86400) * 86400;
        }
        if (!(range > 0)) return 1;
        const double power = std::pow(10, std::floor(std::log10(range / most_bars)));
        for (const double factor : {1.0, 2.0, 5.0}) {
            if (range / (power * factor) <= most_bars) return power * factor;
        }
        return power * 10;
    }

    const Options& o_;
    const Table& table_;
    ScanOptions scan_options_;
    std::ostream& out_;
    std::ostream& err_;
    Columns columns_;
    Filter filter_;
};

}  // namespace

int run(const std::vector<std::string>& args, std::ostream& out, std::ostream& err,
        ScanOptions scan_options) {
    if (std::any_of(args.begin(), args.end(),
                    [](const auto& a) { return a == "-h" || a == "--help"; })) {
        out << usage;
        return 0;
    }
    try {
        const Options options = parse_options(args, scan_options);
        const File file(options.file);
        const std::string_view contents = file.contents();
        const std::string_view beginning = contents.substr(0, 1 << 20);
        Format format = guess_format(beginning);
        char delimiter = guess_delimiter(beginning);
        if (options.format == "csv" || options.format == "tsv") {
            format = Format::csv;
            if (options.format == "tsv") delimiter = '\t';
        } else if (options.format == "json") {
            format = Format::json;
        } else if (options.format == "text") {
            format = Format::text;
        } else if (!options.format.empty()) {
            throw std::invalid_argument("--format must be csv, tsv, json or text");
        }
        const Table table = open_table(contents, format, delimiter, options.quotes);
        Query(options, table, scan_options, out, err).run();
        out.flush();
        return 0;
    } catch (const std::invalid_argument& e) {
        err << "logx: " << e.what() << '\n';
        return 2;
    } catch (const std::exception& e) {
        err << "logx: " << e.what() << '\n';
        return 1;
    }
}

}  // namespace logx
