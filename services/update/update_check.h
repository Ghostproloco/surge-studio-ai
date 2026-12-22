#pragma once
// Aviso de versiones nuevas (1.9). OPCIONAL y DESACTIVADO por defecto:
//  - Solo consulta un archivo pequeno (version.json) en https://legendcourt.com, como mucho una vez al dia, y
//    solo si la persona lo activa en Ajustes (o pulsa "Comprobar ahora").
//  - Nunca descarga ni instala nada: si hay una version nueva lo dice y ofrece abrir la pagina de descarga en
//    el navegador. Instalar es siempre decision de la persona.
//  - No envia datos: una peticion GET sin identificadores (solo "SURGE-STUDIO-AI/<version>" como agente).
//  - Solo acepta https y el dominio legendcourt.com (el manifiesto y la pagina a la que lleva).
// Formato de version.json (lo publica el propietario en su web; ver docs/UPDATES.md):
//   {"latest": "1.9.0", "latestBeta": "2.0.0-beta.1", "page": "https://legendcourt.com/surge", "notes": "..."}
#include <cstdint>
#include <string>

namespace surge::update {

constexpr const char* kManifestUrl = "https://legendcourt.com/surge/version.json";
constexpr int64_t kCheckIntervalSeconds = 24 * 3600;
constexpr size_t kMaxManifestBytes = 64 * 1024;

struct Version {
    int major = 0, minor = 0, patch = 0;
    int stage = 3;  // 0 alpha, 1 beta, 2 rc, 3 estable
    int pre = 0;    // numero de la alpha/beta/rc
};
// "1.9.0", "1.9.0-beta.1", "2.0.0-rc.2". false si no se entiende.
bool parseVersion(const std::string& s, Version& out);
// <0, 0, >0 como strcmp. alpha < beta < rc < estable con el mismo numero.
int compare(const Version& a, const Version& b);

// true solo para https://legendcourt.com/... o https://www.legendcourt.com/... (sin usuario, puerto ni
// caracteres de control).
bool trustedUrl(const std::string& url);

struct Manifest {
    std::string latest, latestBeta, page, notes;
};
bool parseManifest(const std::string& json, Manifest& out, std::string& error);

struct Decision {
    bool newer = false;
    std::string version;  // la que se ofrece
    std::string page;
    std::string message;  // para la persona
};
// 'includeBeta': tambien avisar de alpha/beta/rc. Quien usa una alpha/beta ve tambien las betas siguientes.
Decision decide(const std::string& current, const Manifest& m, bool includeBeta);

bool dueForCheck(int64_t lastCheckUnix, int64_t nowUnix);

// GET por HTTPS (WinHTTP en Windows; en otros sistemas devuelve false: "no disponible"). Sin redirecciones,
// con limite de tamano y de tiempo.
bool fetch(const std::string& url, std::string& body, std::string& error, int timeoutMs = 8000);

}  // namespace surge::update
