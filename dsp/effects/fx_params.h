#pragma once
// Efectos SURGE: tipos, parametros y valores por defecto.
//
// Este archivo es informacion pura (sin estado de audio) para que el modelo
// del proyecto pueda guardar los efectos y el historial de deshacer pueda
// copiarlos. El procesado vive en fx_processor.h.

#include <array>
#include <string>

namespace surge {

constexpr int kFxMaxParams = 16;
constexpr int kMaxInserts = 8;   // efectos por cadena (pista, bus o master)
constexpr int kMaxSends = 8;     // envios por pista
constexpr int kMaxBuses = 32;

// Count marca el final de los efectos SURGE. Plugin (fuera de ese rango) es un plugin VST3
// externo: no tiene parametros propios (los suyos viven en su estado, ver Effect::plugin).
enum class FxType : int { Eq, Compressor, DeEsser, Gate, Reverb, Delay, Saturation, Limiter, Tune, TpLimiter, Count, Plugin = 64 };

enum class FxScale : unsigned char {
    Linear,
    Log,     // el control se mueve en escala logaritmica (frecuencias, tiempos)
    Choice,  // valores enteros 0..max con nombre
    Toggle,  // 0 / 1
};

struct FxParamInfo {
    const char* key;   // identificador estable (se guarda en el proyecto)
    const char* name;  // texto en espanol
    const char* unit;  // "Hz", "dB", "ms", "%", ""
    float min, max, def;
    FxScale scale;
    const char* const* choices = nullptr;  // solo Choice: max+1 nombres
    // Si es >= 0, el valor 'offValue' significa "apagado" (filtros en su extremo).
    float offValue = -1.0f;
    bool hasOff = false;
};

struct FxInfo {
    FxType type;
    const char* key;          // "eq", "compressor", ...
    const char* name;         // "EQ parametrico"
    const char* shortName;    // para las tiras del mezclador
    const char* description;  // una linea
    int numParams;
    const FxParamInfo* params;
    bool dynamics;            // muestra medidor de reduccion de ganancia
};

using FxParams = std::array<float, kFxMaxParams>;

const FxInfo& fxInfo(FxType t);
// Devuelve false si la clave no corresponde a ningun efecto.
bool fxTypeFromKey(const std::string& key, FxType& out);
FxParams fxDefaults(FxType t);
float fxClampParam(FxType t, int index, float v);
// Texto del valor con su unidad ("1,20 kHz", "-12,0 dB", "Apagado").
std::string fxFormatParam(FxType t, int index, float v);
// Duracion aproximada de la cola tras dejar de recibir senal (segundos). 0 si no tiene.
double fxTailSeconds(FxType t, const FxParams& p, double bpm);

// Indices de parametros (para el codigo y las pruebas).
namespace fxp {
// EQ parametrico
enum Eq { EqHpf, EqLsF, EqLsG, EqP1F, EqP1G, EqP1Q, EqP2F, EqP2G, EqP2Q, EqP3F, EqP3G, EqP3Q, EqHsF, EqHsG, EqLpf, EqOut };
// Compresor
enum Comp { CompThr, CompRatio, CompAtk, CompRel, CompKnee, CompMakeup, CompMix };
// De-esser
enum DeEss { DsFreq, DsThr, DsRange, DsMode, DsListen };
// Puerta
enum Gate { GateThr, GateRange, GateAtk, GateHold, GateRel, GateHyst };
// Reverb
enum Rev { RevSize, RevDamp, RevPre, RevWidth, RevLowCut, RevHighCut, RevMix };
// Delay
enum Dly { DlyTime, DlySync, DlyFb, DlyPing, DlyLowCut, DlyHighCut, DlyMix };
// Saturacion
enum Sat { SatDrive, SatType, SatOut, SatMix, SatOs };
// Limitador
enum Lim { LimGain, LimCeil, LimRel };
// Afinacion automatica
enum Tune { TuneKey, TuneScale, TuneSpeed, TuneAmount, TuneMix };
// Limitador true peak (mastering)
enum TpLim { TpGain, TpCeil, TpRel };
}  // namespace fxp

// Duracion en negras de cada opcion de sincronia del delay (0 = libre).
double delaySyncBeats(int choice);

}  // namespace surge
