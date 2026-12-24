#pragma once
// Modelo de datos del proyecto. Es informacion pura (sin punteros a audio),
// asi el historial de deshacer puede copiarlo entero de forma barata y
// segura. El audio decodificado vive en el MediaPool, fuera del historial.
//
// Todas las posiciones temporales se guardan en muestras a la frecuencia de
// muestreo del proyecto.

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "dsp/analysis/peak_cache.h"
#include "dsp/effects/fx_params.h"
#include "dsp/instruments/instrument.h"
#include "engine/audio/audio_buffer.h"
#include "engine/audio/media_decoder.h"

namespace surge {

enum class TrackRole {
    LeadVocal,
    SecondVocal,
    Doubles,
    Harmonies,
    Adlibs,
    Instrumental,
    Drums,
    Bass,
    Ambience,
    Other,
    Count
};

const char* trackRoleName(TrackRole r);
uint32_t trackRoleColor(TrackRole r);  // 0xRRGGBB
TrackRole trackRoleFromString(const std::string& s);
const char* trackRoleKey(TrackRole r);
bool isVocalRole(TrackRole r);

// SURGE TUNE: afinacion de un clip. El audio afinado es un derivado: se puede volver a
// calcular a partir del original ('sourceMediaId') y de estos datos.
struct TuneNote {
    int first = 0, last = 0;  // analisis (cada pitch::hopFor() muestras) dentro de la region
    float center = 0.0f;      // altura detectada (MIDI con decimales)
    float target = 0.0f;      // altura deseada
};
struct ClipTune {
    std::string sourceMediaId;  // vacio = clip sin afinar
    std::string tunedMediaId;
    int64_t sourceOffset = 0;   // inicio de la region afinada dentro del original
    int64_t length = 0;         // duracion de la region (= del medio afinado)
    bool active = true;         // suena la version afinada (falso = el original, para comparar)
    bool pending = false;       // y en cuanto este calculada tiene que sonar ella
    int key = 9;                // 0 = Do
    int scale = 2;              // pitch::Scale
    float amount = 1.0f;        // 0..1
    float flatten = 0.0f;       // 0..1
    float transitionMs = 40.0f;
    std::vector<TuneNote> notes;
    bool empty() const { return sourceMediaId.empty(); }
};

// Restauracion (fase 8): version limpia de todo el medio original (ruido, clics, zumbido,
// saturacion). El medio restaurado dura lo mismo que el original: el desplazamiento del clip
// no cambia. Si el clip se afina despues, la afinacion parte del medio restaurado.
struct ClipRestore {
    std::string sourceMediaId;    // vacio = clip sin restaurar
    std::string restoredMediaId;
    bool active = true;           // suena lo restaurado (falso = el original, para comparar)
    bool pending = false;         // y en cuanto este calculado tiene que sonar eso
    bool noise = false;
    float noiseDb = 12.0f;        // reduccion maxima
    float noiseSensitivity = 1.0f;
    int64_t profileStart = 0, profileLength = 0;  // perfil de ruido en el original (0 = automatico)
    bool clicks = false;
    float clickSensitivity = 1.0f;
    int humHz = 0;                // 0 = no, 50 o 60
    int humHarmonics = 8;
    bool declip = false;
    bool empty() const { return sourceMediaId.empty(); }
    bool anything() const { return noise || clicks || humHz > 0 || declip; }
};

// Estirar en el tiempo, cambiar el tono y dar la vuelta (1.10). El medio estirado es el original entero ya cambiado:
// 'offset' y 'length' del clip van en muestras del estirado. Se calcula a partir del original (o de su version
// restaurada); si el clip esta afinado, la afinacion parte del medio estirado. Ver engine/timeline/clip_stretch.h.
struct ClipStretch {
    std::string sourceMediaId;     // vacio = clip sin estirar
    std::string stretchedMediaId;
    int64_t sourceFrames = 0;      // duracion del original en muestras del proyecto
    double ratio = 1.0;            // duracion nueva / duracion original
    double semitones = 0.0;        // sin cambiar la duracion (en modo cinta no se usa)
    int mode = 0;                  // stretch::Mode: 0 ritmo, 1 voz, 2 cinta
    bool reverse = false;
    bool empty() const { return sourceMediaId.empty(); }
    bool neutral() const { return ratio == 1.0 && semitones == 0.0 && !reverse; }
};

// Nota MIDI de un clip (fase 9). 'start' es relativo al origen del clip (clip.start -
// clip.offset), igual que una muestra dentro de un medio: recortar o dividir el clip no
// mueve las notas en el tiempo. Solo suenan las que empiezan dentro del clip; las que
// pasan de su final se cortan ahi.
struct MidiNote {
    int64_t start = 0;
    int64_t length = 0;
    int pitch = 60;     // 0..127
    int velocity = 100; // 1..127
    // Silaba que se canta en la nota ("" = ninguna). "bai-" = la palabra sigue en la nota siguiente; "-" = la silaba
    // anterior se alarga hasta aqui (adorno). No cambia como suena la nota.
    std::string text{};
    bool operator==(const MidiNote& o) const {
        return start == o.start && length == o.length && pitch == o.pitch && velocity == o.velocity && text == o.text;
    }
};

struct Clip {
    std::string id;
    std::string mediaId;
    std::string name;
    int64_t start = 0;    // posicion en la linea temporal
    int64_t offset = 0;   // desplazamiento dentro del medio original
    int64_t length = 0;   // duracion en la linea temporal
    float gainDb = 0.0f;
    int64_t fadeIn = 0;   // muestras
    int64_t fadeOut = 0;  // muestras
    bool muted = false;
    // Tomas: los clips grabados sobre el mismo tramo comparten grupo; solo suena el elegido.
    std::string takeGroup;
    int takeNo = 0;  // 1, 2, 3... en orden de grabacion (0 = no es una toma)
    ClipTune tune;   // SURGE TUNE (vacio si no esta afinado)
    ClipRestore restore;  // restauracion (vacio si no esta restaurado)
    ClipStretch stretch;  // duracion, tono y sentido (vacio si no se ha cambiado)
    // Clip MIDI (solo en pistas de instrumento): no tiene medio; suena con el instrumento.
    bool midi = false;
    std::vector<MidiNote> notes;  // sin orden fijo (el indice identifica la nota al editar)

