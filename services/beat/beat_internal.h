#pragma once
// Interno de services/beat: tablas de los generos y piezas del compositor. La interfaz usa solo beat.h.
#include <array>
#include <string>
#include <vector>

#include "services/beat/beat.h"

namespace surge::beat {

using compose::Chord;
using compose::Rng;

inline uint32_t mixSeed(uint32_t a, uint32_t b) {
    uint32_t x = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u + (a << 6) + (a >> 2));
    x ^= x >> 15;
    x *= 0x85EBCA6Bu;
    x ^= x >> 13;
    x *= 0xC2B2AE35u;
    x ^= x >> 16;
    return x ? x : 1u;
}

// ---- Sonidos ----
// Lo que sabe el compositor de un preajuste: registro comodo, donde canta y si mantiene la nota.
struct SoundRange {
    const char* preset;
    int lo, hi;        // lo que suena bien
    int leadLo, leadHi;  // donde llevar una melodia
    bool holds;        // mantiene la nota (cuerdas, flauta) o se apaga sola (campana, guitarra)
};
const SoundRange& rangeOf(const std::string& preset);

struct SoundDef {
    Sound sound;
    const char* name;                        // "Campanas"
    std::array<const char*, 3> presets;      // normal, oscuro, brillante (nullptr: el normal)
    std::array<Part, 3> parts;               // donde encaja, de mas a menos
};
const SoundDef& soundDef(Sound s);
bool somePieces(const BeatRequest& r);       // sin batería, pero con unas palmas o unas congas pedidas ("solo guitarra y palmas")
// Preajuste de ese instrumento para el ambiente.
const char* soundPreset(Sound s, const BeatRequest& r);
// Y al reves: de que instrumento es un preajuste (Sound::Count si no lleva ninguno).
Sound soundOfPreset(const char* preset);
// ¿Son el mismo instrumento para quien escucha? Todas las guitarras, las flautas, las campanas...
bool sameFamily(Sound a, Sound b);
// En minúsculas y sin tildes; los signos, como un espacio.
std::string plainWords(const std::string& text);
// Tonalidad con sus alteraciones de costumbre: "Sib menor" y no "La# menor".
std::string keyText(int key, pitch::Scale scale);

// ---- Generos ----
enum class ChordStyle : int {
    None, Sustain, Broken8, Broken16, Lazy, Stabs, Dembow, Offbeat, Strum, Fingerpick, Ballad, Pulse8, Charcheta, Chop, Whole
};
enum class MelodyStyle : int { Bells, Vocal, Riff, Requinto, Sparse, Flowing };

// Una idea: que instrumentos llevan cada papel y como tocan.
struct Palette {
    const char* name;
    std::vector<Mood> moods;                 // en que ambientes encaja mejor
    const char *lead, *counter, *chords, *pad, *arp, *bass;  // nullptr: esa parte no esta
    ChordStyle chordStyle, arpStyle;
    MelodyStyle melody;
};

struct MixDef {
    // Nivel de cada parte sonando sola (LUFS de su tramo mas fuerte). Orden de Part.
    std::array<float, int(Part::Count)> lufs;
    float duck;        // dB que baja el 808 con el bombo
    float pump;        // dB que baja la musica con el bombo (house, pop)
    float reverbSize, reverbDamp, reverbDb;  // sala y nivel del retorno
    int delaySync;     // opcion de fxp::DlySync
    float drumGlue;    // dB de compresion del bus de bateria
    float airDb;       // brillo del bus de musica
};

struct GenreDef {
    Genre genre;
    const char *key, *name, *about;
    int bpmLo, bpmMid, bpmHi;
    int num, den;
    float swing;       // 0 recto .. 1 semicorcheas de tresillo
    float looseMs;     // cuanto se sale de la rejilla una mano
    const char* kit;
    bool major;        // el modo habitual
    int seconds;
    std::vector<const char*> minorProgs, majorProgs;
    std::vector<Palette> palettes;
    MixDef mix;
};
const GenreDef& genreDef(Genre g);

// ---- Musica ----
// Contexto de una composicion.
struct Ctx {
    BeatPlan& plan;
    const GenreDef& g;
    const Palette& pal;
    const BeatRequest& r;
    int bar;                                  // pulsos por compas
    int step = kTicksPerBeat / 4;             // semicorchea
    int steps;                                // semicorcheas por compas
    uint32_t mask;                            // notas de la tonalidad (12 bits)
    std::vector<std::vector<int>> voicings;   // una disposicion por acorde
    int leadCenter = 72;                      // alrededor de que nota canta la melodia (los arpegios la esquivan)

    int loopTicks() const;
    int chordIndexAt(int tick) const;         // tick desde el inicio de una seccion
    const Chord& chordAt(int tick) const { return plan.chords[size_t(chordIndexAt(tick))]; }
    int chordStart(int index) const;
    bool inScale(int pitch) const { return (mask >> (((pitch % 12) + 12) % 12)) & 1u; }
    bool allowed(int pitch, const Chord& c) const;   // de la tonalidad o del acorde
};

