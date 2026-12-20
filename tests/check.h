// Minimal self-contained test harness for SpikeBuster's pure-logic tests.
// No external dependencies, so the tests build anywhere CMake and a C++20
// compiler are available.
#pragma once

#include <cstdlib>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace sbtest {

struct TestCase {
    const char* name;
    std::function<void()> body;
};

inline std::vector<TestCase>& Registry() {
    static std::vector<TestCase> tests;
    return tests;
}

inline int& FailureCount() {
    static int failures = 0;
    return failures;
}

struct Registrar {
    Registrar(const char* name, std::function<void()> body) { Registry().push_back({name, std::move(body)}); }
};

inline std::string Narrow(const std::wstring& value) {
    std::string out;
    for (wchar_t c : value) out += (c >= 0x20 && c < 0x7F) ? static_cast<char>(c) : '?';
    return out;
}

template <class T> std::string Show(const T& value) { std::ostringstream s; s << value; return s.str(); }
inline std::string Show(const std::wstring& value) { return "L\"" + Narrow(value) + "\""; }
inline std::string Show(const wchar_t* value) { return Show(std::wstring(value)); }
inline std::string Show(bool value) { return value ? "true" : "false"; }

// The seed for generated inputs (property tests): fixed, so a failure repeats; FLATLINE_TEST_SEED=<n> tries others.
inline unsigned Seed() {
    static const unsigned seed = [] {
        std::string text;
#ifdef _WIN32
        char* value = nullptr;
        size_t size = 0;
        if (_dupenv_s(&value, &size, "FLATLINE_TEST_SEED") == 0 && value) text = value;
        std::free(value);
#else
        if (const char* value = std::getenv("FLATLINE_TEST_SEED")) text = value;
#endif
        return text.empty() ? 20261207u : static_cast<unsigned>(std::strtoul(text.c_str(), nullptr, 10));
    }();
    return seed;
}

inline void Fail(const char* file, int line, const std::string& message) {
    ++FailureCount();
    std::cerr << file << "(" << line << "): FAILED: " << message << "\n";
}

} // namespace sbtest

#define SB_CONCAT_INNER(a, b) a##b
#define SB_CONCAT(a, b) SB_CONCAT_INNER(a, b)

#define TEST(name)                                                                    \
    static void SB_CONCAT(sbtest_body_, name)();                                      \
    static ::sbtest::Registrar SB_CONCAT(sbtest_reg_, name)(#name, &SB_CONCAT(sbtest_body_, name)); \
    static void SB_CONCAT(sbtest_body_, name)()

#define CHECK(expr)                                                                   \
    do { if (!(expr)) ::sbtest::Fail(__FILE__, __LINE__, "CHECK(" #expr ")"); } while (0)

#define CHECK_EQ(actual, expected)                                                    \
    do {                                                                              \
        const auto& sb_a = (actual);                                                  \
        const auto& sb_e = (expected);                                                \
        if (!(sb_a == sb_e))                                                          \
            ::sbtest::Fail(__FILE__, __LINE__, "CHECK_EQ(" #actual ", " #expected "): got " + \
                ::sbtest::Show(sb_a) + ", expected " + ::sbtest::Show(sb_e));         \
    } while (0)
