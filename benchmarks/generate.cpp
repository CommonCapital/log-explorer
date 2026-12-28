// SPDX-License-Identifier: MIT
//
// Writes an artificial web server log. Usage: logx_generate MEGABYTES [csv|json]
#include <array>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <string_view>

#include "../src/text.hpp"

int main(int argc, char** argv) {
    if (argc < 2) return std::fputs("Usage: logx_generate MEGABYTES [csv|json]\n", stderr), 2;
    const std::size_t target = std::strtoull(argv[1], nullptr, 10) << 20;
    const bool json = argc > 2 && std::string_view(argv[2]) == "json";
    constexpr std::array paths{"/", "/login", "/api/orders", "/api/users", "/static/app.js",
                               "/search"};
    constexpr std::array statuses{200, 200, 200, 200, 200, 200, 304, 404, 200, 200};
    std::mt19937_64 random(1);
    std::lognormal_distribution<double> latency(3, 0.8);
    std::size_t written = 0;
    if (!json) written += std::size_t(std::printf("time,method,path,status,ms,user,agent\n"));
    double time = 1798416000;  // 2026-12-28
    while (written < target) {
        time += double(random() % 40) / 1000;
        const char* path = paths[random() % paths.size()];
        const int status = random() % 200 == 0 ? 500 + int(random() % 4) : statuses[random() % 10];
        const std::string when = logx::format_time(time, true, true);
        const int size = std::printf(
            json ? "{\"time\":\"%s\",\"method\":\"%s\",\"path\":\"%s\",\"status\":%d,\"ms\":%.2f,"
                   "\"user\":\"u%05d\",\"agent\":\"Mozilla/5.0 (X11; Linux x86_64)\"}\n"
                 : "%s,%s,%s,%d,%.2f,u%05d,Mozilla/5.0 (X11; Linux x86_64)\n",
            when.c_str(), random() % 5 == 0 ? "POST" : "GET", path, status, latency(random),
            int(random() % 50000));
        if (size < 0) return 1;
        written += std::size_t(size);
    }
}
