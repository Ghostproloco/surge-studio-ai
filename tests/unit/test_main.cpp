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

int main(int argc, char** argv) {
    using namespace surgetest;
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int run = 0, failedTests = 0;
    for (auto& t : registry()) {
        if (filter && !std::strstr(t.name, filter)) continue;
        g_current = t.name;
        int before = g_failures;
        t.fn();
        ++run;
        bool ok = g_failures == before;
        if (!ok) ++failedTests;
        std::printf("[%s] %s\n", ok ? " OK " : "FALLO", t.name);
    }
    std::printf("\n%d pruebas ejecutadas, %d con fallos, %d comprobaciones fallidas\n", run, failedTests, g_failures);
    return g_failures == 0 ? 0 : 1;
}
