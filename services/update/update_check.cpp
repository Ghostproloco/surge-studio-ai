#include "services/update/update_check.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

#include "json.hpp"
#include "surge_version.h"

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#endif

namespace surge::update {

bool parseVersion(const std::string& in, Version& out) {
    Version v;
    std::string s = in;
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
    const size_t dash = s.find('-');
    const std::string core = s.substr(0, dash);
    int a = -1, b = -1, c = -1;
    char tail = 0;
    if (std::sscanf(core.c_str(), "%d.%d.%d%c", &a, &b, &c, &tail) != 3 || a < 0 || b < 0 || c < 0) return false;
    v.major = a;
    v.minor = b;
    v.patch = c;
    if (dash != std::string::npos) {
        std::string pre = s.substr(dash + 1);
        std::transform(pre.begin(), pre.end(), pre.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
        const size_t dot = pre.find('.');
        const std::string name = pre.substr(0, dot);
        if (name == "alpha") v.stage = 0;
        else if (name == "beta") v.stage = 1;
        else if (name == "rc") v.stage = 2;
        else return false;
        v.pre = 0;
        if (dot != std::string::npos) {
            int n = -1;
            if (std::sscanf(pre.c_str() + dot + 1, "%d%c", &n, &tail) != 1 || n < 0) return false;
            v.pre = n;
        }
    }
    out = v;
    return true;
}

int compare(const Version& a, const Version& b) {
    const int ka[5] = {a.major, a.minor, a.patch, a.stage, a.pre};
    const int kb[5] = {b.major, b.minor, b.patch, b.stage, b.pre};
    for (int i = 0; i < 5; ++i)
        if (ka[i] != kb[i]) return ka[i] < kb[i] ? -1 : 1;
    return 0;
}

bool trustedUrl(const std::string& url) {
    if (url.size() > 300) return false;
    for (unsigned char ch : url)
        if (ch <= 0x20 || ch >= 0x7F || ch == '\\' || ch == '@') return false;
    for (const char* prefix : {"https://legendcourt.com/", "https://www.legendcourt.com/"}) {
        const std::string p = prefix;
        if (url.compare(0, p.size(), p) == 0) return true;
        if (url + "/" == p) return true;
    }
    return false;
}

bool parseManifest(const std::string& text, Manifest& out, std::string& error) {
    if (text.size() > kMaxManifestBytes) {
        error = "El archivo de versiones es demasiado grande";
        return false;
    }
    nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        error = "El archivo de versiones no es válido";
        return false;
    }
    auto str = [&](const char* k) {
        auto it = j.find(k);
        return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    Manifest m;
    m.latest = str("latest");
    m.latestBeta = str("latestBeta");
    m.page = str("page");
    m.notes = str("notes").substr(0, 400);
    Version v;
    if (!parseVersion(m.latest, v)) {
        error = "El archivo de versiones no dice cuál es la última versión";
        return false;
    }
    if (!m.latestBeta.empty() && !parseVersion(m.latestBeta, v)) m.latestBeta.clear();
    if (m.page.empty()) m.page = "https://legendcourt.com/surge";
    if (!trustedUrl(m.page)) {
        error = "La página de descarga no es de legendcourt.com: se ignora";
        return false;
    }
    out = m;
    return true;
}

Decision decide(const std::string& current, const Manifest& m, bool includeBeta) {
    Decision d;
    d.page = m.page;
    Version cur, best;
    if (!parseVersion(current, cur) || !parseVersion(m.latest, best)) {
        d.message = "No se pudo comparar la versión";
        return d;
    }
    std::string bestText = m.latest;
    Version beta;
    // Quien ya usa una version de prueba ve tambien las siguientes de prueba.
    if ((includeBeta || cur.stage < 3) && !m.latestBeta.empty() && parseVersion(m.latestBeta, beta) &&
        compare(beta, best) > 0) {
        best = beta;
        bestText = m.latestBeta;
    }
    if (compare(best, cur) > 0) {
        d.newer = true;
        d.version = bestText;
        d.message = "Hay una versión nueva: " + bestText + " (tienes " + current + "). No se descarga ni se instala sola.";
    } else {
        d.message = "Tienes la última versión (" + current + ")";
    }
    return d;
}

bool dueForCheck(int64_t last, int64_t now) { return last <= 0 || now - last >= kCheckIntervalSeconds || now < last; }

#ifdef _WIN32
bool fetch(const std::string& url, std::string& body, std::string& error, int timeoutMs) {
    body.clear();
    if (!trustedUrl(url)) {
        error = "Dirección no permitida";
        return false;
    }
    const std::string rest = url.substr(8);  // sin "https://"
    const size_t slash = rest.find('/');
    const std::string host = rest.substr(0, slash), path = slash == std::string::npos ? "/" : rest.substr(slash);
    auto wide = [](const std::string& s) {
        std::wstring w(s.size(), L'\0');
        for (size_t i = 0; i < s.size(); ++i) w[i] = wchar_t(static_cast<unsigned char>(s[i]));
        return w;
    };
    const std::wstring agent = wide(std::string("SURGE-STUDIO-AI/") + SURGE_VERSION_STRING);
    HINTERNET ses = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) {
        error = "No se pudo iniciar la conexión";
        return false;
    }
    WinHttpSetTimeouts(ses, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(ses, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof redirect);
    bool ok = false;
    HINTERNET con = WinHttpConnect(ses, wide(host).c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", wide(path).c_str(), nullptr, WINHTTP_NO_REFERER,
                                             WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                        : nullptr;
    if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, len = sizeof status;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &len, WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            ok = true;
            char buf[4096];
            DWORD got = 0;
            while (WinHttpReadData(req, buf, sizeof buf, &got) && got > 0) {
                body.append(buf, got);
                if (body.size() > kMaxManifestBytes) {
                    ok = false;
                    error = "Respuesta demasiado grande";
                    break;
                }
            }
        } else {
            error = "La web respondió " + std::to_string(status);
        }
    } else {
        error = "Sin conexión con legendcourt.com";
    }
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return ok;
}
#else
bool fetch(const std::string& url, std::string& body, std::string& error, int) {
    body.clear();
    error = trustedUrl(url) ? "Comprobar actualizaciones solo está disponible en la versión para Windows"
                            : "Dirección no permitida";
    return false;
}
#endif

}  // namespace surge::update
