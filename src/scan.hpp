// SPDX-License-Identifier: MIT
//
// Goes through all records on several threads.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <span>
#include <string_view>
#include <thread>
#include <vector>

#include "filter.hpp"
#include "table.hpp"
#include "text.hpp"

namespace logx {

struct ScanOptions {
    std::size_t threads = 0;  ///< 0 uses one per processor core.
    std::size_t chunk = std::size_t{4} << 20;
};

struct ScanReport {
    std::uint64_t invalid = 0;       ///< Records that were skipped because they are damaged.
    std::vector<char> seen;          ///< Whether each column occurred at all.
    bool unbalanced_quotes = false;  ///< The last quote was never closed.
};

/// Calls work(i) for every i below `count`, spread over threads.
template <typename Work>
void parallel(std::size_t count, std::size_t threads, Work&& work) {
    std::atomic<std::size_t> next{0};
    std::exception_ptr error;
    std::atomic<bool> failed{false};
    const auto run = [&] {
        try {
            for (std::size_t i; (i = next.fetch_add(1)) < count && !failed;) work(i);
        } catch (...) {
            if (!failed.exchange(true)) error = std::current_exception();
        }
    };
    {
        std::vector<std::jthread> pool;
        for (std::size_t t = 1; t < std::min(threads, count); ++t) pool.emplace_back(run);
        run();
    }
    if (error) std::rethrow_exception(error);
}

/// Calls on_record(result, record, fields) for each record that matches the filter, then
/// merge(result) once per part of the file, in file order and on the calling thread.
/// Stops early when merge returns false. The outcome does not depend on the threads.
template <typename Result, typename OnRecord, typename Merge>
ScanReport scan(const Table& table, const Columns& columns, const Filter& filter,
                ScanOptions options, OnRecord&& on_record, Merge&& merge) {
    struct Part {
        std::size_t begin = 0, end = 0;  // Holds the records that start in this range.
        std::size_t quotes = 0;
        bool starts_quoted = false;
        Result result{};
        std::uint64_t invalid = 0;
        std::vector<char> seen;
    };
    const std::string_view all = table.contents;
    const std::size_t threads = options.threads > 0
                                    ? options.threads
                                    : std::max<std::size_t>(1, std::thread::hardware_concurrency());
    ScanReport report;
    report.seen = Reader(table, columns.names()).seen;  // Also checks the column names.

    const auto process = [&](Part& part) {
        Reader reader(table, columns.names());
        std::size_t at = part.begin;
        // Find the first record that starts here, unless one starts at the very beginning.
        if (at > table.first_record && (all[at - 1] != '\n' || part.starts_quoted)) {
            bool quoted = part.starts_quoted;
            for (;; ++at) {
                if (at >= part.end) return;
                if (table.quotes && all[at] == '"') quoted = !quoted;
                if (all[at] == '\n' && !quoted) break;
            }
            ++at;
        }
        if (at >= part.end) return;

        // Without quotes, a record is simply a line. The last one may end in the next part.
        const std::size_t last = reader.record_end(part.end - 1, true);
        const bool plain =
            !table.quotes || (part.quotes == 0 && !part.starts_quoted &&
                              all.substr(part.end, last - part.end).find('"') ==
                                  std::string_view::npos);
        const auto handle = [&](std::size_t begin, std::size_t end) {
            if (reader.read(begin, end, plain) && filter.matches(reader.fields())) {
                on_record(part.result, reader.record(), reader.fields());
            }
        };
        // If matching records must contain some text as it is, jump straight to it.
        const std::string& needle = filter.required_text();
        const std::string_view region = all.substr(0, last);
        if (!needle.empty() && plain &&
            (table.format != Format::json ||
             region.substr(at).find('\\') == std::string_view::npos)) {
            while (at < last) {
                const std::size_t found = find_text(region.substr(at), needle);
                if (found == std::string_view::npos) break;
                std::size_t begin = at + found;
                while (begin > at && all[begin - 1] != '\n') --begin;
                at = reader.record_end(begin, true);
                handle(begin, at);
            }
        } else {
            while (at < part.end) {
                const std::size_t end = reader.record_end(at, plain);
                handle(at, end);
                at = end;
            }
        }
        part.invalid = reader.invalid;
        part.seen = reader.seen;
    };

    // A few parts per thread at a time, so that results waiting for their turn stay few.
    bool quoted = false;
    for (std::size_t at = table.first_record; at < all.size();) {
        std::vector<Part> parts;
        for (; parts.size() < threads * 4 && at < all.size(); at = parts.back().end) {
            Part& part = parts.emplace_back();
            part.begin = at;
            part.end = at + std::min(options.chunk, all.size() - at);
        }
        if (table.quotes) {
            // Whether a part starts inside quotes depends on everything before it.
            parallel(parts.size(), threads, [&](std::size_t i) {
                const auto text = all.substr(parts[i].begin, parts[i].end - parts[i].begin);
                parts[i].quotes =
                    static_cast<std::size_t>(std::count(text.begin(), text.end(), '"'));
            });
            for (Part& part : parts) {
                part.starts_quoted = quoted;
                quoted ^= part.quotes % 2 != 0;
            }
        }
        parallel(parts.size(), threads, [&](std::size_t i) { process(parts[i]); });
        for (Part& part : parts) {
            report.invalid += part.invalid;
            for (std::size_t i = 0; i < part.seen.size(); ++i) report.seen[i] |= part.seen[i];
            if (!merge(part.result)) return report;
        }
    }
    report.unbalanced_quotes = quoted;
    return report;
}

}  // namespace logx
