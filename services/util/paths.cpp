#include "services/util/paths.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <random>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace surge {

fs::path pathFromUtf8(std::string_view utf8) {
    std::u8string u8(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size());
    return fs::path(u8);
}

std::string pathToUtf8(const fs::path& p) {
    std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

bool replaceFileAtomic(const fs::path& tmp, const fs::path& target, std::string& error) {
#ifdef _WIN32
    // El antivirus, el buscador de Windows u OneDrive abren un instante lo recién escrito, y entonces Windows no deja cambiarlo: se insiste.
    for (int i = 0;; ++i) {
        if (MoveFileExW(tmp.wstring().c_str(), target.wstring().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        const DWORD code = GetLastError();
        const bool busy = code == ERROR_ACCESS_DENIED || code == ERROR_SHARING_VIOLATION || code == ERROR_LOCK_VIOLATION;
        if (busy && i < 20) {
            Sleep(100);
            continue;
        }
        error = busy ? "Otro programa tiene abierto el archivo y no deja guardarlo (código " + std::to_string(code) + ")"
                     : "No se pudo reemplazar el archivo (código " + std::to_string(code) + ")";
        return false;
    }
#else
    std::error_code ec;
    fs::rename(tmp, target, ec);
    if (ec) {
        error = "No se pudo reemplazar el archivo: " + ec.message();
        return false;
    }
    return true;
#endif
}

bool writeFileAtomic(const fs::path& target, std::string_view data, std::string& error) {
    fs::path tmp = target;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) {
            error = "No se puede escribir en " + pathToUtf8(tmp);
            return false;
        }
        f.write(data.data(), static_cast<std::streamsize>(data.size()));
        f.flush();
        if (!f) {
            error = "Error de escritura (disco lleno o sin permisos)";
            f.close();
            std::error_code ec;
            fs::remove(tmp, ec);
            return false;
        }
    }
#ifndef _WIN32
    int fd = ::open(tmp.c_str(), O_RDONLY);
    if (fd >= 0) {
        ::fsync(fd);
        ::close(fd);
    }
#endif
    if (!replaceFileAtomic(tmp, target, error)) {
        std::error_code ec;
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

bool readFileToString(const fs::path& p, std::string& out, std::string& error) {
    std::ifstream f(p, std::ios::binary);
    if (!f) {
        error = "No se puede abrir " + pathToUtf8(p);
        return false;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

std::string relativeGeneric(const fs::path& p, const fs::path& base) {
    std::error_code ec;
    fs::path rel = fs::relative(p, base, ec);
    if (ec || rel.empty()) return {};
    std::u8string g = rel.generic_u8string();
    return std::string(reinterpret_cast<const char*>(g.data()), g.size());
}

fs::path uniquePath(const fs::path& desired) {
    std::error_code ec;
    if (!fs::exists(desired, ec)) return desired;
    fs::path stem = desired.stem();
    fs::path ext = desired.extension();
    fs::path dir = desired.parent_path();
    for (int i = 2; i < 100000; ++i) {
        fs::path candidate = dir / pathFromUtf8(pathToUtf8(stem) + " (" + std::to_string(i) + ")" + pathToUtf8(ext));
        if (!fs::exists(candidate, ec)) return candidate;
    }
    return desired;
}

static std::tm localTm() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    return tm;
}

std::string timestampForFilename() {
    std::tm tm = localTm();
    char buf[64];
    std::strftime(buf, sizeof buf, "%Y-%m-%d_%H-%M-%S", &tm);
    return buf;
}

std::string timestampIso() {
    std::tm tm = localTm();
    char buf[64];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%S", &tm);
    return buf;
}

std::string newId() {
    static thread_local std::mt19937_64 rng([] {
        std::random_device rd;
        uint64_t seed = (static_cast<uint64_t>(rd()) << 32) ^ rd();
        seed ^= static_cast<uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count());
        return seed;
    }());
    char buf[40];
    std::snprintf(buf, sizeof buf, "%016llx%016llx",
                  static_cast<unsigned long long>(rng()), static_cast<unsigned long long>(rng()));
    return buf;
}

uint64_t fileStamp(const fs::path& file) {
    std::error_code ec;
    const uint64_t size = uint64_t(fs::file_size(file, ec));
    if (ec) return 0;
    const auto when = fs::last_write_time(file, ec);
    if (ec) return 0;
    return (uint64_t(when.time_since_epoch().count()) * 1099511628211ULL) ^ (size + 1);
}

std::string formatTime(double seconds) {
    if (seconds < 0) seconds = 0;
    long long ms = static_cast<long long>(seconds * 1000.0 + 0.5);
    long long m = ms / 60000;
    long long s = (ms / 1000) % 60;
    long long r = ms % 1000;
    char buf[48];
    std::snprintf(buf, sizeof buf, "%lld:%02lld.%03lld", m, s, r);
    return buf;
}

}  // namespace surge
