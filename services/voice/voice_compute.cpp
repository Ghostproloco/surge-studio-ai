#include "services/voice/voice_compute.h"

#include <algorithm>
#include <cstdio>

namespace surge::voice {

using json = nlohmann::json;

std::string normalizeDevice(const std::string& d) { return (d == "cpu" || d == "cuda") ? d : "auto"; }

std::string normalizePrecision(const std::string& p) {
    return (p == "fp32" || p == "fp16" || p == "bf16") ? p : "auto";
}

int normalizeVramPercent(int pct) { return std::clamp(pct, 10, 100); }

void applyCompute(json& req, const ComputePrefs& c, bool training) {
    const std::string dev = normalizeDevice(c.device);
    req["device"] = dev;
    const int pct = normalizeVramPercent(c.vramPercent);
    if (dev != "cpu" && pct < 100)
        req["vram_fraction"] = pct / 100.0;
    else
        req.erase("vram_fraction");
    if (training) {
        std::string prec = normalizePrecision(c.precision);
        if (dev == "cpu" && prec == "fp16") prec = "fp32";  // fp16 solo existe en GPU
        req["precision"] = prec;
    }
}

int recommendedBatch(int vramMb) {
    if (vramMb <= 0) return 4;
    const int limits[][2] = {{4096, 2}, {6144, 4}, {8192, 6}, {12288, 8}, {16384, 12}};
    for (auto& l : limits)
        if (vramMb < l[0]) return l[1];
    return 16;
}

bool parseHwResult(const json& r, HwInfo& h) {
    h = HwInfo{};
    if (!r.is_object() || !r.contains("gpu") || !r["gpu"].is_object()) {
        h.error = "Respuesta del motor no valida";
        return false;
    }
    h.ok = true;
    h.python = r.value("python", std::string());
    h.os = r.value("os", std::string());
    h.cpuThreads = r.value("cpu_threads", 0);
    const json& g = r["gpu"];
    h.gpu = g.value("available", false);
    if (g.contains("build_cuda") && g["build_cuda"].is_string()) h.buildCuda = g["build_cuda"].get<std::string>();
    if (h.gpu) {
        h.name = g.value("name", std::string());
        h.capability = g.value("capability", std::string());
        h.driver = g.value("driver", std::string());
        h.vramTotalMb = g.value("vram_total_mb", 0);
        h.vramFreeMb = g.value("vram_free_mb", 0);
        h.bf16 = g.value("bf16", false);
        h.supported = g.value("supported", true);
        h.unsupportedReason = g.value("unsupported_reason", std::string());
        h.recommendedBatch = g.value("recommended_batch", recommendedBatch(h.vramFreeMb ? h.vramFreeMb : h.vramTotalMb));
    }
    return true;
}

std::string describeHw(const HwInfo& h) {
    if (!h.ok) return "Sin datos" + (h.error.empty() ? std::string() : ": " + h.error);
    char b[256];
    if (h.gpu && !h.supported)
        return h.unsupportedReason.empty() ? "GPU " + h.name + " no compatible con este motor: se usara la CPU."
                                           : h.unsupportedReason + " Se usara la CPU.";
    if (h.gpu) {
        std::snprintf(b, sizeof b, "GPU %s (%.1f GB, %.1f GB libres, CUDA %s)", h.name.c_str(), h.vramTotalMb / 1024.0,
                      h.vramFreeMb / 1024.0, h.buildCuda.c_str());
        return b;
    }
    if (h.buildCuda.empty()) return "CPU (" + std::to_string(h.cpuThreads) + " hilos). El motor instalado es el de CPU.";
    return "CPU (" + std::to_string(h.cpuThreads) + " hilos). PyTorch con CUDA " + h.buildCuda +
           " no encuentra una GPU NVIDIA utilizable.";
}

const char* flavorKey(Flavor f) { return f == Flavor::Cuda ? "cuda" : "cpu"; }
Flavor flavorFromKey(const std::string& k) { return k == "cuda" ? Flavor::Cuda : Flavor::Cpu; }

fs::path requirementsFor(const Paths& p, Flavor f) {
#ifdef _WIN32
    if (f == Flavor::Cuda) return p.requirements.parent_path() / "requirements-cuda.txt";
#else
    (void)f;
#endif
    return p.requirements;
}

bool cudaFlavorAvailable(const Paths& p) {
    std::error_code ec;
    return fs::is_regular_file(requirementsFor(p, Flavor::Cuda), ec);
}

}  // namespace surge::voice
