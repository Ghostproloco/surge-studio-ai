#include "services/util/sysinfo.h"

#include <cstdio>
#include <string>
#include <fstream>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#elif defined(__EMSCRIPTEN__)
#include <emscripten/heap.h>
#include <malloc.h>
#include <sys/utsname.h>
#include <unistd.h>
#else
#include <sys/utsname.h>
#include <unistd.h>
#endif

namespace surge {

SystemInfo querySystemInfo() {
    SystemInfo s;
    s.cpuThreads = int(std::thread::hardware_concurrency());
#ifdef _WIN32
    s.os = "Windows";
    {
        // Version real (GetVersionEx miente desde Windows 8.1 sin manifiesto): RtlGetVersion de ntdll.
        using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
        if (HMODULE nt = GetModuleHandleW(L"ntdll.dll")) {
            auto fn = reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(GetProcAddress(nt, "RtlGetVersion")));
            OSVERSIONINFOW v{};
            v.dwOSVersionInfoSize = sizeof v;
            if (fn && fn(&v) == 0) {
                const bool win11 = v.dwMajorVersion == 10 && v.dwBuildNumber >= 22000;
                s.os = std::string(win11 ? "Windows 11" : (v.dwMajorVersion == 10 ? "Windows 10" : "Windows")) + " (" +
                       std::to_string(v.dwMajorVersion) + "." + std::to_string(v.dwMinorVersion) + ", compilacion " +
                       std::to_string(v.dwBuildNumber) + ")";
            }
        }
    }
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof ms;
    if (GlobalMemoryStatusEx(&ms)) s.totalRamBytes = ms.ullTotalPhys;
#else
    utsname u{};
    if (uname(&u) == 0) s.os = std::string(u.sysname) + " " + u.release;
    long pages = sysconf(_SC_PHYS_PAGES), psize = sysconf(_SC_PAGE_SIZE);
    if (pages > 0 && psize > 0) s.totalRamBytes = uint64_t(pages) * uint64_t(psize);
#endif
    return s;
}

uint64_t processMemoryBytes() {
#ifdef __EMSCRIPTEN__
    return uint64_t(emscripten_get_heap_size());  // memoria reservada por el modulo WebAssembly
#elif defined(_WIN32)
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc)) return pmc.WorkingSetSize;
    return 0;
#else
    std::ifstream f("/proc/self/statm");
    uint64_t size = 0, resident = 0;
    if (f >> size >> resident) return resident * uint64_t(sysconf(_SC_PAGE_SIZE));
    return 0;
#endif
}

uint64_t freeMemoryBytes() {
#ifdef __EMSCRIPTEN__
    // Lo que aun puede crecer la memoria del modulo mas los huecos que ya tiene.
    const uint64_t most = emscripten_get_heap_max(), now = emscripten_get_heap_size();
    return (most > now ? most - now : 0) + uint64_t(mallinfo().fordblks);
#elif defined(_WIN32)
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof ms;
    return GlobalMemoryStatusEx(&ms) ? ms.ullAvailPageFile : 0;
#else
    std::ifstream f("/proc/meminfo");
    std::string key, unit;
    uint64_t kb = 0, sum = 0;
    while (f >> key >> kb) {
        if (key == "MemAvailable:" || key == "SwapFree:") sum += kb * 1024;
        std::getline(f, unit);
    }
    return sum;
#endif
}

std::string memoryShortage(uint64_t bytes) {
    constexpr uint64_t kRoom = uint64_t(48) << 20;  // para el resto del programa
    const uint64_t left = freeMemoryBytes();
    if (left == 0 || bytes + kRoom <= left) return {};
    return "No cabe en la memoria: hacen falta " + formatBytes(bytes) + " y quedan " + formatBytes(left > kRoom ? left - kRoom : 0) +
#ifdef __EMSCRIPTEN__
           ". En el navegador el tope es de 2 GB; la app de PC no lo tiene.";
#else
           ". Cierra otros programas y vuelve a probar.";
#endif
}

uint64_t freeDiskBytes(const fs::path& path) {
    std::error_code ec;
    auto sp = fs::space(path, ec);
    return ec ? 0 : sp.available;
}

std::string formatBytes(uint64_t b) {
    char buf[32];
    if (b >= (1ull << 30))
        std::snprintf(buf, sizeof buf, "%.1f GB", double(b) / double(1ull << 30));
    else if (b >= (1ull << 20))
        std::snprintf(buf, sizeof buf, "%.0f MB", double(b) / double(1ull << 20));
    else
        std::snprintf(buf, sizeof buf, "%.0f KB", double(b) / 1024.0);
    for (char* c = buf; *c; ++c)
        if (*c == '.') *c = ',';
    return buf;
}

}  // namespace surge
