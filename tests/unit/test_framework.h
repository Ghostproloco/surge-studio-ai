#pragma once
// Marco de pruebas minimo y sin dependencias.
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace surgetest {

struct TestCase {
    const char* name;
    std::function<void()> fn;
};

std::vector<TestCase>& registry();
extern int g_failures;
extern const char* g_current;

struct Registrar {
    Registrar(const char* n, std::function<void()> f) { registry().push_back({n, std::move(f)}); }
};

}  // namespace surgetest

#define SURGE_CAT2(a, b) a##b
#define SURGE_CAT(a, b) SURGE_CAT2(a, b)
#define TEST(name)                                                                        \
    static void name();                                                                   \
    static surgetest::Registrar SURGE_CAT(reg_, name)(#name, &name);                      \
    static void name()

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::printf("  FALLO %s:%d en %s: %s\n", __FILE__, __LINE__, surgetest::g_current, #cond); \
            ++surgetest::g_failures;                                                      \
        }                                                                                 \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                                             \
    do {                                                                                  \
        double _a = double(a), _b = double(b);                                            \
        if (!(std::fabs(_a - _b) <= double(tol))) {                                       \
            std::printf("  FALLO %s:%d en %s: %s = %.9g, esperado %.9g (tol %.3g)\n", __FILE__, __LINE__, \
                        surgetest::g_current, #a, _a, _b, double(tol));                   \
            ++surgetest::g_failures;                                                      \
        }                                                                                 \
    } while (0)
