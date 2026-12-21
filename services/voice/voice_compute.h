#pragma once
// Voice Lab 1.1: donde se calcula (CPU o GPU NVIDIA) y con que precision.
//
// - El dispositivo lo elige la persona: Automatico (GPU si PyTorch la ve, si no CPU), CPU o GPU. Si pide la
//   GPU y no hay, el trabajador da un error claro (no cambia a CPU en silencio).
// - Precision del entrenamiento: auto (bf16/fp16 en GPU, fp32 en CPU), fp32, fp16 (solo GPU) o bf16.
// - Reserva de VRAM: porcentaje maximo de la GPU que puede usar el motor (deja sitio a la interfaz y al resto).
// - Motor "cpu" o "cuda": en Windows el PyTorch de PyPI es solo CPU; el de GPU se instala desde el indice
//   oficial de PyTorch con ai_worker/requirements-cuda.txt. En Linux el de PyPI ya trae CUDA.

#include <string>

#include "json.hpp"
#include "services/voice/voice_engine.h"

namespace surge::voice {

struct ComputePrefs {
    std::string device = "auto";     // auto | cpu | cuda
    std::string precision = "auto";  // auto | fp32 | fp16 | bf16
    int vramPercent = 90;            // 10..100 (100 = sin limite)
};

// Valores validos o el predeterminado.
std::string normalizeDevice(const std::string& d);
std::string normalizePrecision(const std::string& p);
int normalizeVramPercent(int pct);

// Anade device, vram_fraction y (si 'training') precision a una peticion del trabajador.
void applyCompute(nlohmann::json& req, const ComputePrefs& c, bool training);

// Tamano de lote orientativo para entrenar segun la VRAM libre/total en MB (0 = CPU -> 4).
// Debe coincidir con recommend_batch de voice_worker.py (hay prueba).
int recommendedBatch(int vramMb);

// Resultado del comando "hw" del trabajador.
struct HwInfo {
    bool ok = false;
    std::string error;
    std::string python, os;
    int cpuThreads = 0;
    bool gpu = false;            // PyTorch puede usar una GPU NVIDIA
    std::string buildCuda;       // version de CUDA del PyTorch instalado ("" = PyTorch solo CPU)
    std::string name, capability, driver;
    int vramTotalMb = 0, vramFreeMb = 0, recommendedBatch = 4;
    bool bf16 = false;
    bool supported = true;       // false: la GPU es mas antigua que lo que admite el PyTorch instalado
    std::string unsupportedReason;
};
bool parseHwResult(const nlohmann::json& result, HwInfo& out);
// Texto de una linea para la interfaz ("GPU NVIDIA RTX 4060 (8 GB, 7,1 GB libres)" o "CPU (PyTorch sin CUDA)").
std::string describeHw(const HwInfo& h);

enum class Flavor { Cpu, Cuda };
const char* flavorKey(Flavor f);  // "cpu" | "cuda"
Flavor flavorFromKey(const std::string& k);
// Archivo de paquetes para cada tipo de motor.
fs::path requirementsFor(const Paths& p, Flavor f);
// true si este sistema puede instalar el motor de GPU (en Windows hace falta requirements-cuda.txt).
bool cudaFlavorAvailable(const Paths& p);

}  // namespace surge::voice
