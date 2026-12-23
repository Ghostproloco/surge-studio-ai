#include "services/voice/own_python.h"

#include <chrono>
#include <thread>
#include <vector>

#include "services/util/sha256.h"
#include "services/util/zip_reader.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// winver.h necesita windows.h antes
#include <winver.h>
#endif

namespace surge::voice {

const PythonPackage& ownPythonPackage() {
    static const PythonPackage p = {"3.13.17", "https://api.nuget.org/v3-flatcontainer/python/3.13.17/python.3.13.17.nupkg",
                                    "dce409744b088f94c6e37ba41f8100c384c27e029e843237364c602d30d475e5", 14826465};
    return p;
}

bool ownPythonFits() {
#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))
    return true;
#else
    return false;
#endif
}

fs::path ownPythonExe(const fs::path& dataRoot, const std::string& version) { return dataRoot / "Python" / version / "python.exe"; }

bool getOwnPython(const fs::path& dataRoot, const PythonPackage& what, const Downloader& download, const std::function<void(double)>& onProgress,
                  const std::atomic<bool>* cancel, std::string& error) {
    std::error_code ec;
    const fs::path exe = ownPythonExe(dataRoot, what.version), home = exe.parent_path();
    if (fs::exists(exe, ec)) return true;
    fs::create_directories(home.parent_path(), ec);
    const fs::path work = home.parent_path() / (".bajando_" + newId()), zip = work / "python.zip", out = work / "python";
    fs::create_directories(out, ec);
    const auto fail = [&](const std::string& why) {
        std::error_code e;
        fs::remove_all(work, e);
        error = why;
        return false;
    };
    const auto tell = [&](double from, double to) {
        return [&onProgress, from, to](double v) {
            if (onProgress) onProgress(from + (to - from) * v);
        };
    };
    std::string why;
    if (!download(what.url, zip, what.bytes, tell(0, 0.8), cancel, why)) return fail(why);
    const std::string print = sha256File(zip, why);
    if (print != what.sha256) return fail(why.empty() ? "Lo que ha llegado no es el Python oficial (su huella no coincide). No se instala nada." : why);
    std::vector<ZipEntry> all;
    if (!zipList(zip, all, why)) return fail(why);
    // Python es lo que va en "tools": lo demas son los papeles del paquete.
    const auto progress = tell(0.8, 1.0);
    for (size_t k = 0; k < all.size(); ++k) {
        const ZipEntry& e = all[k];
        if (cancel && cancel->load()) return fail("Cancelado");
        if (e.directory || e.name.rfind("tools/", 0) != 0) continue;
        const std::string inside = e.name.substr(6);
        if (inside.empty() || inside.find("..") != std::string::npos || inside.find(':') != std::string::npos || inside[0] == '/' || inside.find('\\') != std::string::npos) return fail("El paquete de Python no es como se esperaba.");
        const fs::path to = out / pathFromUtf8(inside);
        fs::create_directories(to.parent_path(), ec);
        if (!zipExtract(zip, e, to, why, cancel)) return fail(why);
        if (k % 32 == 0) progress(double(k) / double(all.size()));
    }
    if (!fs::exists(out / "python.exe", ec)) return fail("El paquete de Python no es como se esperaba.");
    // El antivirus puede estar mirando lo que se acaba de escribir: se le dan unos segundos.
    for (int t = 0; t < 20; ++t) {
        ec.clear();
        fs::rename(out, home, ec);
        if (!ec || fs::exists(exe)) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
    std::error_code e;
    fs::remove_all(work, e);
    if (!fs::exists(exe, e)) return error = "No se ha podido dejar Python en su carpeta: " + ec.message(), false;
    progress(1);
    return true;
}

VisualC visualC() {
#ifdef _WIN32
    wchar_t dir[MAX_PATH] = {};
    const UINT n = GetSystemDirectoryW(dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return VisualC::Fine;
    VisualC state = VisualC::Fine;
    for (const wchar_t* name : {L"msvcp140.dll", L"vcruntime140.dll", L"vcruntime140_1.dll"}) {
        const std::wstring file = (fs::path(dir) / name).wstring();
        if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) return VisualC::Missing;
        DWORD zero = 0;
        std::vector<char> info(GetFileVersionInfoSizeW(file.c_str(), &zero));
        VS_FIXEDFILEINFO* v = nullptr;
        UINT size = 0;
        if (info.empty() || !GetFileVersionInfoW(file.c_str(), 0, DWORD(info.size()), info.data()) || !VerQueryValueW(info.data(), L"\\", reinterpret_cast<void**>(&v), &size) || !v) continue;
        // Con las de antes de la 14.40, lo compilado con las nuevas puede cerrarse nada mas empezar.
        if (HIWORD(v->dwFileVersionMS) == 14 && LOWORD(v->dwFileVersionMS) < 40) state = VisualC::Old;
    }
    return state;
#else
    return VisualC::Fine;
#endif
}

void dropOwnPython(const fs::path& dataRoot) {
    std::error_code ec;
    if (!fs::exists(dataRoot / "Python", ec)) return;
    for (const auto& d : fs::directory_iterator(dataRoot, ec))
        if (fs::exists(d.path() / "env", ec)) return;
    fs::remove_all(dataRoot / "Python", ec);
}

}  // namespace surge::voice
