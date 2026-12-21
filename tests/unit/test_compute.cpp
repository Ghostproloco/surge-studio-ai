// Voice Lab 1.1 (CPU/GPU) y diagnostico 1.0.1.
#include <cstdlib>
#include <fstream>

#include "services/diagnostics/diagnostics.h"
#include "services/export/mp3_writer.h"
#include "services/util/gpu_detect.h"
#include "services/voice/voice_compute.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using json = nlohmann::json;

TEST(compute_peticion_con_dispositivo_precision_y_vram) {
    voice::ComputePrefs c;
    json r = {{"device", "auto"}};
    c.device = "cuda";
    c.precision = "bf16";
    c.vramPercent = 80;
    voice::applyCompute(r, c, true);
    CHECK(r["device"] == "cuda");
    CHECK(r["precision"] == "bf16");
    CHECK_NEAR(r["vram_fraction"].get<double>(), 0.8, 1e-9);
    // En CPU no hay limite de VRAM y fp16 pasa a fp32.
    c.device = "cpu";
    c.precision = "fp16";
    voice::applyCompute(r, c, true);
    CHECK(r["device"] == "cpu");
    CHECK(!r.contains("vram_fraction"));
    CHECK(r["precision"] == "fp32");
    // Valores raros -> predeterminados; sin entrenamiento no se pone precision.
    json q;
    c.device = "tpu";
    c.precision = "fp8";
    c.vramPercent = 100;
    voice::applyCompute(q, c, false);
    CHECK(q["device"] == "auto");
    CHECK(!q.contains("precision"));
    CHECK(!q.contains("vram_fraction"));  // 100 % = sin limite
    CHECK(voice::normalizeVramPercent(3) == 10);
    CHECK(voice::normalizeVramPercent(250) == 100);
}

TEST(compute_lote_recomendado_igual_que_el_trabajador) {
    // Misma tabla que recommend_batch en ai_worker/voice_worker.py (test_gpu.py la comprueba alli).
    CHECK(voice::recommendedBatch(0) == 4);
    CHECK(voice::recommendedBatch(3000) == 2);
    CHECK(voice::recommendedBatch(6000) == 4);
    CHECK(voice::recommendedBatch(8000) == 6);
    CHECK(voice::recommendedBatch(11000) == 8);
    CHECK(voice::recommendedBatch(16000) == 12);
    CHECK(voice::recommendedBatch(24000) == 16);
}

TEST(compute_lee_el_resultado_hw) {
    voice::HwInfo h;
    CHECK(!voice::parseHwResult(json::object(), h));
    json cpu = json::parse(R"({"python":"3.13.2","os":"Windows","cpu_threads":8,
                               "gpu":{"available":false,"build_cuda":null,"torch":"2.16.0"}})");
    CHECK(voice::parseHwResult(cpu, h));
    CHECK(h.ok && !h.gpu && h.buildCuda.empty() && h.cpuThreads == 8 && h.name.empty());
    CHECK(voice::describeHw(h).find("motor instalado es el de CPU") != std::string::npos);
    json gpu = json::parse(R"({"python":"3.13.2","os":"Windows","cpu_threads":16,
        "gpu":{"available":true,"build_cuda":"12.8","name":"NVIDIA GeForce RTX 4060","capability":"8.9",
               "vram_total_mb":8188,"vram_free_mb":7300,"bf16":true,"driver":"576.02","recommended_batch":6}})");
    CHECK(voice::parseHwResult(gpu, h));
    CHECK(h.gpu && h.vramTotalMb == 8188 && h.vramFreeMb == 7300 && h.bf16 && h.recommendedBatch == 6);
    CHECK(voice::describeHw(h).find("RTX 4060") != std::string::npos);
    CHECK(h.supported);
    json old = json::parse(R"({"cpu_threads":4,"gpu":{"available":true,"build_cuda":"13.2","name":"GTX 1060",
        "capability":"6.1","vram_total_mb":6144,"supported":false,
        "unsupported_reason":"La GPU GTX 1060 (capacidad CUDA 6.1) es demasiado antigua."}})");
    CHECK(voice::parseHwResult(old, h));
    CHECK(h.gpu && !h.supported);
    CHECK(voice::describeHw(h).find("demasiado antigua") != std::string::npos);
    CHECK(voice::describeHw(h).find("CPU") != std::string::npos);
}

