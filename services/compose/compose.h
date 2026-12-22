#pragma once
// SURGE · Composicion (1.7): acordes, bateria, bajo y melodia por reglas.
//
// Funciones puras: devuelven notas MIDI (posiciones en muestras desde el origen del clip) que la interfaz pone en
// pistas de instrumento. Nada es un modelo entrenado: son reglas de armonia y ritmo, con una semilla para variar.
// Con la misma semilla sale siempre lo mismo, en cualquier sistema (generador propio, sin distribuciones de la
// biblioteca estandar, que cambian de una implementacion a otra).
#include <cstdint>
#include <string>
#include <vector>

#include "dsp/pitch/pitch.h"
#include "engine/timeline/project.h"

namespace surge::compose {

// Generador xorshift32 (determinista en todas las plataformas).
struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed) : s(seed ? seed * 2654435761u + 0x6D2B79F5u : 0x6D2B79F5u) {}
    uint32_t next() {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return s;
    }
    int below(int n) { return n > 0 ? int(next() % uint32_t(n)) : 0; }
    float unit() { return float(next() >> 8) / 16777216.0f; }
};

// ---- Acordes ----
enum class Quality { Major, Minor, Dim, Aug, Sus2, Sus4, Dom7, Maj7, Min7, HalfDim7, Dim7, Add9, Count };

struct Chord {
    int root = 0;  // clase de altura 0..11 (0 = Do)
    Quality quality = Quality::Major;
    int bass = -1;  // clase de altura del bajo si es un acorde con barra ("C/E"); -1 = la fundamental
    bool operator==(const Chord& o) const { return root == o.root && quality == o.quality && bass == o.bass; }
};

std::vector<int> chordIntervals(Quality q);  // semitonos desde la fundamental
std::vector<int> chordPitchClasses(const Chord& c);
std::string chordName(const Chord& c);         // cifrado americano: "Am", "G7", "Fmaj7", "C/E"
std::string chordNameSpanish(const Chord& c);  // "Lam", "Sol7", "Famaj7", "Do/Mi"

// Escala de modo mayor o menor: Mayor y Pentatonica mayor -> mayor; el resto -> menor natural.
bool isMinorScale(pitch::Scale s);

// Progresion escrita con grados ("I V vi IV", "i VI III VII", "ii7 V7 Imaj7", "bVII", "V/V" no) o con nombres
// ("Am F C G", "Lam Fa Do Sol", "C/E", "F#m7"). Separadores: espacio, coma, guion, barra vertical.
// Grados: la mayuscula es acorde mayor y la minuscula menor; sufijos 7, maj7, dim/°, ø7, +, sus2, sus4, add9.
// La fundamental sale de la escala de la tonalidad (en menor, III es el tercer grado de la menor natural).
// Como mucho 32 acordes.
bool parseProgression(const std::string& text, int key, pitch::Scale scale, std::vector<Chord>& out,
                      std::string& error);

// El asistente trabaja con el texto en minusculas, donde "I" y "i" son iguales. Esto convierte los grados escritos
// en minusculas en grados con la calidad de la escala ("i v vi iv" en mayor -> "I V vi IV"; en menor -> "i v VI iv")
// y los nombres en ingles en mayusculas ("am" -> "Am"). Lo que no es un acorde se deja como esta.
std::string fixLowercaseProgression(const std::string& lower, bool minorKey);

struct ProgressionPreset {
    const char* key;
    const char* name;
    const char* major;  // en tonalidad mayor
    const char* minor;  // en tonalidad menor
};
const std::vector<ProgressionPreset>& progressionPresets();

// Una disposicion por acorde: 'voices' notas entre lo y hi, con el menor movimiento posible entre acordes.
std::vector<std::vector<int>> voiceLead(const std::vector<Chord>& chords, int voices = 4, int lo = 50, int hi = 74);

// ---- Tiempo ----
struct Grid {
    double samplesPerBeat = 24000.0;
    int beatsPerBar = 4;
    int64_t at(double beats) const { return int64_t(beats * samplesPerBeat + 0.5); }
    int64_t bar() const { return at(beatsPerBar); }
};
Grid gridOf(const Project& p);

// ---- Partes ----
enum class ChordRhythm { Sustained, Half, Quarter, Eighths, Arpeggio, Tresillo, Count };
const char* chordRhythmKey(ChordRhythm r);   // "sostenidos", "blancas", "negras", "corcheas", "arpegio", "tresillo"
const char* chordRhythmName(ChordRhythm r);  // en espanol para la interfaz
bool chordRhythmFromKey(const std::string& k, ChordRhythm& out);

