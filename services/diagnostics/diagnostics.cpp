#include "services/diagnostics/diagnostics.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

#include "engine/audio/media_decoder.h"
#include "services/export/flac_writer.h"
#include "services/export/mp3_writer.h"
#include "services/export/wav_writer.h"
#include "services/util/sysinfo.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace surge {

const char* diagnosticsFileName() {
#ifdef _WIN32
    return "SURGE_WINDOWS_DIAGNOSTICS.txt";
#else
    return "SURGE_DIAGNOSTICS.txt";
#endif
}

static void replaceAll(std::string& s, const std::string& a, const std::string& b, bool icase) {
    if (a.empty()) return;
    auto lower = [](std::string x) {
        for (auto& c : x) c = char(std::tolower(static_cast<unsigned char>(c)));
        return x;
    };
    const std::string la = icase ? lower(a) : a;
    size_t pos = 0;
    while (true) {
        const std::string hay = icase ? lower(s) : s;
        pos = hay.find(la, pos);
        if (pos == std::string::npos) break;
        s.replace(pos, a.size(), b);
        pos += b.size();
    }
}

std::string anonymizeText(const std::string& text, const std::string& homeDir, const std::string& userName) {
    std::string s = text;
#ifdef _WIN32
    const bool icase = true;
    const std::string homeTag = "%USERPROFILE%";
#else
    const bool icase = false;
    const std::string homeTag = "~";
#endif
    if (homeDir.size() > 3) {
        replaceAll(s, homeDir, homeTag, icase);
        std::string alt = homeDir;  // con la otra barra
        for (auto& c : alt) c = c == '\\' ? '/' : (c == '/' ? '\\' : c);
        replaceAll(s, alt, homeTag, icase);
    }
    if (userName.size() >= 3) replaceAll(s, userName, "<usuario>", icase);
    return s;
}

void currentUserInfo(std::string& homeDir, std::string& userName) {
#ifdef _WIN32
    auto env = [](const wchar_t* k) {
        wchar_t buf[1024];
        DWORD n = GetEnvironmentVariableW(k, buf, 1024);
        if (n == 0 || n >= 1024) return std::string();
        int m = WideCharToMultiByte(CP_UTF8, 0, buf, int(n), nullptr, 0, nullptr, nullptr);
        std::string s(size_t(m), '\0');
        WideCharToMultiByte(CP_UTF8, 0, buf, int(n), s.data(), m, nullptr, nullptr);
        return s;
    };
    homeDir = env(L"USERPROFILE");
    userName = env(L"USERNAME");
#else
    const char* h = std::getenv("HOME");
    const char* u = std::getenv("USER");
    homeDir = h ? h : "";
    userName = u ? u : "";
#endif
}

bool longPathsEnabled(bool& known) {
    known = false;
#ifdef _WIN32
    DWORD v = 0, sz = sizeof v;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\FileSystem", L"LongPathsEnabled",
                     RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS) {
        known = true;
        return v != 0;
    }
#endif
    return false;
}

// --------------------------------------------------------------------------------------------
// Autopruebas
// --------------------------------------------------------------------------------------------

static AudioBuffer testTone(int rate, double seconds) {
    AudioBuffer b;
    b.allocate(2, int64_t(rate * seconds), rate);
    for (int64_t i = 0; i < b.frames; ++i) {
        const float v = 0.5f * float(std::sin(2.0 * 3.14159265358979 * 440.0 * double(i) / rate));
        b.channels[0][size_t(i)] = v;
        b.channels[1][size_t(i)] = -v;
    }
    return b;
}

static double maxDiff(const AudioBuffer& a, const AudioBuffer& b) {
    if (a.numChannels() != b.numChannels() || a.frames != b.frames) return 1e9;
    double m = 0;
    for (int c = 0; c < a.numChannels(); ++c)
        for (int64_t i = 0; i < a.frames; ++i)
            m = std::max(m, double(std::fabs(a.channels[size_t(c)][size_t(i)] - b.channels[size_t(c)][size_t(i)])));
    return m;
}