TEST(compute_motor_cuda_marca_y_paquetes) {
    auto dir = surgetest::tempDir("compute_flavor");
    auto p = voice::makePaths(dir / "VoiceEngine", dir / "app");
    fs::create_directories(p.requirements.parent_path());
    std::ofstream(p.requirements) << "torch==2.16.0\n";
    std::ofstream(p.worker) << "# trabajador\n";
#ifdef _WIN32
    CHECK(!voice::cudaFlavorAvailable(p));
    std::ofstream(p.requirements.parent_path() / "requirements-cuda.txt") << "torch==2.16.0+cu128\n";
    CHECK(voice::cudaFlavorAvailable(p));
    CHECK(voice::requirementsFor(p, voice::Flavor::Cuda).filename() == "requirements-cuda.txt");
#else
    // En Linux el PyTorch de PyPI ya trae CUDA: mismo archivo.
    CHECK(voice::cudaFlavorAvailable(p));
    CHECK(voice::requirementsFor(p, voice::Flavor::Cuda) == p.requirements);
#endif
    // Instalacion simulada del motor GPU: la marca guarda el tipo y lo compara con su archivo de paquetes.
    fs::create_directories(voice::envPython(p).parent_path());
    std::ofstream(voice::envPython(p)) << "";
    std::vector<std::vector<std::string>> calls;
    voice::ProcessRunner run = [&](const std::vector<std::string>& a, const std::function<void(const std::string&)>& on,
                                   const std::atomic<bool>*, int& code, int) {
        calls.push_back(a);
        code = 0;
        bool check = false, fetch = false;
        for (auto& x : a) {
            check = check || x == "check";
            fetch = fetch || x == "fetch-base";
        }
        if (fetch) on(R"({"event": "result", "base": {"ready": true}})");
        if (check)
            on(R"({"event": "result", "python": "3.13.2", "torch": "2.16.0+cu128", "device": "cuda", "base": {"ready": true}})");
        return true;
    };
    voice::PythonFound py;
    py.ok = true;
    py.cmd = {"python3"};
    std::string err;
    CHECK(voice::installEngine(p, py, run, nullptr, nullptr, err, "cuda"));
    auto st = voice::readInstallState(p);
    CHECK(st.installed && !st.outdated && st.flavor == "cuda" && st.device == "cuda");
    // pip recibio el archivo del motor GPU.
    bool sawReq = false;
    for (auto& c : calls)
        for (auto& x : c) sawReq = sawReq || x == pathToUtf8(voice::requirementsFor(p, voice::Flavor::Cuda));
    CHECK(sawReq);
    // Una marca antigua sin "flavor" se lee como motor CPU.
    std::ofstream(p.marker()) << R"({"version":"0.5.0","torch":"2.16.0","device":"cpu","requirements":"torch==2.16.0\n"})";
    st = voice::readInstallState(p);
    CHECK(st.installed && st.flavor == "cpu" && !st.outdated);
}

TEST(gpu_deteccion_no_inventa_tarjetas) {
    // En el contenedor de pruebas puede no haber ninguna; si las hay, tienen nombre y fabricante.
    for (auto& g : listGpuAdapters()) {
        CHECK(!g.name.empty());
        CHECK(std::string(gpuVendorName(g.vendorId)).size() > 0);
    }
    CHECK(std::string(gpuVendorName(0x10DE)) == "NVIDIA");
    CHECK(std::string(gpuVendorName(0x1002)) == "AMD");
    CHECK(std::string(gpuVendorName(0x8086)) == "Intel");
    CHECK(isNvidia({"RTX", 0x10DE, 0, false}));
    CHECK(!isNvidia({"Basic", 0x10DE, 0, true}));
}

TEST(diagnostico_anonimiza_rutas_y_usuario) {
#ifdef _WIN32
    const std::string home = "C:\\Users\\Ricardo";
    const std::string t = "Proyectos en C:\\Users\\Ricardo\\Documents y c:/users/ricardo/x; usuario Ricardo";
    const std::string a = anonymizeText(t, home, "Ricardo");
    CHECK(a.find("Ricardo") == std::string::npos && a.find("ricardo") == std::string::npos);
    CHECK(a.find("%USERPROFILE%\\Documents") != std::string::npos);
#else
    const std::string a = anonymizeText("En /home/ricardo/Music y usuario ricardo", "/home/ricardo", "ricardo");
    CHECK(a == "En ~/Music y usuario <usuario>");
#endif
    // Nombres de usuario muy cortos no se sustituyen (romperian palabras).
    CHECK(anonymizeText("ab cd", "", "ab") == "ab cd");
}

TEST(diagnostico_informe_sin_datos_privados) {
    DiagnosticsInput in;
    in.appVersion = "1.0.1";
    in.os = "Windows 11 (10.0, compilacion 26100)";
    in.homeDir = "/home/persona";
    in.userName = "persona";
    in.outputDevice = "Altavoces de persona";
    in.inputError = "No se pudo abrir /home/persona/x";
    in.gpus.push_back({"NVIDIA GeForce RTX 4060 Laptop GPU", 0x10DE, 8ull << 30, false});
    in.sampleRate = 48000;
    in.measuredLatencyFrames = 480;
    in.tests.push_back({"WAV", true, false, "ok"});
    in.tests.push_back({"MP3", false, true, "sin LAME"});
    in.tests.push_back({"FLAC", false, false, "fallo"});
    const std::string r = buildDiagnosticsReport(in);
    CHECK(r.find("persona") == std::string::npos);
    CHECK(r.find("RTX 4060") != std::string::npos);
    CHECK(r.find("10.0 ms (MEDIDA") != std::string::npos);
    CHECK(r.find("ESTIMADAS") != std::string::npos);
    CHECK(r.find("Resumen: 1 OK, 1 con fallo, 1 omitidas") != std::string::npos);
}

TEST(diagnostico_autopruebas_reales) {
    auto dir = surgetest::tempDir("diag_selftest");
#if defined(SURGE_TEST_LAME) && !defined(_WIN32)
    if (!std::getenv("SURGE_LAME_PATH") && fs::exists(SURGE_TEST_LAME)) setenv("SURGE_LAME_PATH", SURGE_TEST_LAME, 0);
#endif
    auto tests = runSelfTests(dir);
    CHECK(tests.size() == 6);
    for (auto& t : tests) {
        if (t.name.find("MP3") != std::string::npos && t.skipped) continue;  // sin LAME se omite (y lo dice)
        CHECK(t.ok);
        if (!t.ok) std::printf("    autoprueba fallida: %s - %s\n", t.name.c_str(), t.detail.c_str());
    }
    CHECK(!fs::exists(dir / "Prueba ñ á con espacios"));
}
