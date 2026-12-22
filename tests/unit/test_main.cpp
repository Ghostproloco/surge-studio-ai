#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "test_framework.h"

namespace surgetest {
std::vector<TestCase>& registry() {
    static std::vector<TestCase> r;
    return r;
}
int g_failures = 0;
const char* g_current = "";
}  // namespace surgetest

// surge_tests                 todas
// surge_tests afina           las que llevan ese texto en el nombre
// surge_tests --parte 2/4     una de cada cuatro, para repartirlas entre varios procesos (cada uno con su TMPDIR)
int main(int argc, char** argv) {
    using namespace surgetest;
    const char* filter = nullptr;
    int part = 1, parts = 1;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--parte") == 0) {
            if (i + 1 >= argc || std::sscanf(argv[++i], "%d/%d", &part, &parts) != 2 || parts < 1 || part < 1 || part > parts) {
                std::fprintf(stderr, "Uso: surge_tests [texto] [--parte k/n]\n");
                return 2;
            }
        } else {
            filter = argv[i];
        }
    }
    int run = 0, failedTests = 0, index = 0;
    for (auto& t : registry()) {
        if (filter && !std::strstr(t.name, filter)) continue;
        if (index++ % parts != part - 1) continue;
        g_current = t.name;
        int before = g_failures;
        const auto t0 = std::chrono::steady_clock::now();
        t.fn();
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        ++run;
        bool ok = g_failures == before;
        if (!ok) ++failedTests;
        std::printf(secs >= 1 ? "[%s] %s (%.1f s)\n" : "[%s] %s\n", ok ? " OK " : "FALLO", t.name, secs);
        std::fflush(stdout);
    }
    std::printf("\n%d pruebas ejecutadas, %d con fallos, %d comprobaciones fallidas\n", run, failedTests, g_failures);
    return g_failures == 0 ? 0 : 1;
}