std::vector<SelfTest> runSelfTests(const fs::path& workDir) {
    std::vector<SelfTest> out;
    std::error_code ec;
    const fs::path dir = workDir / pathFromUtf8("Prueba ñ á con espacios");
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    {
        SelfTest t{"Carpeta con tildes y espacios", !ec, false, ec ? ec.message() : "creada"};
        out.push_back(t);
        if (ec) return out;
    }
    const AudioBuffer tone = testTone(48000, 1.0);
    // WAV de 32 bits flotante: ida y vuelta exacta.
    {
        SelfTest t{"WAV: escribir y leer (canción ñ.wav)", false, false, ""};
        std::string err;
        const fs::path f = dir / pathFromUtf8("canción ñ.wav");
        WavWriteOptions o;
        o.format = WavFormat::Float32;
        if (!writeWav(f, tone, o, err)) {
            t.detail = "no se pudo escribir: " + err;
        } else if (auto back = decodeMedia(f, 0, err); !back) {
            t.detail = "no se pudo leer: " + err;
        } else {
            const double d = maxDiff(tone, *back);
            t.ok = d < 1e-6;
            char b[96];
            std::snprintf(b, sizeof b, "%lld muestras, diferencia maxima %.2g", (long long)back->frames, d);
            t.detail = b;
        }
        out.push_back(t);
    }
    // FLAC 24 bits sin dither: sin perdida respecto al WAV de 24 bits.
    {
        SelfTest t{"FLAC: escribir y leer (sin perdida)", false, false, ""};
        std::string err;
        const fs::path f = dir / pathFromUtf8("prueba flac ñ.flac");
        WavWriteOptions o;
        o.format = WavFormat::Pcm24;
        o.dither = false;
        if (!writeFlac(f, tone, o, err)) {
            t.detail = "no se pudo escribir: " + err;
        } else if (auto back = decodeMedia(f, 0, err); !back) {
            t.detail = "no se pudo leer: " + err;
        } else {
            const double d = maxDiff(tone, *back);
            t.ok = d < 2.0 / 8388608.0;  // cuantizacion de 24 bits
            char b[96];
            std::snprintf(b, sizeof b, "diferencia maxima %.2g (24 bits)", d);
            t.detail = b;
        }
        out.push_back(t);
    }
    // MP3 con LAME, si esta.
    {
        SelfTest t{"MP3: codificar y leer (LAME)", false, false, ""};
        std::string why, err;
        if (!mp3Available(&why)) {
            t.skipped = true;
            t.detail = "LAME no disponible: " + why;
        } else {
            const fs::path f = dir / pathFromUtf8("prueba mp3 ñ.mp3");
            Mp3Options o;
            o.title = "Prueba ñ";
            if (!writeMp3(f, tone, o, err)) {
                t.detail = "no se pudo codificar: " + err;
            } else if (auto back = decodeMedia(f, 48000, err); !back) {
                t.detail = "no se pudo leer: " + err;
            } else {
                const double dur = back->durationSeconds();
                const float pk = back->peakAbs();
                t.ok = std::fabs(dur - 1.0) < 0.06 && pk > 0.4f && pk < 0.6f;
                char b[96];
                std::snprintf(b, sizeof b, "%.3f s, pico %.3f", dur, double(pk));
                t.detail = b;
            }
        }
        out.push_back(t);
    }
    // Ruta larga (mas de 260 caracteres).
    {
        SelfTest t{"Ruta de mas de 260 caracteres", false, false, ""};
        fs::path p = dir;
        while (pathToUtf8(p).size() < 280) p /= "carpeta_larga_de_prueba";
        fs::create_directories(p, ec);
        std::string err;
        WavWriteOptions o;
        o.format = WavFormat::Pcm16;
        AudioBuffer small = testTone(48000, 0.05);
        if (ec) {
            t.detail = "no se pudo crear: " + ec.message();
        } else if (!writeWav(p / "x.wav", small, o, err)) {
            t.detail = "no se pudo escribir: " + err;
        } else {
            t.ok = fs::exists(p / "x.wav", ec);
            t.detail = std::to_string(pathToUtf8(p / "x.wav").size()) + " caracteres";
        }
        out.push_back(t);
    }
    fs::remove_all(dir, ec);
    out.push_back({"Limpieza de la carpeta de prueba", !fs::exists(dir), false, ""});
    return out;
}

// --------------------------------------------------------------------------------------------
// Informe
// --------------------------------------------------------------------------------------------

