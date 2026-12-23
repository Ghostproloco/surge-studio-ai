#pragma once
// Deteccion de tarjetas graficas sin Python (para la pantalla de inicio y el diagnostico).
// Windows: DXGI (nombre, fabricante y VRAM dedicada que declara el driver).
// Linux: /sys/class/drm y /proc/driver/nvidia. Web: ninguna (no se inventa).
// Que PyTorch pueda usar la GPU lo dice el motor de Voice Lab (comando "hw"), no esto.

#include <cstdint>
#include <string>
#include <vector>

namespace surge {

struct GpuAdapter {
    std::string name;
    uint32_t vendorId = 0;
    uint64_t dedicatedVramBytes = 0;  // 0 = desconocida
    bool software = false;            // adaptador por software (p. ej. Microsoft Basic Render)
};

std::vector<GpuAdapter> listGpuAdapters();
const char* gpuVendorName(uint32_t vendorId);  // "NVIDIA", "AMD", "Intel", "Apple" o "Otro"
bool isNvidia(const GpuAdapter& a);
// Por su nombre, es de antes de la GTX 16 y la RTX 20: el PyTorch de los motores (CUDA 13.2) no la admite. Se dice antes de bajar gigas; quien manda de verdad
// es el trabajador, que se lo pregunta a la tarjeta. De un nombre que no se conoce no se dice nada.
bool tooOldForCuda(const std::string& name);

}  // namespace surge