    int64_t end() const { return start + length; }
};

// Punto de automatizacion de volumen (dB relativos al fader; <= kAutoMinDb = silencio).
struct AutoPoint {
    int64_t pos = 0;
    float db = 0.0f;
};
constexpr float kAutoMinDb = -60.0f;
constexpr float kAutoMaxDb = 6.0f;

// Valor de la automatizacion en 'pos' (interpolacion lineal en dB; antes del primer
// punto vale el primero y despues del ultimo, el ultimo). Sin puntos: 0 dB.
float automationDbAt(const std::vector<AutoPoint>& pts, int64_t pos);
// Ganancia lineal de un valor de automatizacion.
float automationGain(float db);

// Automatizacion de otros parametros (1.5). El objetivo es "pan" o "fx/<id del efecto>/<clave del
// parametro>"; los puntos guardan el valor en las unidades del parametro (AutoPoint::db = valor).
struct ParamLane {
    std::string target;
    std::vector<AutoPoint> points;  // ordenados por posicion
};
// Que se puede automatizar en una pista y como se dibuja: "" = volumen (dB), "pan", parametros de efecto.
struct AutoTargetInfo {
    std::string target;
    std::string label;  // "Volumen", "Panorama", "Compresor · Umbral"
    std::string unit;
    float min = 0, max = 1, def = 0;
    bool log = false;
};
// Valor en 'pos' de una lista de puntos (interpolacion lineal; fuera, el extremo). Sin puntos: def.
float automationValueAt(const std::vector<AutoPoint>& pts, int64_t pos, float def);
// Posicion vertical (0..1) de un valor y al reves, segun la escala del objetivo.
float autoNormOf(const AutoTargetInfo& ti, float v);
float autoValueOfNorm(const AutoTargetInfo& ti, float n);

// Plugin VST3 de un efecto de tipo FxType::Plugin.
struct PluginRef {
    std::string path;    // paquete .vst3 (UTF-8)
    std::string uid;     // clase dentro del paquete (32 cifras hexadecimales)
    std::string name;    // para mostrar aunque el plugin no este instalado
    std::string vendor;
    std::string state;   // estado binario del plugin (ver vst3::Plugin::getState)
    bool operator==(const PluginRef&) const = default;
};

// Efecto insertado en una cadena (pista, bus o master).
struct Effect {
    std::string id;
    FxType type = FxType::Eq;
    bool enabled = true;
    FxParams params{};
    PluginRef plugin;  // solo FxType::Plugin
    // Sidechain (1.5, compresor y puerta): pista cuya senal (tras su fader) controla el efecto.
    // Vacio = la propia senal.
    std::string sidechain;
};

// Envio de una pista a un bus (retorno de efectos).
struct Send {
    std::string busId;
    float levelDb = -12.0f;  // <= kAutoMinDb: silencio
    bool preFader = false;   // antes del fader (no le afectan el volumen ni la automatizacion)
};

// Bus: suma de pistas (por su salida o por envios). Sale al master o a otro bus (1.5).
struct Bus {
    std::string id;
    std::string name;
    std::string outputBus;  // vacio = master
    uint32_t color = 0x3FB8FF;
    float volumeDb = 0.0f;
    float pan = 0.0f;
    bool mute = false;
    std::vector<Effect> inserts;
};

// Instrumento de una pista de instrumento.
struct Instrument {
    InstrumentType type = InstrumentType::Synth;
    InstParams params = instrumentDefaults(InstrumentType::Synth);
    std::string sampleMediaId;  // Sampler: audio que toca
};

enum class TrackKind { Audio, Instrument };

struct Track {
    std::string id;
    std::string name;
    TrackRole role = TrackRole::Other;
    uint32_t color = 0x8965FF;
    float volumeDb = 0.0f;  // fader
    float pan = 0.0f;       // -1 izquierda .. +1 derecha
    bool mute = false;
    bool solo = false;
    bool armed = false;
    // Entrada que graba (1.3): -1 = la de Ajustes (Entrada y grabacion); si no, primer canal (0 = entrada 1)
    // y si son dos canales seguidos (estereo).
    int inputChannel = -1;
    bool inputStereo = false;
    bool polarityInvert = false;
    float height = 84.0f;   // altura en pixeles logicos en la Playlist
    std::vector<Clip> clips;
    std::vector<AutoPoint> volumeAuto;  // ordenados por posicion
    std::vector<ParamLane> paramAuto;   // panorama y parametros de efectos (1.5)
    std::vector<Effect> inserts;        // en orden de procesado, antes del fader
    std::vector<Send> sends;
    std::string outputBus;              // vacio = master
    TrackKind kind = TrackKind::Audio;  // las de instrumento llevan clips MIDI
    Instrument instrument;
    bool isInstrument() const { return kind == TrackKind::Instrument; }
};

// Objetivos automatizables de una pista: volumen, panorama y los parametros continuos de sus efectos
// SURGE (los plugins de otros fabricantes y los selectores de opciones no).
std::vector<AutoTargetInfo> automationTargets(const Track& t);
bool automationTargetInfo(const Track& t, const std::string& target, AutoTargetInfo& out);
std::vector<AutoPoint>* automationPoints(Track& t, const std::string& target, bool create = false);
const std::vector<AutoPoint>* automationPoints(const Track& t, const std::string& target);


struct Marker {
    std::string id;
    std::string name;
    int64_t position = 0;
};

// Linea de la letra (fase 8): texto y momento en que empieza (muestras; -1 = sin tiempo).
struct LyricLine {
    int64_t time = -1;
    std::string text;
    bool operator==(const LyricLine& o) const { return time == o.time && text == o.text; }
};

// Mastering automatico aplicado (fase 10): sus efectos son los ultimos del master.
struct MasteringInfo {
    bool active = false;
    std::string preset;  // clave de masterPresets()
    double targetLufs = -14.0, ceilingDb = -1.0;
    bool tonal = true, glue = true;
    std::vector<std::string> fxIds;  // efectos del master que puso el mastering
    double lufsBefore = -200, lufsAfter = -200, tpBefore = -200, tpAfter = -200, maxGrDb = 0;
    std::vector<std::string> notes;
    bool operator==(const MasteringInfo&) const = default;
};

// Instrumental creada a peticion (services/beat): que pistas, buses y marcadores son suyos y la receta con la que se
// hizo, para poder cambiarla otro dia ("mas triste", "cambia solo la melodia") sin tocar lo demas del proyecto.
struct BeatInfo {
    std::string recipe;  // vacia = el proyecto no tiene instrumental de este tipo
    int64_t start = 0;
    std::vector<std::pair<std::string, std::string>> tracks;  // parte ("bombo", "melodia"...) -> id de pista
    std::vector<std::string> busIds, markerIds;
    // La version de la IA de musica, si la hay (services/beat, putAi): sus pistas de audio van en 'tracks' con las partes "ia...". Aqui, que receta tocaba y
    // que pistas de SURGE se callaron al ponerla, en que tono le ha salido, si no es el de la receta ("Gm"), y si la invento ella o toca las notas de SURGE.
    std::string aiRecipe, aiKey;
    bool aiOwn = false;
    std::vector<std::string> hushed;
    bool empty() const { return recipe.empty(); }
    bool operator==(const BeatInfo&) const = default;
};

// Cancion cantada (services/song): la letra, la melodia y las voces que la cantan. 'recipe' es la cancion entera en texto
// (song::songToText), para poder cambiar una linea o volver a cantarla.
// Lo que la IA de musica ha repasado de un audio cantado: otro igual de largo, con cada verso en la misma muestra. Que suene uno u otro es cambiar el audio de sus
// clips (services/song/song_polish.h); el que no suena sigue siendo de la cancion y se guarda con ella.
struct PolishSpan {
    int64_t from = 0, to = 0;  // un verso, en muestras de ese audio
    int why = 0;               // 0: repasado. Si no, se ha probado y se ha quedado como estaba (song::PolishWhy)
    bool operator==(const PolishSpan&) const = default;
};
struct SungPolish {
    std::string from, to;      // el cantado y el repasado
    std::vector<PolishSpan> spans;
    bool operator==(const SungPolish&) const = default;
};
struct SongInfo {
    std::string recipe;    // vacia = el proyecto no tiene ninguna
    int64_t start = 0;     // donde empieza (muestras)
    std::string melodyId;  // pista MIDI con la melodia y su letra
    std::string choirId;   // y la de los coros, callada: para quien la canta el mismo
    std::string asideId;   // donde queda, callada, la voz de la persona de los versos que ya no estan
    std::vector<std::pair<std::string, std::string>> tracks;  // voz ("principal", "coro-alto"...) -> id de su pista de audio
    std::vector<std::string> busIds;
    std::vector<std::string> media;   // los audios que ha cantado el programa: lo demás que haya en esas pistas es de la persona
    std::vector<SungPolish> polish;   // y los que ha repasado la IA
    bool empty() const { return recipe.empty(); }
    bool operator==(const SongInfo&) const = default;
};

struct Project {
    // 2: efectos, envios y buses; 3: instrumentos y MIDI; 4: mastering y limitador true peak;
    // 5: bus a bus, sidechain y automatizacion de parametros; 6: clips estirados, instrumentos de 2.0 e instrumental
    // a peticion
    static constexpr int kFormatVersion = 6;

