#pragma once
// Produccion vocal inteligente (1.2): analisis de una toma de voz y cadena de efectos propuesta.
//
// Todo es medicion local sobre el audio de la pista (sin red, sin modelos):
//  - Nivel: pico de muestra, true peak 4x y LUFS integrados (BS.1770-4, los mismos del medidor).
//  - Recortes: tramos de 3 o mas muestras seguidas a -0,1 dBFS o mas.
//  - Ruido de fondo: percentil 10 de bloques de 20 ms (sin contar el silencio digital) y relacion
//    senal/ruido con el percentil 95.
//  - Tono: YIN de SURGE TUNE: rango (percentiles 5 y 95), nota media, tonalidad y desafinacion media
//    de las notas respecto al semitono mas cercano (La = 440 Hz).
//  - Sibilancia: bloques sin tono con mas de un 25 % de la energia entre 5 y 10 kHz; frecuencia
//    dominante entre 4 y 11 kHz.
//  - Respiraciones: tramos sin tono de 120 a 900 ms, por encima del ruido y bastante por debajo de la voz,
//    que no son sibilancias.
//  - Plosivas ("p", "b"): golpes de 20 ms con mas de la mitad de la energia por debajo de 100 Hz.
//  - Balance tonal de las partes con tono: energia por bandas respecto al total.
// Los umbrales son reglas propias documentadas, no un modelo entrenado: orientan, no sustituyen el oido.

#include <atomic>
#include <string>
#include <vector>

#include "engine/audio/audio_buffer.h"
#include "engine/timeline/project.h"

namespace surge::vocal {

struct TimeRange {
    double start = 0, end = 0;  // segundos
};

enum class Severity { Info, Warning, Problem };

struct Issue {
    Severity severity = Severity::Info;
    std::string code;        // "clip", "noise", "sibilance", "plosive", "breath", "mud", "dull", "low", "hot", "dc", "pitch"
    std::string text;        // que pasa
    std::string suggestion;  // que hacer
    std::vector<TimeRange> where;  // primeros casos (como mucho 20)
};

// Bandas del balance tonal (energia relativa al total, dB).
enum Band { BandLow, BandMud, BandMid, BandPresence, BandSib, BandAir, kBands };
const char* bandName(int b);

struct Report {
    bool ok = false;
    std::string error;
    double seconds = 0;
    int sampleRate = 48000;
    // Nivel
    double samplePeakDb = -200, truePeakDb = -200, lufs = -200;
    double activeDb = -200;     // percentil 95 de bloques de 20 ms (dBFS RMS)
    double activePeakDb = -200; // percentil 90 del pico de los bloques con voz: lo que ve el detector del compresor
    double floorDb = -200;      // ruido de fondo: lo que suena cuando la voz calla
    double snrDb = 0;
    double dynamicsDb = 0;      // percentil 95 - percentil 20 de los bloques cantados (con tono)
    double dcOffset = 0;
    int clipEvents = 0;
    double voiceRatio = 0;      // fraccion del tiempo con voz (por encima del ruido)
    // Tono
    double voicedRatio = 0;     // fraccion del tiempo con tono detectado
    bool pitchOk = false;
    float lowMidi = 0, highMidi = 0, medianMidi = 0;
    bool keyOk = false;
    int key = 0;
    int scale = 0;              // pitch::Scale
    std::string keyText;
    double meanDetuneCents = 0; // |centro de cada nota - semitono mas cercano|, media ponderada (al hablar, unos 25: es el azar)
    double sungRatio = 0;       // fraccion del tiempo con tono en notas que se sostienen: hablando, casi nada; cantando, desde 0,45
    // Consonantes y ruidos de boca
    int sibilantEvents = 0;
    double sibilantsPerMin = 0;
    double sibilanceDb = -200;  // nivel de la banda 5-10 kHz en las eses respecto a la voz (dB)
    double sibFreqHz = 6500;    // frecuencia dominante de las eses
    double sibPeakP75Db = -200; // pico del paso alto a sibFreqHz en las eses (percentil 75, dBFS)
    double voicedHfP90Db = -200;// pico del mismo paso alto en las vocales (percentil 90, dBFS)
    int breaths = 0;
    int plosives = 0;
    // Balance tonal de las partes con tono (dB respecto a la energia total)
    double bandDb[kBands] = {};
    std::vector<Issue> issues;
    // Bloques de 20 ms con tono y voz (para medir otras versiones del mismo audio en los mismos sitios).
    int64_t blockFrames = 960;
    std::vector<unsigned char> voicedBlocks;
    std::vector<unsigned char> sibBlocks;  // bloques con eses (mismo tamano de bloque)
    std::vector<TimeRange> breathRanges, plosiveTimes, clipTimes, sibilantRanges;
    std::vector<TimeRange> breathAll;  // todas las respiraciones (breathRanges: solo las 20 primeras)
};

// Analiza el audio (se mezcla a mono). cancel/progress opcionales.
Report analyze(const AudioBuffer& buf, const std::atomic<bool>* cancel = nullptr,
               std::atomic<double>* progress = nullptr);

// Es alguien cantando o hablando, solo: casi todo lo que suena tiene tono y esta donde esta la voz. Una bateria no lo tiene, un bajo va por debajo y una
// mezcla tiene de todo. Un instrumento que lleva una melodia el solo puede pasar por voz.
bool soundsLikeVoice(const Report& r);

// Resumen en lineas de texto para la interfaz y SURGE PRODUCER.
std::vector<std::string> describe(const Report& r);

// ---- Cadena propuesta ----
enum class Style { Urban, Pop, RnB, Rap, Podcast, Count };
const char* styleKey(Style s);   // "urbano", "pop", "rnb", "rap", "podcast"
const char* styleName(Style s);  // "Urbano (reggaeton, trap)", ...
bool styleFromText(const std::string& text, Style& out);

struct ChainOptions {
    Style style = Style::Pop;
    bool autotune = false;  // incluir afinacion automatica (si hay tonalidad)
    bool gate = true;       // puerta suave si el ruido de fondo es alto
};

struct ChainPlan {
    bool ok = false;
    std::string error;
    std::vector<Effect> chain;       // efectos SURGE sin id, en orden
    std::vector<std::string> notes;  // por que cada ajuste
    // Comprobacion con la cadena aplicada al mismo audio (simulacion determinista, como la exportacion)
    bool simulated = false;
    double lufsAfter = -200, truePeakAfter = -200, dynamicsAfter = 0, sibilanceAfter = -200;
};

ChainPlan planChain(const Report& r, const ChainOptions& o);
// Aplica la cadena al audio analizado y mide el resultado (rellena los campos *After). Antes ajusta con medidas
// el umbral del compresor (picos que le llegan de verdad, tras la EQ) y su ganancia de salida (misma sonoridad).
void simulate(const AudioBuffer& raw, const Report& r, double bpm, ChainPlan& plan,
              const std::atomic<bool>* cancel = nullptr);

// Proyecto con solo la pista indicada, sin sus efectos ni envios, fader a 0 dB y sin cadena de master:
// lo que se analiza es la toma tal cual.
Project rawSoloProject(const Project& p, const std::string& trackId);

}  // namespace surge::vocal
