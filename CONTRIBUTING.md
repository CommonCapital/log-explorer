# Contributing

Bug reports, fixes and ideas are welcome. For a file that is read wrongly, a few
(anonymised) lines of it help most.

```bash
cmake -S . -B build -DLOGX_WARNINGS_AS_ERRORS=ON
cmake --build build
ctest --test-dir build --output-on-failure
python3 tests/mutations.py
```

- `src/text.cpp`: searching, numbers and times
- `src/filter.cpp`: conditions
- `src/table.cpp`: file formats
- `src/scan.hpp`: dividing the work between threads
- `src/cli.cpp`: options and output

Results must not depend on the number of threads or the size of the parts. Good places
to start: Parquet, nested JSON names such as `user.id`, and compressed files.
