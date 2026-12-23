#include "services/util/download.h"

#include <fstream>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// winhttp.h necesita windows.h antes
#include <winhttp.h>
#endif

namespace surge {

#ifdef _WIN32
namespace {

struct Handle {
    HINTERNET h = nullptr;
    ~Handle() {
        if (h) WinHttpCloseHandle(h);
    }
};

std::wstring wide(const std::string& ascii) { return {ascii.begin(), ascii.end()}; }

}  // namespace

bool downloadFile(const std::string& url, const fs::path& to, uint64_t bytes, const std::function<void(double)>& onProgress,
                  const std::atomic<bool>* cancel, std::string& error) {
    if (url.rfind("https://", 0) != 0) return error = "Dirección no permitida", false;
    const size_t slash = url.find('/', 8);
    const std::string host = url.substr(8, slash == std::string::npos ? std::string::npos : slash - 8), path = slash == std::string::npos ? "/" : url.substr(slash);
    const std::string offline = "No se ha podido conectar con " + host + ". Comprueba internet y vuelve a intentarlo.";
    Handle session{WinHttpOpen(L"Downloader/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.h) return error = "No se pudo iniciar la conexión", false;
    WinHttpSetTimeouts(session.h, 20000, 20000, 30000, 60000);
    Handle there{WinHttpConnect(session.h, wide(host).c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0)};
    Handle ask{there.h ? WinHttpOpenRequest(there.h, L"GET", wide(path).c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr};
    if (!ask.h || !WinHttpSendRequest(ask.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(ask.h, nullptr)) return error = offline, false;
    DWORD status = 0, len = sizeof status;
    WinHttpQueryHeaders(ask.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX);
    if (status != 200) return error = host + " ha respondido " + std::to_string(status) + ". Vuelve a intentarlo más tarde.", false;

    std::error_code ec;
    bool ok = false;
    {
        std::ofstream f(to, std::ios::binary | std::ios::trunc);
        if (!f) return error = "No se puede escribir en " + pathToUtf8(to.parent_path()), false;
        std::vector<char> part(256 * 1024);
        uint64_t done = 0;
        for (;;) {
            if (cancel && cancel->load()) {
                error = "Cancelado";
                break;
            }
            DWORD got = 0;
            if (!WinHttpReadData(ask.h, part.data(), DWORD(part.size()), &got)) {
                error = offline;
                break;
            }
            if (got == 0) {
                if (!(ok = done == bytes)) error = "La descarga se ha cortado. Vuelve a intentarlo.";
                break;
            }
            done += got;
            if (done > bytes) {
                error = "Ha llegado un archivo que no es el que se esperaba.";
                break;
            }
            if (!f.write(part.data(), std::streamsize(got))) {
                error = "No queda sitio en el disco. Libera espacio y vuelve a intentarlo.";
                break;
            }
            if (onProgress) onProgress(bytes ? double(done) / double(bytes) : 0);
        }
        f.close();
        if (ok && !f) ok = false, error = "No queda sitio en el disco. Libera espacio y vuelve a intentarlo.";
    }
    if (!ok) fs::remove(to, ec);
    return ok;
}
#else
bool downloadFile(const std::string&, const fs::path&, uint64_t, const std::function<void(double)>&, const std::atomic<bool>*, std::string& error) {
    error = "En este sistema, Python se instala con su gestor de paquetes.";
    return false;
}
#endif

}  // namespace surge