// Acordes: cada acorde dura barsPerChord compases. Notas desde 0.
std::vector<MidiNote> chordPart(const std::vector<Chord>& chords, const std::vector<std::vector<int>>& voicings,
                                const Grid& g, int barsPerChord, ChordRhythm rhythm, int velocity = 88);

enum class BassStyle { Root, Eighths, Octaves, Tresillo, Count };
const char* bassStyleKey(BassStyle b);   // "fundamental", "corcheas", "octavas", "tresillo"
const char* bassStyleName(BassStyle b);
bool bassStyleFromKey(const std::string& k, BassStyle& out);
// Bajo entre Do2 (36) y Si2 (47): la fundamental (o el bajo del acorde con barra).
std::vector<MidiNote> bassPart(const std::vector<Chord>& chords, const Grid& g, int barsPerChord, BassStyle style,
                               int velocity = 100);

enum class DrumStyle { Reggaeton, Trap, BoomBap, Pop, House, Rock, Count };
const char* drumStyleKey(DrumStyle s);   // "reggaeton", "trap", "boombap", "pop", "house", "rock"
const char* drumStyleName(DrumStyle s);
int drumStyleBpm(DrumStyle s);           // tempo tipico (para sugerirlo)
bool drumStyleFromKey(const std::string& k, DrumStyle& out);
struct DrumOptions {
    int bars = 4;
    bool fills = true;     // redoble al final de cada grupo de 4 compases y platillo al empezar el siguiente
    float swing = 0.0f;    // 0 = recto .. 1 = semicorcheas de tresillo (las pares se retrasan 1/3)
    float humanize = 0.15f;  // variacion de la velocidad (0..1)
    uint32_t seed = 1;
};
// Mapa General MIDI (ver drumNoteName en dsp/instruments/instrument.h).
std::vector<MidiNote> drumPart(DrumStyle style, const Grid& g, const DrumOptions& o);

struct MelodyOptions {
    int low = 64;   // Mi4
    int high = 84;  // Do6
    float density = 0.5f;  // 0 notas largas .. 1 muchas notas cortas
    uint32_t seed = 1;
    int velocity = 96;
};
// Melodia sobre los acordes: en los tiempos fuertes y en las notas largas, notas del acorde; entre medias, notas de
// la escala por grados conjuntos; frases de 4 compases (el 3.º repite el ritmo y el dibujo del 1.º) y termina en la
// tonica. Sin saltos de mas de una octava.
std::vector<MidiNote> melodyPart(const std::vector<Chord>& chords, const Grid& g, int barsPerChord, int key,
                                 pitch::Scale scale, const MelodyOptions& o);

// ---- En el proyecto ----
enum class PartKind { Chords, Bass, Drums, Melody, Count };
const char* partKindKey(PartKind k);   // "acordes", "bajo", "bateria", "melodia"
const char* partKindName(PartKind k);  // "Acordes", "Bajo", "Bateria", "Melodia"

struct Settings {
    int key = 0;
    pitch::Scale scale = pitch::Scale::Major;
    std::string progression = "I V vi IV";
    int barsPerChord = 1;
    int repeats = 1;  // veces que se repite la progresion
    ChordRhythm chordRhythm = ChordRhythm::Sustained;
    BassStyle bassStyle = BassStyle::Root;
    DrumStyle drumStyle = DrumStyle::Pop;
    DrumOptions drums;     // bars se calcula
    MelodyOptions melody;
};

// Tonalidad del proyecto (Project::key, p. ej. "La menor"); si no hay o no se entiende, Do mayor. false si no habia.
bool keyFromProject(const Project& p, int& key, pitch::Scale& scale);
// Compases que ocupa la progresion (acordes x compases por acorde x repeticiones).
int partBars(const Settings& s, size_t chords);
// Notas de una parte (desde 0). false + error si la progresion no se entiende.
bool buildPart(PartKind kind, const Settings& s, const Grid& g, std::vector<MidiNote>& out, std::string& error);

struct PartResult {
    std::string trackId, clipId;
    size_t notes = 0;
    bool newTrack = false;
};
// Pone la parte en el proyecto en la posicion 'at' (en muestras). Si 'replaceClipId' es un clip MIDI que existe,
// le cambia las notas (y el largo) en lugar de crear otro. Si no, la pone en 'trackId' (pista de instrumento) o,
// si esta vacio o no existe, en una pista nueva con el sonido adecuado (SURGE Drums para la bateria, Synth "pad",
// "bass" o "lead" para el resto). La llamada la envuelve la interfaz en un paso de deshacer.
bool addPartToProject(Project& p, PartKind kind, const Settings& s, int64_t at, const std::string& trackId,
                      const std::string& replaceClipId, PartResult& out, std::string& error);

}  // namespace surge::compose
