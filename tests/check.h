// What the tests need of a test framework
#pragma once

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>

inline int failures = 0;

inline void note() {}
template <class... T>
void note(const char *format, T... values)
{
    if constexpr (sizeof...(values) == 0)
        std::fputs(format, stdout);
    else
        std::printf(format, values...);
}

#define CHECK(condition, ...)                                                                                                              \
    do {                                                                                                                                   \
        if (!(condition)) {                                                                                                                \
            if (++failures <= 20) {                                                                                                        \
                std::printf("%s:%d: %s   ", __FILE__, __LINE__, #condition);                                                               \
                note(__VA_ARGS__);                                                                                                         \
                std::printf("\n");                                                                                                         \
            }                                                                                                                              \
        }                                                                                                                                  \
    } while (false)

inline int runCases(const std::map<std::string, std::function<void()>> &cases, const std::string &name)
{
    for (const auto &[key, test] : cases)
        if (name == "all" || name == key) {
            const int before = failures;
            test();
            std::printf("%-20s %s\n", key.c_str(), failures == before ? "ok" : "FAILED");
            // A Debug build on Windows can lose this at the end while threads of XvParallel still run
            std::fflush(stdout);
        }
    if (name != "all" && !cases.contains(name)) {
        std::printf("There is no test %s\n", name.c_str());
        return 2;
    }
    return failures ? 1 : 0;
}
