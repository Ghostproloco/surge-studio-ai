#include "services/util/gpu_detect.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#include <dxgi.h>
#elif !defined(__EMSCRIPTEN__)
#include <filesystem>
#endif

namespace surge {

const char* gpuVendorName(uint32_t v) {
    switch (v) {
        case 0x10DE: return "NVIDIA";
        case 0x1002: case 0x1022: return "AMD";
        case 0x8086: return "Intel";
        case 0x106B: return "Apple";
        default: return "Otro";
    }
}

bool isNvidia(const GpuAdapter& a) { return a.vendorId == 0x10DE && !a.software; }

bool tooOldForCuda(const std::string& name) {
    std::string n;
    for (const char c : name) n += char(std::toupper(static_cast<unsigned char>(c)));
    const auto has = [&](const char* w) { return n.find(w) != std::string::npos; };
    // El numero que va detras de 'word' ("GTX 1060", "GTX1060 Ti"): -1 si no lo hay.
    const auto after = [&](const char* word) {
        const size_t at = n.find(word);
        if (at == std::string::npos) return -1;
        size_t i = at + std::string(word).size();
        while (i < n.size() && n[i] == ' ') ++i;
        int v = -1;
        for (; i < n.size() && std::isdigit(static_cast<unsigned char>(n[i])); ++i) v = std::max(v, 0) * 10 + (n[i] - '0');
        return v;
    };
    if (has("RTX")) return false;
    if (const int gtx = after("GTX"); gtx >= 0) return gtx < 1600;
    if (has("TITAN")) return true;                       // X, Xp, Z, V: la TITAN RTX ya ha salido arriba
    if (const int mx = after(" MX"); mx >= 0) return mx < 450;
    if (const int gt = after(" GT "); gt >= 0) return true;   // GT 710, GT 730, GT 1030
    if (has("QUADRO")) return !has("QUADRO T");          // K, M, P, GV100
    if (has("TESLA")) return !has("TESLA T4");
    if (const int m = after("GEFORCE"); m >= 100 && m < 1000) return true;   // 840M, 920MX, 940M
    return false;
}

#ifdef _WIN32
static std::string wideToUtf8(const wchar_t* w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(size_t(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

std::vector<GpuAdapter> listGpuAdapters() {
    std::vector<GpuAdapter> out;
    // Se carga dxgi.dll en tiempo de ejecucion: si no existe (Windows muy recortado), no hay lista.
    HMODULE dll = LoadLibraryW(L"dxgi.dll");
    if (!dll) return out;
    using CreateFn = HRESULT(WINAPI*)(REFIID, void**);
    auto create = reinterpret_cast<CreateFn>(reinterpret_cast<void*>(GetProcAddress(dll, "CreateDXGIFactory1")));
    IDXGIFactory1* f = nullptr;
    if (create && SUCCEEDED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&f))) && f) {
        IDXGIAdapter1* a = nullptr;
        for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 d{};
            if (SUCCEEDED(a->GetDesc1(&d))) {
                GpuAdapter g;
                g.name = wideToUtf8(d.Description);
                g.vendorId = d.VendorId;
                g.dedicatedVramBytes = uint64_t(d.DedicatedVideoMemory);
                g.software = (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
                out.push_back(g);
            }
            a->Release();
        }
        f->Release();
    }
    FreeLibrary(dll);
    return out;
}
#elif defined(__EMSCRIPTEN__)
std::vector<GpuAdapter> listGpuAdapters() { return {}; }
#else
static std::string readFirstLine(const std::filesystem::path& p) {
    std::ifstream f(p);
    std::string s;
    std::getline(f, s);
    return s;
}

std::vector<GpuAdapter> listGpuAdapters() {
    namespace fs = std::filesystem;
    std::vector<GpuAdapter> out;
    std::error_code ec;
    // Nombres de las NVIDIA segun su driver.
    std::vector<std::string> nvNames;
    for (auto& e : fs::directory_iterator("/proc/driver/nvidia/gpus", ec)) {
        std::ifstream f(e.path() / "information");
        std::string line;
        while (std::getline(f, line))
            if (line.rfind("Model:", 0) == 0) {
                std::string n = line.substr(6);
                n.erase(0, n.find_first_not_of(" \t"));
                nvNames.push_back(n);
            }
    }
    size_t nv = 0;
    std::vector<fs::path> cards;
    for (auto& e : fs::directory_iterator("/sys/class/drm", ec)) {
        const std::string n = e.path().filename().string();
        if (n.rfind("card", 0) == 0 && n.find('-') == std::string::npos) cards.push_back(e.path());
    }
    std::sort(cards.begin(), cards.end());
    for (auto& c : cards) {
        const std::string vend = readFirstLine(c / "device" / "vendor");
        if (vend.empty()) continue;
        GpuAdapter g;
        g.vendorId = uint32_t(std::stoul(vend, nullptr, 16));
        const std::string dev = readFirstLine(c / "device" / "device");
        if (g.vendorId == 0x10DE && nv < nvNames.size())
            g.name = nvNames[nv++];
        else
            g.name = std::string(gpuVendorName(g.vendorId)) + " (dispositivo " + dev + ")";
        const std::string vram = readFirstLine(c / "device" / "mem_info_vram_total");  // AMD
        if (!vram.empty()) g.dedicatedVramBytes = std::stoull(vram);
        out.push_back(g);
    }
    // Driver NVIDIA sin entrada en /sys (contenedores): se listan sus nombres.
    for (; nv < nvNames.size(); ++nv) out.push_back({nvNames[nv], 0x10DE, 0, false});
    return out;
}
#endif

}  // namespace surge
