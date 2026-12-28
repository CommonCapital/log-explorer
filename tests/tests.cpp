// SPDX-License-Identifier: MIT
//
// Usage: tests [name...]   Runs all tests, or those whose name contains an argument.
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "../src/cli.hpp"
#include "../src/summary.hpp"
#include "../src/text.hpp"

using namespace logx;

namespace {

std::atomic<int> failures{0};

struct Test {
    const char* name;
    void (*run)();
};
std::vector<Test>& tests() {
    static std::vector<Test> all;
    return all;
}
struct Register {
    Register(const char* name, void (*run)()) { tests().push_back({name, run}); }
};

#define TEST(name)                               \
    void name();                                 \
    const Register register_##name(#name, name); \
    void name()
#define CHECK(...)                                                  \
    do {                                                            \
        if (!(__VA_ARGS__) && failures.fetch_add(1) < 20)           \
            std::printf("  line %d: %s\n", __LINE__, #__VA_ARGS__); \
    } while (false)

struct Output {
    int code = 0;
    std::string out, err;
};

/// Runs the program on a file with these contents.
Output logx_on(std::string_view contents, std::vector<std::string> args, ScanOptions options = {}) {
    static const std::string path =
        (std::filesystem::temp_directory_path() / ("logx_test_" + std::to_string(::getpid())))
            .string();
    std::ofstream(path, std::ios::binary) << contents;
    args.insert(args.begin(), path);
    std::ostringstream out, err;
    const int code = run(args, out, err, options);
    std::filesystem::remove(path);
    return {code, out.str(), err.str()};
}

void expect(std::string_view contents, const std::vector<std::string>& args,
            const std::string& expected) {
    const Output result = logx_on(contents, args);
    if ((result.code != 0 || result.out != expected) && failures.fetch_add(1) < 20) {
        std::printf("  %s: got\n%s%s  expected\n%s", args.empty() ? "" : args.back().c_str(),
                    result.out.c_str(), result.err.c_str(), expected.c_str());
    }
}

TEST(finding_text) {
    std::mt19937 random(1);
    for (int round = 0; round < 50000; ++round) {
        std::string text(random() % 300, ' '), needle(random() % 6, ' ');
        for (char& c : text) c = char('a' + random() % 3);
        for (char& c : needle) c = char('a' + random() % 3);
        CHECK(find_text(text, needle) == text.find(needle));
    }
}

TEST(numbers) {
    for (const char* text : {"0", "-0", "1", "-12.5", "+3", ".5", "5.", "1e9", "1E-3", "0.1",
                             "123456789012345678901234567890", "0.30000000000000004",
                             "9007199254740993", "1.7976931348623157e308", "0000000000000000000012"}) {
        CHECK(parse_number(text) == std::strtod(text, nullptr));
    }
    for (const char* text : {"", "-", ".", "x", "1x", " 1", "1 ", "0x10", "nan", "inf", "1e", "1e+",
                             "1e999", "1.2.3", "--1"}) {
        CHECK(!parse_number(text));
    }
    std::mt19937_64 random(1);
    for (int i = 0; i < 100000; ++i) {
        char text[64];
        std::snprintf(text, sizeof text, i % 2 == 0 ? "%.*f" : "%.*g", int(random() % 18),
                      (double(random() % 2000000) - 1e6) / double(random() % 999 + 1));
        CHECK(parse_number(text) == std::strtod(text, nullptr));
    }
}

TEST(times) {
    CHECK(parse_time("1970-01-01") == 0.0);
    CHECK(parse_time("2026-12-28T10:15:30Z") == 1798452930.0);
    CHECK(parse_time("2026-12-28 10:15") == 1798452900.0);
    CHECK(parse_time("2026-12-28T15:15:30+05:00") == 1798452930.0);
    CHECK(parse_time("2026-12-28T05:45:30-0430") == 1798452930.0);
    CHECK(std::fabs(*parse_time("2026-12-28 10:15:30.25") - 1798452930.25) < 1e-6);
    CHECK(parse_time("1969-12-31T23:59:59") == -1.0);
    for (const char* text : {"", "2026", "2026-13-01", "2026-02-30", "2026-12-28T", "2026-12-28T25:00",
                             "2026-12-28T10:15:30x", "2026-12-28x10:15"}) {
        CHECK(!parse_time(text));
    }
    CHECK(format_time(1798452930, true, true) == "2026-12-28 10:15:30");
    CHECK(format_time(-1, true, true) == "1969-12-31 23:59:59");
}

TEST(percentiles_are_close) {
    std::mt19937 random(1);
    std::lognormal_distribution<double> spread(2, 2);
    std::vector<double> values;
    Summary parts[3];
    for (int i = 0; i < 30000; ++i) {
        const double value = i % 10 == 0 ? 0 : spread(random) * (i % 3 == 0 ? -1 : 1);
        values.push_back(value);
        parts[i % 3].add(value);
    }
    parts[0].merge(parts[1]);
    parts[0].merge(parts[2]);
    std::sort(values.begin(), values.end());
    CHECK(parts[0].count() == values.size() && parts[0].min() == values.front() &&
          parts[0].max() == values.back());
    for (const double share : {0.0, 0.01, 0.2, 0.33, 0.5, 0.9, 0.99, 1.0}) {
        const double exact = values[std::size_t(share * double(values.size() - 1))];
        CHECK(std::fabs(parts[0].percentile(share) - exact) <= std::fabs(exact) * 0.0101);
    }
}

constexpr std::string_view people =
    "name,age,city,note\r\n"
    "Ann,31,Paris,\r\n"
    "Bob,7,\"New York, NY\",\"said \"\"hi\"\"\"\r\n"
    "\r\n"
    "Cid,,Oslo,\"two\nlines\"\r\n"
    "Dee,40\r\n";

TEST(conditions) {
    const auto names = [](const std::string& condition) {
        std::string out = logx_on(people, {"-w", condition, "-o", "name"}).out.substr(5);
        std::erase(out, '\n');
        return out;
    };
    CHECK(names("age > 7") == "AnnDee");
    CHECK(names("age >= 7") == "AnnBobDee");
    CHECK(names("age < 31") == "Bob");
    CHECK(names("age <= 31") == "AnnBob");
    CHECK(names("age = 7.0") == "Bob");
    CHECK(names("age = \"7.0\"") == "");
    CHECK(names("age != 7") == "AnnCidDee");
    CHECK(names("age = ''") == "Cid");
    CHECK(names("name > Bob") == "CidDee");
    CHECK(names("name >= \"Bob\" and name <= Cid") == "BobCid");
    CHECK(names("city contains ','") == "Bob");
    CHECK(names("note = 'said \"hi\"'") == "Bob");
    CHECK(names("note contains \"two\nlines\"") == "Cid");
    CHECK(names("`city` = Paris or name = Bob and age = 8") == "Ann");
    CHECK(names("(city = Paris or name = Bob) and age = 7") == "Bob");
    CHECK(names("NOT city = Paris AND not (age = 40)") == "BobCid");
    CHECK(names("name=Ann") == "Ann");
    for (const char* bad : {"age", "age >", "= 5", "age > 5 and", "(age > 5", "age > 5)", "and = 1",
                            "age ! 5", "age = 'x", "age > 5 name = Bob", "agee > 5"}) {
        const Output result = logx_on(people, {"-w", bad});
        CHECK(result.code == 2 && result.out.empty() && !result.err.empty());
    }
    CHECK(logx_on(people, {"-w", std::string(5000, '(')}).code == 2);
}

TEST(shortcuts_give_the_same_answers) {
    // Without quotes, records that lack a required text are skipped unread.
    std::string data = "id,x,y\n";
    for (int i = 0; i < 100; ++i) {
        data += std::to_string(i) + (i % 3 == 0 ? ",red" : ",blue") + (i % 5 == 0 ? ",on\n" : ",off\n");
    }
    const std::vector<std::pair<std::string, std::string>> cases{
        {"x = red", "34"},           {"x = red or y = on", "47"},
        {"x = red and y = on", "7"}, {"not x = red", "66"},
        {"x contains re", "34"},     {"(x = blue or y = on) and y = off", "53"},
    };
    for (const auto& [condition, expected] : cases) {
        for (const std::size_t chunk : {std::size_t{10}, std::size_t{100000}}) {
            CHECK(logx_on(data, {"-c", "-w", condition}, {2, chunk}).out == expected + "\n");
        }
    }
    for (const std::string limit : {"1", "7", "40"}) {
        const std::string out = logx_on(data, {"-n", limit}, {2, 50}).out;
        CHECK(std::to_string(std::count(out.begin(), out.end(), '\n') - 1) == limit);
        CHECK(data.starts_with(out));
    }
}

TEST(showing_records) {
    expect(people, {"-c"}, "4\n");
    expect(people, {"-w", "age = 7"},
           "name,age,city,note\r\nBob,7,\"New York, NY\",\"said \"\"hi\"\"\"\n");
    expect(people, {"-o", "note,name"},
           "note,name\n,Ann\n\"said \"\"hi\"\"\",Bob\n\"two\nlines\",Cid\n,Dee\n");
    expect(people, {"-n", "2", "-o", "name"}, "name\nAnn\nBob\n");
    expect("a;b\n1;2\n", {"-o", "b"}, "b\n2\n");
    expect("a\tb\n1\t2\n", {"-o", "b"}, "b\n2\n");
    expect("\xEF\xBB\xBF" "a,b\n1,2\n", {"-o", "a"}, "a\n1\n");
    expect("one line\nERROR two\n\nthree", {"-w", "line contains ERROR"}, "ERROR two\n");
    expect("one line\nERROR two\n\nthree", {}, "one line\nERROR two\nthree\n");
    expect("a,b\n5\" pipe,1\nx,2\n", {"--no-quotes", "-c"}, "2\n");
    CHECK(logx_on("a,b\n5\" pipe,1\nx,2\n", {"-c"}).err.find("--no-quotes") != std::string::npos);
    expect("", {"-c"}, "0\n");
    CHECK(logx_on(people, {"-o", "nope"}).err.find("Columns: name age") != std::string::npos);
    CHECK(logx_on(people, {"-c", "-p", "age"}).code == 2);
    CHECK(logx_on(people, {"-n", "0"}).code == 2);
    std::ostringstream out, err;
    CHECK(run({"/does/not/exist"}, out, err) == 1);
    CHECK(run({}, out, err) == 2);
    CHECK(run({"--help"}, out, err) == 0);
}

TEST(guessing_the_format) {
    const auto guess = [](std::string_view text) { return guess_format(text); };
    CHECK(guess(people) == Format::csv);
    CHECK(guess("a;b\n1;2\n") == Format::csv);
    CHECK(guess("a,b") == Format::csv);
    CHECK(guess("  {\"a\":1}\n") == Format::json);
    CHECK(guess("") == Format::text);
    CHECK(guess("one\ntwo\n") == Format::text);
    CHECK(guess("Started, ready\nLoading\nDone\nBye\n") == Format::text);
    CHECK(guess("2026-12-28 10:15:30,250 INFO a\n2026-12-28 10:15:31,250 INFO b\n") == Format::text);
    CHECK(guess("[main] a, b\n[main] c, d\n") == Format::text);
}

TEST(json_lines) {
    constexpr std::string_view data =
        "{\"a\": 1, \"b\": \"x\\\"y\\u00e9\\ud83d\\ude00\\n\", \"c\": {\"a\": [2, \"}\"]}, \"d\": null}\n"
        "{\"b\":\"plain\",\"a\":2.5,\"d\":true}\r\n"
        "{ }\n"
        "{\"a\": 3, \"b\n"
        "not json\n"
        "{\"\\u0061\":4}\n";
    expect(data, {"-o", "a,b,c,d"},
           "a,b,c,d\n1,\"x\"\"y\u00e9\U0001F600\n\",\"{\"\"a\"\": [2, \"\"}\"\"]}\",\n2.5,plain,,true\n"
           ",,,\n4,,,\n");
    // Reading stops at the last column needed, so damage after it goes unnoticed.
    expect(data, {"-w", "a >= 2.5"},
           "{\"b\":\"plain\",\"a\":2.5,\"d\":true}\n{\"a\": 3, \"b\n{\"\\u0061\":4}\n");
    expect(data, {"-w", "b contains \u00e9", "-o", "a"}, "a\n1\n");
    CHECK(logx_on(data, {"-o", "b"}).err.find("skipped 2 damaged") != std::string::npos);
    CHECK(logx_on(data, {"-o", "zzz"}).err.find("'zzz'") != std::string::npos);
}

TEST(groups_and_statistics) {
    constexpr std::string_view data = "k,v\na,1\nb,10\na,3\nb,x\na,2\nc,\n";
    expect(data, {"-b", "k"}, "k  count\na      3\nb      2\nc      1\n");
    expect(data, {"-b", "k", "-n", "1"}, "k  count\na      3\n");
    expect(data, {"-s", "v", "-w", "k = a"},
           "v    count  min  mean  median   p95   p99  max\n"
           "all      3    1     2    2.02  2.02  2.02    3\n");
    const Output result = logx_on(data, {"-b", "k", "-s", "v"});
    CHECK(result.out.find("c      1    -     -") != std::string::npos);
    CHECK(result.err.find("2 records have no number") != std::string::npos);
}

TEST(plots) {
    const auto lines = [](const std::string& text) {
        return std::count(text.begin(), text.end(), '\n');
    };
    std::string full;
    for (int i = 0; i < 50; ++i) full += "\u2588";
    const std::string half = full.substr(0, full.size() / 2);
    expect("v,x\n0,1\n20,1\n20,1\n", {"-w", "v < 100", "-p", "v", "--threads", "1"},
           [&] {
               std::string out = "v, from each value up to the next\n 0  1  " + half + "\n";
               for (int i = 1; i < 20; ++i) out += (i < 10 ? " " : "") + std::to_string(i) + "  0\n";
               return out + "20  2  " + full + "\n";
           }());
    const Output times = logx_on("t,x\n2026-12-28T10:00:00,1\n2026-12-28T10:19:59,1\nbad,1\n",
                                 {"-p", "t"});
    CHECK(times.out.find("(2026-12-28)\n10:00  1") != std::string::npos);
    CHECK(times.out.find("\n10:19  1") != std::string::npos && lines(times.out) == 21);
    CHECK(times.err.find("1 records are left out") != std::string::npos);
    const Output days = logx_on("t,x\n2024-01-01,1\n2026-12-28,1\n", {"-p", "t"});
    CHECK(lines(days.out) > 10 && lines(days.out) < 28);
    CHECK(lines(logx_on("v,x\n5,1\n5,1\n", {"-p", "v"}).out) == 2);
    CHECK(lines(logx_on("v,x\n-1e300,1\n1e300,1\n", {"-p", "v"}).out) < 30);
    CHECK(logx_on("v,x\na,1\n", {"-p", "v"}).err.find("nothing to plot") != std::string::npos);
}

// Random CSV, read by a simple parser that goes letter by letter, and by the program
// with parts so small that records and quotes cross their borders all the time.
TEST(parts_and_threads_do_not_change_results) {
    std::mt19937 random(3);
    const auto write = [](std::string& out, const std::vector<std::string>& record) {
        for (std::size_t i = 0; i < record.size(); ++i) {
            if (i > 0) out += ',';
            if (record[i].find_first_of(",\"\n") == std::string::npos) {
                out += record[i];
            } else {
                out += '"';
                for (const char c : record[i]) out += c == '"' ? "\"\"" : std::string(1, c);
                out += '"';
            }
        }
        out += '\n';
    };
    for (int round = 0; round < 1500; ++round) {
        // Some rounds have no quotes at all, some have them in few places.
        const std::string_view letters = round % 3 == 0 ? "abcab" : "abcab,\"\n";
        const unsigned rare = round % 3 == 1 ? 12 : 1;
        std::vector<std::vector<std::string>> records;
        std::string data = "id,x,y\n";
        for (unsigned i = 0, n = random() % 40; i < n; ++i) {
            std::vector<std::string> record{std::to_string(i), "", ""};
            for (std::size_t f = 1; f < 3; ++f) {
                for (unsigned k = random() % 7; k > 0; --k) {
                    record[f] += letters[random() % rare == 0 ? random() % letters.size()
                                                              : random() % 5];
                }
            }
            write(data, record);
            records.push_back(record);
        }
        const std::string needle = random() % 2 == 0 ? "ab" : "c";
        std::string expected = "id,x,y\n", expected_groups;
        for (const auto& record : records) {
            if (record[1].find(needle) != std::string::npos) write(expected, record);
        }
        const std::vector<std::string> args{"--format", "csv", "-w", "x contains " + needle,
                                            "-o", "id,x,y"};
        for (const std::size_t chunk : {std::size_t{1}, std::size_t{7}, std::size_t{64},
                                        std::size_t{1} << 20}) {
            CHECK(logx_on(data, args, {1 + random() % 3, chunk}).out == expected);
        }
        CHECK(logx_on(data, {"--format", "csv", "-w", "not x contains " + needle, "-c"}, {2, 5}).out ==
              std::to_string(records.size() + 1 -
                             std::size_t(1 + std::count_if(records.begin(), records.end(), [&](auto& r) {
                                 return r[1].find(needle) != std::string::npos;
                             }))) + "\n");
    }
}

TEST(random_bytes_are_harmless) {
    std::mt19937 random(4);
    constexpr std::string_view alphabet = "{}[]\":,\\u0a\n\n \r\t1-.e\xC3x";
    for (int round = 0; round < 6000; ++round) {
        std::string data = round % 2 == 0 ? "{\"a\":" : "a,b\n";
        for (unsigned n = random() % 200; n > 0; --n) data += alphabet[random() % alphabet.size()];
        const ScanOptions options{2, 1 + random() % 50};
        const std::string format = round % 2 == 0 ? "json" : "csv";
        for (const std::vector<std::string>& args :
             {std::vector<std::string>{"-w", "a contains 1"}, {"-b", "a", "-s", "a"}, {"-p", "a"},
              {"-i"}}) {
            std::vector<std::string> all{"--format", format};
            all.insert(all.end(), args.begin(), args.end());
            CHECK(logx_on(data, all, options).code == 0);
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    int ran = 0;
    for (const Test& test : tests()) {
        const std::string_view name = test.name;
        const bool wanted = argc < 2 || std::any_of(argv + 1, argv + argc, [&](const char* a) {
            return name.find(a) != std::string_view::npos;
        });
        if (!wanted) continue;
        const int before = failures;
        try {
            test.run();
        } catch (const std::exception& e) {
            ++failures;
            std::printf("  unexpected exception: %s\n", e.what());
        }
        ++ran;
        std::printf("[%s] %s\n", failures == before ? " ok " : "FAIL", test.name);
    }
    std::printf("%d tests, %d failed checks\n", ran, failures.load());
    return ran > 0 && failures == 0 ? 0 : 1;
}
