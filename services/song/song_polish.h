#pragma once
// Repasar con la IA de música lo que ha cantado la voz entrenada: la red lo vuelve a cantar encima, con la misma melodía, la misma letra y la misma voz, y le quita lo
// robótico. Aquí está qué se le da, quién decide verso a verso si lo que devuelve vale, y cómo entra en la canción. La ventana, en ui/song/song_polish.cpp.
//
// Lo repasado es OTRO audio que dura lo mismo que el cantado, con cada verso en la misma muestra. Por eso oír uno u otro es cambiar el audio de los clips y nada más:
// cortados, movidos, estirados o en otro tono, los dos van igual con la canción. El cantado ni se toca ni se borra, y el verso que no mejora se queda como estaba.
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "engine/audio/audio_buffer.h"
#include "services/music_ai/music_engine.h"
#include "services/song/song.h"

namespace surge::song {

// ---- Qué se le da ----
// Un verso de la voz principal: dónde está cantado y dónde va en el audio que se le da a la red.
struct PolishLine {
    std::string id, text;                 // como se dice: con las cifras escritas y sin lo de los paréntesis, que lo cantan los coros
    beat::SectionKind kind = beat::SectionKind::Verse;
    std::string part;                     // "Verse 2": cómo se llama su parte en la petición
    int section = 0;
    Delivery delivery = Delivery::Sung;
    std::string media;                    // el audio cantado
    double from = 0, to = 0;              // y de qué segundo a cuál: de la primera nota a la última
    double lo = 0, hi = 0;                // hasta dónde llega lo suyo, con su aire y sus consonantes: a los lados, el verso de antes y el de después
    double at = 0;                        // segundo del audio que se le da en el que cae 'from'
    double time(double t) const { return at + t - from; }   // un segundo de su audio, en el que se le da
};
struct PolishPlan {
    std::vector<PolishLine> lines;        // en el orden en que se cantan
    double seconds = 0;                   // lo que dura el audio que se le da
    double bpm = 120;                     // a como va cantado, que no siempre es como suena ahora. El tono, igual
    int key = 0;
    pitch::Scale scale = pitch::Scale::Minor;
    bool empty() const { return lines.empty(); }
};
enum class PolishScope : int { New, Missing, All };   // lo que aún no se ha repasado; eso y lo que no mejoró; o todo, para otra pasada
// Los versos cantados que toca repasar, según lo que suena ahora en la pista de la voz principal.
PolishPlan polishPlan(const Project& p, const Song& s, PolishScope scope = PolishScope::New);
// La voz que se le da, seguida y sola, en una pista. 'voices': los audios cantados. nullptr si falta alguno.
std::shared_ptr<AudioBuffer> polishBase(const PolishPlan& plan, const std::map<std::string, AudioBufferPtr>& voices);
double voiceHeight(const AudioBuffer& voice);                // su nota media, en Hz (0: no se le oye ninguna)
// Lo que se le pide. 'hz': voiceHeight. 'base': el WAV con polishBase, a 48 kHz.
musicai::Order polishOrder(const Song& s, const PolishPlan& plan, double hz, const std::string& base);
constexpr double kPolishStrength = 0.65;  // lo que se aleja: con la mitad de ruido no siempre arregla algo, y con más de 0,75 cambia la melodía y se come versos

// ---- Quién decide ----
enum class PolishWhy : int { Good, Missing, Tune, Late, Voice };   // por qué se queda como estaba: no lo ha cantado, se va de la melodía, va a destiempo o suena a otra voz
struct PolishVerdict {
    std::string id;
    PolishWhy why = PolishWhy::Good;
    int take = 0;                         // de qué versión es
    double tune = 0;                      // 0..1: parte de lo cantado a menos de medio semitono de la melodía de antes
    double sung = 0;                      // 0..1: parte de lo que cantaba antes en la que canta también ahora
    double lateMs = 0;                    // cuánto va por detrás (+) o por delante (-)
    double voiceDb = 0;                   // lo que se aparta la forma de su sonido
    double seen = -1;                     // 0..1: lo que la red dice que lo ha cantado; -1: no lo dice
    double from = 0, to = 0;              // su trozo en el audio que se le dio, de un silencio a otro
    bool good() const { return why == PolishWhy::Good; }
};
struct PolishResult {
    std::shared_ptr<AudioBuffer> audio;   // el que se le dio, con los versos que valen ya cambiados, a su nivel y callado donde callaba
    std::vector<PolishVerdict> verdicts;  // uno por verso, en orden
    double tuned = 0;                     // 0..1: el autotune que llevaba y se le ha vuelto a poner (0: iba natural)
    int good() const;
};
// 'base': lo que se le dio; 'takes': lo que ha devuelto, una por semilla, y la que manda primero; 'seen': lo que dice la red de cada verso, por versión (puede faltar).
// Todo a la misma frecuencia. Sin audio si se cancela.
PolishResult polishJudge(const PolishPlan& plan, const AudioBuffer& base, const std::vector<AudioBufferPtr>& takes, const std::vector<std::vector<double>>& seen,
                         const std::function<bool(double)>& progress = nullptr);
// Lo que dice la red de cada verso, sumando los que se repiten: entre estribillos iguales reparte lo que mira. Vacío si no casa con la letra.
std::vector<double> polishSeen(const PolishPlan& plan, const std::vector<musicai::Made::Verse>& verses);

// ---- En la canción ----
// Ese audio cantado, con los versos repasados puestos: dura lo mismo. 'had': el repasado que ya hubiera, si solo se repasan unos versos.
std::shared_ptr<AudioBuffer> polishedVoice(const PolishPlan& plan, const PolishResult& r, const std::string& media, const AudioBuffer& sung, const AudioBuffer* had = nullptr);
struct PolishedVoice {
    std::string media;                    // el cantado
    std::shared_ptr<MediaItem> audio;     // el repasado, ya importado
};
// Lo pone en la canción, en todos los clips de ese audio que siga habiendo, y suena; lo repasado de antes, también. Cuántos ha cambiado; 0: ya no hay ninguno y todo sigue
// igual. Llamarla dentro de un paso de deshacer.
int putPolish(Project& p, const PolishPlan& plan, const PolishResult& r, const std::vector<PolishedVoice>& voices);
enum class PolishState : int { None, Polished, Before };   // no hay nada repasado; suena lo repasado; o lo de antes
PolishState polishState(const Project& p);
int soundPolish(Project& p, bool polished);         // que suene lo repasado o lo de antes. Cuántos clips cambian
// Cómo está cada verso: repasado, o probado y dejado como estaba, con el motivo. Los que no se han repasado no salen.
std::map<std::string, PolishWhy> polishedLines(const Project& p, const Song& s);
const char* polishWhy(PolishWhy w);                 // "La IA se iba de la melodía"

}  // namespace surge::song
