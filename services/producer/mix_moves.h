#pragma once
// Los arreglos de mezcla que pide el asistente con palabras: quitar o ajustar un efecto, dar color, apartar una pista de otra, subir o callar una
// parte, y cómo empieza y acaba la canción. Solo cambian el proyecto (sin audio ni hilos); el paso de deshacer lo pone quien llama.
#include <string>
#include <vector>

#include "engine/timeline/project.h"

namespace surge::moves {

struct Result {
    bool ok = false;
    std::string text;  // lo que ha cambiado o, si no se ha podido, por qué. Entonces el proyecto queda como estaba
};

// Cómo se llama al hablar: "compresor", "eco", "sonido a caja".
std::string fxName(const std::string& fx);
std::string qualityName(const std::string& quality);

// ---- Efectos de una pista ----
// 'fx': la clave de un efecto ("reverb", "tune"...) o "todos". La reverb y el eco cuentan también cuando llegan por un envío.
std::vector<std::string> fxOf(const Project& p, const Track& t);
Result removeFx(Project& p, const std::string& trackId, const std::string& fx);
Result bypassFx(Project& p, const std::string& trackId, const std::string& fx, bool off);
// Más o menos del mismo efecto. 1 es un paso que se nota sin pasarse; con -1, menos.
Result nudgeFx(Project& p, const std::string& trackId, const std::string& fx, double steps);
// Pone una afinación automática en el tono de la canción. Si no se sabe, al semitono más cercano: así no lleva la voz a notas que no son.
// Dice si el tono se sabía.
bool tuneToSong(const Project& p, Effect& e);
Result copyFx(Project& p, const std::string& fromId, const std::string& toId);   // los mismos efectos, en lugar de los que tenga
Result setFx(Project& p, const std::string& trackId, const std::string& fx, const std::string& param, float value);

// ---- Instrumentos ----
// 'words': como lo diga la persona ("guitarra", "808"). Si el nombre de la pista lo puso el programa, cambia con el instrumento.
Result setInstrument(Project& p, const std::string& trackId, const std::string& words);
// Cómo se tiene que llamar la pista ahora que suena con 'sound': igual, si el nombre lo escribió la persona.
std::string nameWithSound(const std::string& name, const std::string& sound);
// La música que no es de la voz acaba con ella: al compás siguiente y apagándose. Para una base que es un audio.
Result endWith(Project& p, const std::vector<std::string>& voices, int64_t to);

// ---- Color ----
// 'quality': brillo, agudos, presencia, dureza, medios, caja, barro, cuerpo, graves, pegada; "telefono" y "agua" son filtros enteros, y "normal" los
// quita. Usa la banda del ecualizador que ya trabaja en esa zona, una libre o un ecualizador nuevo. 'trackId' vacío: toda la mezcla.
Result shape(Project& p, const std::string& trackId, const std::string& quality, double db);
// La pista baja un momento cada vez que suena 'sourceId'.
Result duck(Project& p, const std::string& trackId, const std::string& sourceId);

// ---- Partes y bordes de la canción (con la automatización de volumen) ----
struct Span {
    int64_t from = 0, to = 0;
};
// Sube o baja esos tramos en una pista, o en todas las que suenan ahí ('trackId' vacío). -40 o menos: silencio.
Result gain(Project& p, const std::string& trackId, const std::vector<Span>& where, double db);
// Lo que estaba callado en esos trozos (gain a -60, también si después se le ha subido algo) vuelve a sonar como sonaba el resto.
Result restore(Project& p, const std::string& trackId, const std::vector<Span>& where);
// Entra más bajo y va subiendo (o al revés).
Result ramp(Project& p, const std::string& trackId, const Span& where, double fromDb, double toDb);
Result fadeIn(Project& p, double seconds);
Result fadeOut(Project& p, double seconds);
// Lo que suena de verdad, sin los silencios de los bordes. Vacío si no suena nada.
Span audible(const Project& p, const MediaPool& pool);
Result trimStart(Project& p, const MediaPool& pool);
int64_t headRoom(const Project& p, int64_t firstSound);   // lo que quitaría, si lo primero suena ahí: compases enteros cuando la canción va por compases
Result trimEnd(Project& p, const MediaPool& pool);
Result fill(Project& p, const std::string& trackId);   // repite la pista hasta donde acaban las demás

}  // namespace surge::moves
