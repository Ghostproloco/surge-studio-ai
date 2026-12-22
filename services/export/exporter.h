#pragma once
// Exportacion offline. Usa el mismo Renderer que la reproduccion, con un
// grafo inmutable, de modo que puede ejecutarse en un hilo de trabajo sin
// tocar el motor en tiempo real. Tras escribir, vuelve a abrir el archivo
// y verifica duracion, canales, frecuencia y nivel.

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "dsp/analysis/loudness.h"
#include "engine/rendering/render_graph.h"
#include "services/export/mp3_writer.h"
#include "services/export/wav_writer.h"

namespace surge {

struct ExportRequest {
    fs::path path;
    WavWriteOptions wav;
    bool flac = false;             // FLAC sin perdida (solo 16/24 bits) en lugar de WAV
    bool mp3 = false;              // MP3 (con perdida) en lugar de WAV
    Mp3Options mp3opt;
    int64_t start = 0;
    int64_t end = 0;               // exclusivo
    int sampleRate = 0;            // 0 = la del proyecto; con otra, se convierte antes de normalizar y medir
    bool normalize = false;        // normalizar a 'normalizeTargetDb' de pico de muestra
    float normalizeTargetDb = -1.0f;
};

struct ExportVerification {
    bool reopened = false;
    bool durationOk = false;
    bool channelsOk = false;
    bool sampleRateOk = false;
    bool notEmpty = false;
    bool peakOk = false;           // pico releido coherente con el renderizado
    int64_t framesWritten = 0;
    int64_t framesRead = 0;
    double seconds = 0;            // duración de lo escrito, a la frecuencia del archivo
    double peakRenderedDb = -200;
    double peakReadDb = -200;
    std::string detail;
    bool allOk() const { return reopened && durationOk && channelsOk && sampleRateOk && peakOk; }
};

struct ExportResult {
    bool ok = false;
    std::string error;
    fs::path path;
    LevelReport levels;            // medido sobre el audio renderizado (antes de cuantizar)
    ExportVerification verify;
    double renderSeconds = 0;      // tiempo de calculo real
};

struct ExportProgress {
    std::atomic<double> fraction{0.0};
    std::atomic<bool> cancel{false};
};

// Renderiza [start, end) a un bufer estereo (sin escribir).
std::shared_ptr<AudioBuffer> renderOffline(const RenderGraph& graph, int64_t start, int64_t end,
                                           ExportProgress* progress = nullptr);

ExportResult exportMix(const RenderGraph& graph, const ExportRequest& req, ExportProgress* progress = nullptr);

// Verificacion independiente de un archivo ya escrito.
ExportVerification verifyExport(const fs::path& path, const AudioBuffer& rendered, WavFormat fmt);
// MP3: con perdida, asi que se comprueba con tolerancia (duracion +-1 fotograma, pico +-1,5 dB).
ExportVerification verifyMp3(const fs::path& path, const AudioBuffer& rendered);

}  // namespace surge