bool chordHas(const Chord& c, int pitch);
int nearestChordTone(const Chord& c, int pitch, int lo, int hi);
// Grado: la nota de la tonalidad 'steps' grados mas alla de 'pitch' (que tiene que estar en ella).
int scaleStep(const Ctx& c, int pitch, int steps);
int snapToScale(const Ctx& c, int pitch);
uint32_t localMask(const Ctx& c, const Chord& ch);  // la escala que se usa encima de ese acorde
int maskStep(uint32_t mask, int pitch, int steps);
int maskSnap(uint32_t mask, int pitch);

void addNote(std::vector<Note>& v, int start, int length, int pitch, int vel, bool chromatic = false);

// ---- Partes (cada una en su archivo) ----
std::vector<SectionPlan> planForm(const BeatRequest& r, const GenreDef& g, double bpm);
void composeDrums(Ctx& c);
void composeBass(Ctx& c);
void composeHarmony(Ctx& c);   // acordes, colchon y arpegio
void placeLead(Ctx& c);   // decide el registro de la melodia antes de escribir los acordes
void composeMelody(Ctx& c);    // melodia y contramelodia
void leaveRoom(const Ctx& c, std::vector<Note>& v, size_t section);  // con una voz encima: quita lo que la pisa
void composeTransitions(Ctx& c);
void stopTime(Ctx& c);         // el remate del corrido: calla todo menos el requinto
void composeEnding(Ctx& c);    // el ultimo compas resuelve y se deja sonar
void groove(Ctx& c);           // swing, mano y limites de cada nota
void planMix(Ctx& c);          // cadenas, envios y automatizacion

PartPlan& partOf(BeatPlan& p, Part part);
bool hasPart(const BeatPlan& p, Part part);

// Bombo y bajo se escriben juntos (dos compases): asi encajan siempre. El bombo lo decide la idea; de los bajos que
// van con el, elige la semilla del bajo, y la de bateria solo anade adornos. Por eso "cambia solo la bateria" no
// descoloca el bajo ni al reves.
// Bombo: '1'..'9' fuerza, '.' nada. Bajo: 'x' fundamental, 'f' quinta, 'o' octava, 't' tercera, 'b' nota de paso al
// acorde siguiente, 'g'/'h'/'r' resbala a la octava, a la quinta o de vuelta a la fundamental, '-' mantiene, '.' silencio.
struct GrooveDef {
    const char* kick;
    std::vector<const char*> bass;
};
const std::vector<GrooveDef>& groovesOf(Genre g);
const GrooveDef& pickGroove(const Ctx& c);
// Primer patron mal escrito (largo o signos), o vacio si estan todos bien. Para las pruebas.
std::string patternProblem();

void pickHarmony(Ctx& c);   // tonalidad, modo, acordes y lo que dura cada uno
// Los acordes con su nombre ("Fm Db Ab Eb"), movidos 'shift' semitonos; y unos ya escritos, llevados de un tono a otro.
std::string chordNames(const std::vector<Chord>& chords, int shift);
std::string transposed(const std::string& text, int from, int to, pitch::Scale scale);
// De menor a mayor, o al revés: cuánto se mueve una nota que está 'above' semitonos por encima de la tónica cuando suena el acorde de ese grado.
int turnStep(int above, int chordAbove, bool toMajor);
void planMoves(Ctx& c);     // cortes y rellenos entre partes
// Milisegundos a pulsos al tempo de la cancion.
inline int msTicks(const Ctx& c, double ms) { return int(ms * c.plan.bpm * kTicksPerBeat / 60000.0 + 0.5); }
// Si la parte suena en ese compas de esa seccion (el arreglo). 'bar' cuenta desde el principio de la seccion.
bool plays(const Ctx& c, Part part, size_t section, int bar);
// «Sin batería en los versos»: si habla de esa parte de la canción, y si nombra a esa pista.
bool spotHere(const BeatSpot& r, const std::vector<SectionPlan>& all, size_t section);
bool spotNames(const BeatSpot& r, const PartPlan& x);
Sound pieceSound(int pitch);   // qué suena en esa nota de la batería: palmas, congas... Sound::Count si no es de las que se piden por su nombre
bool asked(const BeatRequest& r, Sound s);
bool banned(const BeatRequest& r, Sound s);
bool moodIs(const BeatRequest& r, Mood m);
inline int velOf(char d) { return 16 + (d - '0') * 11; }
// El audio de la IA, 'by' semitonos arriba o abajo de como suena ahora, sin pasar en total de media octava: con la octava casa igual y se estropea más.
// false si no se puede (falta su audio), y entonces no ha cambiado nada.
bool moveAi(Project& p, const MediaPool& pool, int by);

}  // namespace surge::beat
