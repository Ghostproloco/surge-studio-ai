#pragma once
// Audio desde enlaces: la lista que ve la persona (qué enlaces hay, en qué estado, qué falta) y lo que se le pide al
// trabajador de Python (órdenes links-*, ver ai/worker/surge_voice/commands_links.py). Sin interfaz ni procesos.
#include <string>
#include <vector>

#include "json.hpp"

namespace surge::links {

// Por qué se puede usar el audio. Sin declararlo, el trabajador ni siquiera visita la web.
struct Rights {
    int basis = -1;  // 0 = es mío, 1 = permiso por escrito, 2 = su licencia lo permite
    bool confirmed = false;
    bool ok() const { return confirmed && basis >= 0 && basis <= 2; }
};

enum class State { Looking, Ready, Waiting, Downloading, Converting, Done, Failed, Cancelled };

struct Video {  // cada vídeo de una lista de reproducción
    std::string url, title, reason;
    double seconds = 0;
    bool available = true, chosen = false;
};

struct Link {
    std::string id, key, url, site, title, channel;
    double seconds = 0;
    bool openLicense = false;
    std::vector<Video> videos;  // si es una lista: hay que elegir cuáles
    State state = State::Looking;
    double value = 0, mb = 0, mbTotal = 0, speed = 0, eta = -1;
    std::string message, retry;  // por qué ha fallado, y si sirve reintentar: now | later | update | no
    // Ya bajado:
    std::string path, original, mp3;
    int sampleRate = 0, channels = 0;
    double peak = 0;
    std::vector<std::string> warnings;

    bool isList() const { return !videos.empty(); }
    int chosen() const {   // de una lista, los vídeos marcados que se pueden bajar
        int n = 0;
        for (const Video& v : videos) n += v.chosen && v.available;
        return n;
    }
    // Se puede bajar: ni es una lista, ni está hecho, ni ha fallado sin arreglo.
    bool pending() const { return !isList() && (state == State::Ready || state == State::Cancelled || (state == State::Failed && retry != "no")); }
    bool busy() const { return state == State::Looking || state == State::Waiting || state == State::Downloading || state == State::Converting; }
};

class List {
public:
    std::vector<Link> links;
    struct Refused { std::string text, why; };
    std::vector<Refused> refused;  // lo que se pegó y no es un enlace que sirva
    int repeated = 0;
    // Barra general de la descarga en marcha.
    std::string stage;
    double value = 0, eta = -1;

    // Un aviso del trabajador. 'batch' distingue los enlaces de un texto pegado (el trabajador los numera 1, 2, 3...);
    // vacío cuando los identificadores los puso esta lista. true si algo ha cambiado.
    bool apply(const nlohmann::json& event, const std::string& batch = {});
    // El trabajador ha terminado o se ha caído: lo que siguiera a medias queda con ese motivo. Mirar y bajar van aparte,
    // porque se puede estar bajando uno mientras se miran los que se acaban de pegar.
    void finishLook(const std::string& batch, const std::string& why, bool cancelled);
    void finishGet(const std::string& why, bool cancelled);

    Link* find(const std::string& id);
    void remove(const std::string& id);
    // Los vídeos marcados de una lista pasan a ser enlaces sueltos y la lista desaparece. Devuelve cuántos.
    int takeChosen(const std::string& listId);
    std::vector<std::string> pending() const;  // identificadores de lo que se puede bajar
    int count(State s) const;
    double seconds() const;  // duración de todo lo que se sabe

    // Lo que falta por bajar, para guardarlo, y su vuelta a la lista: listos para bajar, sin mirarlos otra vez.
    nlohmann::json kept() const;
    void restore(const nlohmann::json& saved);

    // Petición de links-get para esos enlaces, que pasan a «en espera».
    nlohmann::json request(const std::vector<std::string>& ids, const Rights& rights, const std::string& folder, int maxMinutes,
                           const std::string& cancelFile);

private:
    static void stop(Link& l, const std::string& why, bool cancelled);
    int next_ = 0;
};

nlohmann::json rightsJson(const Rights& r);

// Qué hay instalado (orden links-check).
struct Tools {
    bool known = false, ready = false, stale = false;
    std::string message;
    std::vector<std::string> installArgs;  // lo que se le pasa al Python del entorno para instalarlas
    // Versión nueva disponible (links-check con "online").
    bool update = false;
    double updateMb = 0;
    std::vector<std::string> updateArgs, rollbackArgs;
};
Tools parseTools(const nlohmann::json& result);

// "Bajando 3,2 de 8,1 MB · 2,4 MB/s · faltan 2 s", "Listo · 3:24 · 48 kHz estéreo"...
std::string stateText(const Link& l);
// 205 -> "3:25"; 3725 -> "1:02:05".
std::string mmss(double seconds);
// "unos segundos", "2 minutos", "1 h 20 min": tiempo que falta, sin precisión de mentira.
std::string roughTime(double seconds);

}  // namespace surge::links