    std::string id;
    std::string name = "Proyecto sin título";
    std::string createdAt;
    int sampleRate = 48000;
    double bpm = 120.0;
    int timeSigNum = 4;
    int timeSigDen = 4;
    std::string key;           // tonalidad declarada por el usuario
    // Lo que puso el programa al oir lo que se importaba. Mientras 'key' y 'bpm' sigan siendo esos, nadie los ha elegido.
    std::string heardKey;
    double heardBpm = 0;
    float masterVolumeDb = 0.0f;
    // Pinchazo automatico (1.3): al grabar solo se cambia [punchIn, punchOut); antes suena el preroll.
    bool punchEnabled = false;
    int64_t punchIn = 0, punchOut = 0;
    bool loopEnabled = false;
    bool autoCrossfades = true;  // fundido cruzado automatico donde se solapan clips de una pista
    int64_t loopStart = 0;
    int64_t loopEnd = 0;
    std::vector<Track> tracks;
    std::vector<Bus> buses;
    std::vector<Effect> masterInserts;  // antes del fader del master
    std::vector<Marker> markers;
    std::vector<LyricLine> lyrics;  // letra de la cancion (vacia = sin letra)
    MasteringInfo mastering;
    BeatInfo beat;                  // instrumental creada a peticion
    SongInfo song;                  // cancion cantada sobre ella

