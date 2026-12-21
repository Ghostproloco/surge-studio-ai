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

}  // namespace surge
