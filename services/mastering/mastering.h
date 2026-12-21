#pragma once
// Mastering automatico (fase 10).
//
// Parte de la mezcla ya renderizada (sin la cadena de mastering anterior y con el fader del
// master a 0 dB) y propone una cadena de efectos SURGE para el master:
//   1. EQ: corte de subgraves a 25 Hz y, si se pide, una correccion tonal suave (estanterias
//      de graves y agudos, como mucho +-2 dB) cuando la pendiente del espectro se aleja de
//      una referencia aproximada propia (-3 dB por octava en energia por octava, 125 Hz-8 kHz).
//   2. Compresor de "pegamento": 1,5:1, ataque 30 ms, liberacion 250 ms, umbral 2 dB por debajo
//      del nivel de las partes fuertes (percentil 90 de bloques de 400 ms). Reduce ~1 dB.
//   3. Limitador true peak con el techo elegido y la ganancia que deja la sonoridad integrada
//      (BS.1770-4) en el objetivo.
// La ganancia se busca simulando la cadena con los mismos procesadores que usa la
// reproduccion y la exportacion (deterministas), asi lo medido es lo que se exporta.

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "engine/audio/audio_buffer.h"
#include "engine/timeline/project.h"

namespace surge {

struct MasterPreset {
    const char* key;
    const char* name;
    double lufs;
    double ceilingDb;
    const char* note;
};
const std::vector<MasterPreset>& masterPresets();
const MasterPreset* findMasterPreset(const std::string& key);

struct MasterSettings {
    double targetLufs = -14.0;
    double ceilingDb = -1.0;
    bool tonal = true;  // correccion tonal suave
    bool glue = true;   // compresor de pegamento
};

constexpr int kMasterBands = 9;  // octavas de 63 Hz a 16 kHz
extern const double kMasterBandHz[kMasterBands];

struct MasterAnalysis {
    bool silent = true;
    double lufs = -200, truePeakDb = -200, samplePeakDb = -200;
    double loudBlockDb = -200;  // percentil 90 de bloques de 400 ms (dBFS RMS)
    double bandDb[kMasterBands] = {};  // energia por octava, relativa a la de 1 kHz
    double slope = 0;  // dB por octava (125 Hz - 8 kHz)
};

MasterAnalysis analyzeMaster(const AudioBuffer& mix);

struct MasterPlan {
    bool ok = false;
    std::string error;
    std::vector<Effect> chain;  // EQ, compresor (si glue) y limitador true peak; sin ids
    MasterAnalysis before;
    double lufsAfter = -200, truePeakAfter = -200, samplePeakAfter = -200;
    double gainDb = 0;       // ganancia de entrada del limitador
    double maxGrDb = 0;      // mayor reduccion del limitador (dB, <= 0)
    double lowShelfDb = 0, highShelfDb = 0;
    double compThresholdDb = 0;
    std::vector<std::string> notes;  // explicaciones y avisos para la persona
};

// Simula una cadena sobre un audio (misma alineacion que la exportacion: sin retraso).
// maxGrDb (opcional): mayor reduccion de ganancia del ultimo efecto dinamico de la cadena.
std::shared_ptr<AudioBuffer> applyChain(const AudioBuffer& in, const std::vector<Effect>& chain, double bpm,
                                        float* maxGrDb = nullptr, const std::atomic<bool>* cancel = nullptr);

MasterPlan planMaster(const AudioBuffer& mix, const MasterSettings& s, double bpm,
                      const std::atomic<bool>* cancel = nullptr, std::atomic<double>* progress = nullptr);

}  // namespace surge
