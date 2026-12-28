# logx

Answers questions about large log files in the terminal, usually in a fraction of a
second. Reads CSV, TSV, JSON lines and plain text. There is nothing to import and no
index to build.

```text
$ logx access.csv --where 'status >= 500' --by path --stats ms
path            count   min   mean  median   p95  p99     max
/                 676  1.87  28.37    21.3  74.2  122  279.06
/static/app.js    665   2.6  28.04    20.1  74.2  124  266.84
/login            663  1.85  26.46    18.9  71.3  119  158.55
/api/users        659  2.49   26.8    20.5  69.9  104  238.47
/search           645  1.48   27.6    20.5  69.9  127  247.37
/api/orders       606  1.33  28.41    20.5  72.8  124  257.19
```

## Install

You need a C++20 compiler and CMake, on Linux or macOS.

```bash
cmake -S . -B build
cmake --build build
cmake --install build --prefix ~/.local
```

No log at hand? `build/logx_generate 60 > access.csv` writes 60 MB of artificial data, the
file used above.

## Use it

| Question | Command |
| --- | --- |
| What is in this file? | `logx access.csv --info` |
| Show the errors | `logx access.csv --where 'status >= 500'` |
| How many are there? | `logx access.csv --where 'status >= 500' --count` |
| Which pages are most used? | `logx access.csv --by path` |
| How slow is each page? | `logx access.csv --by path --stats ms` |
| When did the errors happen? | `logx access.csv --where 'status >= 500' --plot time` |
| Save two columns | `logx access.csv --only time,ms > short.csv` |
| Search plain text | `logx app.log --where 'line contains "timeout"'` |

**Conditions** use `=` `!=` `<` `<=` `>` `>=` `contains`, joined with `and`, `or`, `not`
and parentheses. Against a number, a column is compared as a number; anything else is
compared as text. That also works for times written like `2026-12-28T10:00`, since their
alphabetical order is their order in time. Write names with spaces in backticks:
`` `response time` > 5 ``.

`logx --help` lists all options. Use `-` as the file to read standard input.

## Speed

An artificial web server log of 500 MB on an Apple M1 with 8 cores. Median of five
runs, with the file already in memory:

| | CSV, 6.4 million records | JSON, 3.6 million records |
| --- | ---: | ---: |
| Search for a rare text | 56 ms | 35 ms |
| Condition on a number | 130 ms | 88 ms |
| Count per group | 141 ms | 81 ms |
| Percentiles per group | 172 ms | 134 ms |
| Plot over time | 191 ms | 104 ms |

On the same CSV file, the tools that come with macOS took 3.2 seconds (`grep`) and 11.2
seconds (`awk`, condition on a number). Other versions of them, such as GNU grep, can be
much faster, and are not compared here.

The first query on a file that is not in memory yet is limited by your disk. Times grow
with the file: nothing is indexed, so each query reads all of it.

Measure it yourself with `python3 benchmarks/benchmark.py build`.

## How it works

- The file is mapped into memory (`mmap`), so it is never copied.
- It is cut into parts of 4 MB that all cores work on. In CSV, quoted text may contain
  line breaks, so the quotes before each part are counted first to know whether it
  starts inside of them. Results never depend on where the cuts are.
- Only the columns a query uses are read. If matches must contain a certain text, the
  search jumps straight to it.

## Limits

- **No Parquet yet**, and no compressed files. Use `gunzip -c file.gz | logx -` for
  those; this holds the whole file in memory.
- Percentiles can be 1% off, and are shown with three digits.
- In JSON, only the outermost names are columns. A nested value is shown as it is.
- Damaged JSON lines are skipped and counted, unless the damage comes after the last
  column that a query needs.
- Files are expected to have a header if they are CSV. The guess of the format can be
  wrong; correct it with `--format`.
- Times without a zone are treated as UTC.
- Do not shorten a file while it is being read; the program would crash. Adding to it is
  fine.

## How it is tested

- Random CSV files are compared with the output of a simple writer and filter, using
  parts of 1, 7 and 64 bytes so that records constantly cross their borders.
- Numbers are compared with the C library, percentiles with exact ones, and random
  nonsense is read in every format.
- All tests also run under address, undefined-behaviour and thread sanitizers, and
  `tests/mutations.py` checks that they notice deliberately added bugs.

See [CONTRIBUTING.md](CONTRIBUTING.md) to help out. [MIT license](LICENSE).
# log-explorer
