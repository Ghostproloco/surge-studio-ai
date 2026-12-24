// Informe de diagnostico (1.0.1). Recoge datos en el hilo de la interfaz, ejecuta las autopruebas en un trabajo
// y escribe SURGE_WINDOWS_DIAGNOSTICS.txt en la carpeta de documentos de SURGE STUDIO AI.
#include <SDL.h>

#include "services/diagnostics/diagnostics.h"
#include "services/export/mp3_writer.h"
#include "services/util/sysinfo.h"
#include "ui/app.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"
#include "surge_version.h"

namespace surge {
using namespace theme;

void App::exportDiagnostics() {
    if (diagRunning_ || platform::kIsWeb) return;
    diagRunning_ = true;
    DiagnosticsInput in;
    in.appVersion = SURGE_VERSION_STRING;
#if defined(_WIN32)
    in.buildInfo = "Windows x64";
#elif defined(__linux__)
    in.buildInfo = "Linux";
#else
    in.buildInfo = "otro";
#endif
#ifdef __VERSION__
    in.buildInfo += std::string(", compilador ") + __VERSION__;
#endif
    in.buildInfo += std::string(", ") + __DATE__;
    const SystemInfo si = querySystemInfo();
    in.os = si.os;
    in.cpuThreads = si.cpuThreads;
    in.ramBytes = si.totalRamBytes;
    in.processRamBytes = processMemoryBytes();
    {
        fs::path probe = pathFromUtf8(settings_.projectsDir);
        std::error_code ec;
        while (!probe.empty() && !fs::exists(probe, ec)) probe = probe.parent_path();
        in.diskFreeBytes = freeDiskBytes(probe.empty() ? fs::current_path(ec) : probe);
    }
    in.gpus = listGpuAdapters();
    in.glRenderer = glRenderer_;
    in.uiScale = settings_.uiScale;
    in.dpiScale = dpiScale_;
    if (window_) SDL_GetWindowSize(window_, &in.windowW, &in.windowH);
    const auto st = engine_.stats();
    in.audioRunning = st.running;
    in.audioNull = st.nullBackend;
    in.audioBackend = st.backend;
    in.outputDevice = st.deviceName;
    in.inputDevice = st.inputRunning ? st.inputDeviceName : "";
    in.inputError = st.inputError;
    in.sampleRate = st.sampleRate;
    in.bufferFrames = st.bufferFrames;
    in.requestedBuffer = settings_.bufferFrames;
    in.outLatencyMs = st.reportedOutputLatencyMs;
    in.inLatencyMs = st.reportedInputLatencyMs;
    // Solo vale si se midio con la configuracion actual (salida, entrada, frecuencia y bufer).
    in.measuredLatencyFrames = settings_.measuredLatencyKey == latencyKey() ? settings_.measuredLatency : -1;
    in.callbacks = st.callbacks;
    in.overloads = st.overloads;
    in.cpuLoadPeak = st.cpuLoadPeak;
    voiceEnsurePaths();
    if (!vl_.installRead) voiceRefreshInstall();
    in.pythonChecked = vl_.pythonChecked;
    in.pythonOk = vl_.python.ok;
    in.pythonVersion = vl_.python.version;
    in.pythonError = vl_.python.error;
    in.engineInstalled = vl_.install.installed;
    in.engineOutdated = vl_.install.outdated;
    in.engineTorch = vl_.install.torch;
    in.engineDevice = vl_.install.device;
    in.engineFlavor = vl_.install.flavor;
    if (vl_.hwChecked && vl_.hw.ok) in.hwJson = voice::describeHw(vl_.hw);
    in.vst3Folders = int(settings_.vst3Folders.size());
    in.longPathsEnabled = longPathsEnabled(in.longPathsKnown);
    currentUserInfo(in.homeDir, in.userName);
    const fs::path outDir = defaultDocumentsDirectory();
    const fs::path work = voiceEngineDirectory().parent_path() / "diag-tmp";
    jobs_.submit("Diagnóstico del sistema", [this, in, outDir, work](Job& job) mutable -> std::function<void()> {
        in.mp3 = mp3Available(&in.mp3Why);
        if (in.mp3) in.mp3Version = mp3EncoderVersion();
        job.progress.store(0.2);
        in.tests = runSelfTests(work);
        std::error_code ec;
        fs::remove_all(work, ec);
        job.progress.store(0.9);
        const std::string text = buildDiagnosticsReport(in);
        fs::create_directories(outDir, ec);
        const fs::path out = outDir / diagnosticsFileName();
        std::string err;
        const bool ok = writeFileAtomic(out, text, err);
        int fails = 0;
        for (auto& t : in.tests) fails += (!t.ok && !t.skipped) ? 1 : 0;
        job.progress.store(1.0);
        return [this, ok, err, out, fails]() {
            diagRunning_ = false;
            if (!ok) {
                toast("No se pudo escribir el diagnóstico: " + err, kRed, 8);
                return;
            }
            toast(fails ? "Diagnóstico creado: " + std::to_string(fails) + " autoprueba(s) con fallo. Revisa el archivo."
                        : "Diagnóstico creado (autopruebas correctas). No contiene datos privados.",
                  fails ? kYellow : kGreen, 8);
            platform::revealInFileManager(pathToUtf8(out));
        };
    }, [this](const std::string&) { diagRunning_ = false; });
}

}  // namespace surge