std::string buildDiagnosticsReport(const DiagnosticsInput& in) {
    std::ostringstream o;
    auto line = [&](const char* k, const std::string& v) { o << "  " << k << ": " << v << "\n"; };
    auto yes = [](bool b) { return std::string(b ? "si" : "no"); };
    char b[160];
    o << "SURGE STUDIO AI - informe de diagnostico\n";
    o << "RICJURAM STUDIOS. Este archivo no contiene audio, proyectos, modelos ni rutas personales.\n\n";
    o << "[Programa]\n";
    line("Version", in.appVersion);
    line("Compilacion", in.buildInfo);
    o << "\n[Sistema]\n";
    line("Sistema operativo", in.os);
    line("Hilos de CPU", std::to_string(in.cpuThreads));
    line("RAM total", formatBytes(in.ramBytes));
    line("RAM de SURGE", formatBytes(in.processRamBytes));
    line("Espacio libre (carpeta de proyectos)", formatBytes(in.diskFreeBytes));
    if (in.longPathsKnown) line("Rutas largas de Windows (LongPathsEnabled)", yes(in.longPathsEnabled));
    o << "\n[Pantalla]\n";
    std::snprintf(b, sizeof b, "%d x %d", in.windowW, in.windowH);
    line("Ventana", b);
    std::snprintf(b, sizeof b, "sistema %.2f, interfaz %.2f", double(in.dpiScale), double(in.uiScale));
    line("Escala", b);
    line("OpenGL", in.glRenderer.empty() ? "-" : in.glRenderer);
    o << "\n[Tarjetas graficas (detectadas por el sistema)]\n";
    if (in.gpus.empty()) o << "  Ninguna detectada\n";
    for (auto& g : in.gpus) {
        std::snprintf(b, sizeof b, "  - %s | %s | VRAM %s%s\n", g.name.c_str(), gpuVendorName(g.vendorId),
                      g.dedicatedVramBytes ? formatBytes(g.dedicatedVramBytes).c_str() : "desconocida",
                      g.software ? " | por software" : "");
        o << b;
    }
    o << "\n[Audio]\n";
    line("Motor", in.audioRunning ? (in.audioNull ? "activo SIN hardware (silencioso)" : "activo") : "detenido");
    line("Backend", in.audioBackend.empty() ? "-" : in.audioBackend);
    line("Salida", in.outputDevice.empty() ? "-" : in.outputDevice);
    std::snprintf(b, sizeof b, "%d Hz, bufer concedido %d (pedido %d)", in.sampleRate, in.bufferFrames, in.requestedBuffer);
    line("Formato", b);
    std::snprintf(b, sizeof b, "salida %.1f ms, entrada %.1f ms (ESTIMADAS por el bufer, no medidas)", in.outLatencyMs,
                  in.inLatencyMs);
    line("Latencia", b);
    if (in.measuredLatencyFrames >= 0 && in.sampleRate > 0) {
        std::snprintf(b, sizeof b, "%lld muestras = %.1f ms (MEDIDA de ida y vuelta)", (long long)in.measuredLatencyFrames,
                      1000.0 * double(in.measuredLatencyFrames) / in.sampleRate);
        line("Latencia medida", b);
    } else {
        line("Latencia medida", "sin medir con esta configuracion");
    }
    line("Entrada", in.inputDevice.empty() ? (in.inputError.empty() ? "cerrada" : "error: " + in.inputError) : in.inputDevice);
    std::snprintf(b, sizeof b, "%llu bloques, %llu por encima del 90 %% del tiempo, pico de carga %.0f %%",
                  (unsigned long long)in.callbacks, (unsigned long long)in.overloads, 100.0 * double(in.cpuLoadPeak));
    line("Bloques de audio", b);
    o << "\n[Voice Lab]\n";
    if (!in.pythonChecked)
        line("Python", "sin comprobar (abre Voice Lab para buscarlo)");
    else
        line("Python", in.pythonOk ? in.pythonVersion : "no encontrado: " + in.pythonError);
    if (in.engineInstalled) {
        line("Motor de voz", std::string("instalado") + (in.engineOutdated ? " (DESACTUALIZADO)" : ""));
        line("PyTorch", in.engineTorch);
        line("Tipo de motor", in.engineFlavor.empty() ? "cpu" : in.engineFlavor);
        line("Dispositivo al instalar", in.engineDevice);
    } else {
        line("Motor de voz", "no instalado");
    }
    if (!in.hwJson.empty()) line("Hardware segun PyTorch", in.hwJson);
    o << "\n[Codificadores y plugins]\n";
    line("MP3 (LAME)", in.mp3 ? in.mp3Version : "no disponible: " + in.mp3Why);
    line("Carpetas VST3 anadidas", std::to_string(in.vst3Folders));
    o << "\n[Autopruebas]\n";
    int ok = 0, fail = 0, skip = 0;
    for (auto& t : in.tests) {
        const char* st = t.skipped ? "OMITIDA" : (t.ok ? "OK" : "FALLO");
        (t.skipped ? skip : (t.ok ? ok : fail))++;
        o << "  [" << st << "] " << t.name << (t.detail.empty() ? "" : " - " + t.detail) << "\n";
    }
    std::snprintf(b, sizeof b, "  Resumen: %d OK, %d con fallo, %d omitidas\n", ok, fail, skip);
    o << b;
    o << "\nLo que este informe NO comprueba: que se oiga bien por los altavoces, la calidad de una grabacion\n"
         "real ni el rendimiento con proyectos grandes. Para eso, sigue docs/WINDOWS_TEST_PLAN.md.\n";
    return anonymizeText(o.str(), in.homeDir, in.userName);
}

}  // namespace surge