    Track* findTrack(const std::string& id);
    const Track* findTrack(const std::string& id) const;
    Clip* findClip(const std::string& id, Track** owner = nullptr);
    const Clip* findClip(const std::string& id) const;
    Bus* findBus(const std::string& id);
    const Bus* findBus(const std::string& id) const;
    int busIndex(const std::string& id) const;
    // Busca un efecto en cualquier cadena. 'chain' recibe la cadena que lo contiene.
    Effect* findEffect(const std::string& id, std::vector<Effect>** chain = nullptr);
    // Final del ultimo clip.
    int64_t contentEnd() const;
    double samplesPerBeat() const { return sampleRate * 60.0 / (bpm > 0 ? bpm : 120.0); }
    double samplesPerBar() const { return samplesPerBeat() * timeSigNum * (4.0 / timeSigDen); }
};

// Medio importado (no forma parte del historial de deshacer).
struct MediaItem {
    std::string id;
    std::string path;          // ruta absoluta UTF-8
    std::string name;          // nombre de archivo
    MediaInfo info;            // propiedades del archivo original
    AudioBufferPtr buffer;     // audio a la frecuencia del proyecto
    // Audio calculado por la app (afinacion) que aun no esta en disco: se escribe al guardar.
    // Si falta, se vuelve a calcular desde el original.
    bool derived = false;
    bool pendingWrite = false;
    PeakCachePtr peaks;
    bool missing = false;
    std::string error;
    uint64_t stamp = 0;  // fileStamp() al leerlo: si el archivo cambia, volver a importarlo lo lee otra vez
};

class MediaPool {
public:
    void add(std::shared_ptr<MediaItem> item) { items_[item->id] = std::move(item); }
    std::shared_ptr<MediaItem> get(const std::string& id) const {
        auto it = items_.find(id);
        return it == items_.end() ? nullptr : it->second;
    }
    void remove(const std::string& id) { items_.erase(id); }
    void clear() { items_.clear(); }
    const std::map<std::string, std::shared_ptr<MediaItem>>& items() const { return items_; }
    std::shared_ptr<MediaItem> findByPath(const std::string& path) const;

private:
    std::map<std::string, std::shared_ptr<MediaItem>> items_;
};

// Canales de entrada que graba una pista: [first, first + count) de los 'available' que da la interfaz.
// Con inputChannel < 0 se usa el modo global (0 = estereo 1+2, 1 = entrada 1, 2 = entrada 2). Si la
// interfaz tiene menos canales, se ajusta (un microfono mono graba siempre su unico canal).
void trackInputRoute(const Track& t, int globalMode, int available, int& first, int& count);
// "Entrada 3", "Entradas 1-2 (estereo)".
std::string inputRouteName(int first, int count);

// Operaciones de edicion puras (validan y devuelven false si no aplican).
namespace edit {
Track& addTrack(Project& p, const std::string& name, TrackRole role);
bool removeTrack(Project& p, const std::string& trackId);
bool moveTrack(Project& p, const std::string& trackId, int newIndex);
std::string duplicateTrack(Project& p, const std::string& trackId);
// Voice Lab: crea debajo de la pista del clip 'clipId' una pista con la misma
// configuracion (volumen, panorama, efectos clonados, envios y salida) y pone en
// ella 'media' en la misma posicion, con la ganancia y los fundidos del clip.
// Si 'muteOriginal', silencia la pista original para escuchar la conversion.
// 'intoTrack': pista ya creada por una llamada anterior (para convertir una pista entera, clip a clip).
struct ConvertedPlacement {
    std::string trackId, clipId;
};
ConvertedPlacement addConvertedVoice(Project& p, const std::string& clipId, const MediaItem& media,
                                     const std::string& trackName, bool muteOriginal, const std::string& intoTrack = {});
// Separacion de pistas (fase 8): una pista nueva por cada parte, en orden, justo debajo
// de la del clip, con clips en la misma posicion. 'muteOriginalClip' silencia el clip
// original (no la pista). Devuelve una colocacion por parte (vacia si no se pudo).
struct StemToPlace {
    const MediaItem* media = nullptr;
    std::string trackName;
    TrackRole role = TrackRole::Other;
};
std::vector<ConvertedPlacement> addSeparatedStems(Project& p, const std::string& clipId,
                                                  const std::vector<StemToPlace>& stems, bool muteOriginalClip);
// Dobles y armonias (1.2): pista nueva justo debajo de 'afterTrackId' con la configuracion de la pista
// 'srcTrackId' (efectos clonados, envios, salida, automatizacion de volumen), volumen = el de la fuente +
// 'volumeOffsetDb', panorama 'pan', y 'media' entero en 'start'. Vacia si la fuente no existe.
ConvertedPlacement addVocalPart(Project& p, const std::string& srcTrackId, const std::string& afterTrackId,
                                const MediaItem& media, int64_t start, const std::string& trackName, TrackRole role,
                                float volumeOffsetDb, float pan);
std::string addClip(Project& p, const std::string& trackId, const MediaItem& media, int64_t start);
// ---- Instrumentos y MIDI (fase 9) ----
Track& addInstrumentTrack(Project& p, const std::string& name, InstrumentType type);
// Clip MIDI vacio en una pista de instrumento ("" si la pista no es de instrumento).
std::string addMidiClip(Project& p, const std::string& trackId, int64_t start, int64_t length,
                        const std::string& name = "MIDI");
// Un clip puede ir en esa pista (MIDI en pistas de instrumento, audio en las de audio).
bool clipFitsTrack(const Clip& c, const Track& t);
bool removeClip(Project& p, const std::string& clipId);
bool moveClip(Project& p, const std::string& clipId, const std::string& toTrackId, int64_t newStart);
// Divide el clip en 'position' (linea temporal). Devuelve el id de la parte derecha.
std::string splitClip(Project& p, const std::string& clipId, int64_t position);
std::string duplicateClip(Project& p, const std::string& clipId);
// Recorta los bordes; 'mediaFrames' limita la extension a la duracion del medio.
bool trimClipStart(Project& p, const std::string& clipId, int64_t newStart, int64_t mediaFrames);
bool trimClipEnd(Project& p, const std::string& clipId, int64_t newEnd, int64_t mediaFrames);

// ---- SURGE TUNE ----
// Posicion del clip dentro del medio original (aunque suene la version afinada).
int64_t clipSourceOffset(const Clip& c);
// Pone en el clip la version afinada 'tunedMediaId' con los datos 'data' (region incluida).
// Si el clip no estaba afinado, el original pasa a ser su medio actual. false si el clip
// no existe o no cabe en la region.
bool applyClipTune(Project& p, const std::string& clipId, const std::string& tunedMediaId, ClipTune data);
// A/B: suena la version afinada (true) o el original (false).
bool setClipTuneActive(Project& p, const std::string& clipId, bool active);
// Vuelve al original y olvida la afinacion.
bool removeClipTune(Project& p, const std::string& clipId);
// Restauracion: solo en clips sin afinar (la afinacion depende del medio de partida).
// 'data.restoredMediaId' ya calculado; el original es el del clip (o el ya guardado).
bool applyClipRestore(Project& p, const std::string& clipId, ClipRestore data);
bool setClipRestoreActive(Project& p, const std::string& clipId, bool active);
bool removeClipRestore(Project& p, const std::string& clipId);

// ---- Automatizacion de volumen ----
// Anade un punto (o sustituye el que ya este en esa posicion). Devuelve su indice.
int setAutoPoint(Track& t, int64_t pos, float db);
bool removeAutoPoint(Track& t, int index);
// Automatizacion generica: target "" = volumen. Devuelve el indice del punto (-1 si el objetivo no existe).
int setLanePoint(Track& t, const std::string& target, int64_t pos, float value);
bool removeLanePoint(Track& t, const std::string& target, int index);
bool clearLane(Track& t, const std::string& target);

// ---- Varios clips a la vez ----
// Mueve los clips 'delta' muestras y 'trackDelta' pistas. Ningun clip puede quedar
// antes del inicio ni fuera de las pistas existentes: el desplazamiento se limita
// para que todos se muevan igual (se conserva la disposicion relativa).
// Devuelve false si no se movio nada.
bool moveClips(Project& p, const std::vector<std::string>& clipIds, int64_t delta, int trackDelta = 0);

// Portapapeles de clips: posiciones relativas al clip mas temprano y a la pista mas alta.
struct ClipClipboard {
    struct Item {
        Clip clip;          // start relativo a 'origin' (>= 0)
        int trackOffset = 0;
    };
    std::vector<Item> items;
    bool empty() const { return items.empty(); }
};
ClipClipboard copyClips(const Project& p, const std::vector<std::string>& clipIds);
// Lo copiado en una cancion a 'from' Hz, para pegarlo en otra a 'to': las notas siguen durando lo mismo. Solo clips MIDI.
ClipClipboard notesAtRate(ClipClipboard cb, int from, int to);
// Pega en 'at' empezando en la pista 'firstTrackIndex'. Si faltan pistas por debajo
// se crean. Devuelve los ids nuevos.
std::vector<std::string> pasteClips(Project& p, const ClipClipboard& cb, int firstTrackIndex, int64_t at);
// Indice de la pista que contiene el clip (-1 si no existe).
int trackIndexOfClip(const Project& p, const std::string& clipId);

// ---- Grabacion y tomas ----
struct TakeSegment {
    int64_t start = 0;   // posicion en la linea temporal
    int64_t offset = 0;  // muestra del archivo grabado
    int64_t length = 0;
};
// Reparte una captura en tomas. 'latency' = latencia de ida y vuelta a compensar: la muestra k
// de la captura corresponde a la posicion startPos + k - latency. Con loop (startPos < loopEnd)
// cada vuelta es una toma. Se descartan los tramos de menos de 'minLength' muestras.
std::vector<TakeSegment> recordSegments(int64_t startPos, int64_t latency, int64_t capturedFrames, bool loop,
                                        int64_t loopStart, int64_t loopEnd, int64_t minLength);
// Crea los clips de una grabacion en un grupo de tomas nuevo. Suena la ultima toma completa
// (o la ultima si no hay ninguna completa). Los clips que ya estaban en la pista y quedan
// totalmente tapados por la toma activa se silencian y pasan al mismo grupo (tomas anteriores).
// Devuelve los ids creados en orden de grabacion.
std::vector<std::string> addRecordedTakes(Project& p, const std::string& trackId, const MediaItem& media,
                                          const std::vector<TakeSegment>& segs, const std::string& baseName);
// Pinchazo (1.3): recorta las tomas a la region [in, out) con 'xfade' muestras de mas a cada lado (si la
// captura las tiene) para el fundido cruzado con lo que queda fuera. Descarta lo que no llega a 'minLength'
// dentro de la region.
std::vector<TakeSegment> punchSegments(const std::vector<TakeSegment>& segs, int64_t in, int64_t out, int64_t xfade,
                                       int64_t minLength);
// Pone las tomas de un pinchazo: divide en 'in' y 'out' los clips de la pista que cruzan esos bordes (lo de
// fuera sigue sonando) y anade las tomas con addRecordedTakes (lo de dentro pasa a ser una toma anterior).
std::vector<std::string> addPunchTakes(Project& p, const std::string& trackId, const MediaItem& media,
                                       const std::vector<TakeSegment>& segs, const std::string& baseName, int64_t in,
                                       int64_t out);
// Tomas alternativas a un clip: los del mismo grupo y pista que se solapan con el en el tiempo
// (incluido el propio), ordenadas por numero de toma.
std::vector<std::string> takeAlternatives(const Project& p, const std::string& clipId);
// Hace sonar esa toma y silencia sus alternativas. false si el clip no es de ningun grupo.
bool chooseTake(Project& p, const std::string& clipId);
// Comping (1.3): en [from, to) suena la toma 'takeNo' y el resto de tomas de su grupo se silencia; fuera no
// cambia nada. Corta los clips del grupo en los bordes y deja un fundido cruzado de 'xfade' muestras en cada
// union entre tomas distintas (la de la derecha empieza antes, si el archivo tiene audio ahi). Devuelve los
// clips que suenan en el tramo (vacio si esa toma no tiene audio ahi).
std::vector<std::string> compRange(Project& p, const std::string& trackId, int takeNo, int64_t from, int64_t to,
                                   int64_t xfade);
// Numeros de toma presentes en la pista (ordenados), para los carriles de tomas.
std::vector<int> trackTakeNumbers(const Track& t);

// ---- Efectos, envios y buses ----
// Anade un efecto con sus valores por defecto al final de la cadena. Devuelve su id
// ("" si la cadena ya tiene kMaxInserts efectos).
std::string addEffect(std::vector<Effect>& chain, FxType type);
// Anade un plugin VST3 (FxType::Plugin). Vacio si la cadena esta llena.
std::string addPluginEffect(std::vector<Effect>& chain, const PluginRef& ref);
bool removeEffect(Project& p, const std::string& effectId);
// Mueve el efecto 'delta' posiciones dentro de su cadena.
bool moveEffect(Project& p, const std::string& effectId, int delta);
// Copia de una cadena con ids nuevos (duplicar pista, plantillas).
std::vector<Effect> cloneChain(const std::vector<Effect>& chain);
// Cadena basica de voz: corte de graves, de-esser, compresor y EQ de presencia.
bool addVocalChain(std::vector<Effect>& chain);
std::string addBus(Project& p, const std::string& name);
// Quita el bus y los envios y salidas que apuntaban a el.
bool removeBus(Project& p, const std::string& busId);
// Crea o actualiza el envio de la pista al bus. false si el bus no existe o no caben mas envios.
bool setSend(Project& p, const std::string& trackId, const std::string& busId, float levelDb, bool preFader);
bool removeSend(Project& p, const std::string& trackId, const std::string& busId);
bool setTrackOutput(Project& p, const std::string& trackId, const std::string& busId);
// Bus a bus (1.5): false si el destino no existe o haria un ciclo (un bus que acaba saliendo a si mismo).
bool setBusOutput(Project& p, const std::string& busId, const std::string& targetBusId);
// Sidechain (1.5): 'sourceTrackId' controla el compresor o la puerta 'effectId' (vacio = quitarlo). false si
// el efecto no lo admite, la fuente no existe, es la misma pista o haria un ciclo entre pistas.
bool setSidechain(Project& p, const std::string& effectId, const std::string& sourceTrackId);
bool fxSupportsSidechain(FxType t);
// Pista, bus o master ("") donde esta un efecto; false si no existe.
Effect* findEffect(Project& p, const std::string& effectId, std::string* ownerTrackId = nullptr);
}  // namespace edit

}  // namespace surge
