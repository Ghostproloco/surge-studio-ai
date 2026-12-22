#ifdef _WIN32
#include <windows.h>
// Antes que las cabeceras de Media Foundation: define aqui sus identificadores y no hace falta enlazar su biblioteca.
#include <initguid.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <objbase.h>
#endif

#include "services/import/convert_media.h"

#include <algorithm>
#include <vector>

#include "services/export/wav_writer.h"

namespace surge::import {

#ifdef _WIN32

namespace {

template <class T>
struct Com {
    T* p = nullptr;
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() {
        if (p) p->Release();
    }
    T* operator->() const { return p; }
};

// Se cargan al usarlas: en las ediciones de Windows sin componentes multimedia no existen, y el programa tiene que
// arrancar igual.
struct Foundation {
    HRESULT(WINAPI* startup)(ULONG, DWORD) = nullptr;
    HRESULT(WINAPI* shutdown)() = nullptr;
    HRESULT(WINAPI* createType)(IMFMediaType**) = nullptr;
    HRESULT(WINAPI* openReader)(LPCWSTR, IMFAttributes*, IMFSourceReader**) = nullptr;

    Foundation() {
        const HMODULE plat = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const HMODULE read = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!plat || !read) return;
        startup = reinterpret_cast<decltype(startup)>(reinterpret_cast<void*>(GetProcAddress(plat, "MFStartup")));
        shutdown = reinterpret_cast<decltype(shutdown)>(reinterpret_cast<void*>(GetProcAddress(plat, "MFShutdown")));
        createType = reinterpret_cast<decltype(createType)>(reinterpret_cast<void*>(GetProcAddress(plat, "MFCreateMediaType")));
        openReader = reinterpret_cast<decltype(openReader)>(reinterpret_cast<void*>(GetProcAddress(read, "MFCreateSourceReaderFromURL")));
    }
    bool ok() const { return startup && shutdown && createType && openReader; }
};

const Foundation& foundation() {
    static const Foundation f;
    return f;
}

struct Session {  // COM y Media Foundation, por hilo
    bool com = false, mf = false;
    Session() {
        com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        mf = SUCCEEDED(foundation().startup(MF_VERSION, MFSTARTUP_LITE));
    }
    ~Session() {
        if (mf) foundation().shutdown();
        if (com) CoUninitialize();
    }
};

constexpr DWORD kAudio = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);

std::string reason(HRESULT hr) {
    switch (static_cast<unsigned long>(hr)) {
        case 0xC00D36B3UL: return "El archivo no tiene sonido";                                     // MF_E_INVALIDSTREAMNUMBER
        case 0xC00D36C4UL:                                                                          // MF_E_UNSUPPORTED_BYTESTREAM_TYPE
        case 0xC00D36B4UL:                                                                          // MF_E_INVALIDMEDIATYPE
        case 0xC00D5212UL: return "Windows no trae lo necesario para abrir este tipo de archivo";   // MF_E_TOPO_CODEC_NOT_FOUND
        case 0x80070005UL: return "Windows no deja leer el archivo";
        case 0x80070020UL: return "Otro programa está usando el archivo";
        case 0x80070002UL: return "No se encuentra el archivo";
        default: break;
    }
    char b[80];
    std::snprintf(b, sizeof b, "Windows no ha podido abrirlo (error %08lX)", static_cast<unsigned long>(hr));
    return b;
}

// Pide coma flotante y, si el decodificador no la da, 16 bits.
HRESULT chooseFormat(IMFSourceReader* reader, bool& isFloat, UINT32& channels, UINT32& rate) {
    HRESULT hr = E_FAIL;
    for (const bool f : {true, false}) {
        Com<IMFMediaType> want;
        if (FAILED(hr = foundation().createType(&want.p))) return hr;
        want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        want->SetGUID(MF_MT_SUBTYPE, f ? MFAudioFormat_Float : MFAudioFormat_PCM);
        if (!f) want->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        if (FAILED(hr = reader->SetCurrentMediaType(kAudio, nullptr, want.p))) continue;
        Com<IMFMediaType> got;
        if (FAILED(hr = reader->GetCurrentMediaType(kAudio, &got.p))) continue;
        channels = rate = 0;
        got->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
        got->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        isFloat = f;
        if (channels > 0 && channels <= 32 && rate >= 4000 && rate <= 768000) return S_OK;
        hr = E_FAIL;
    }
    return hr;
}

}  // namespace

bool systemConverter() { return foundation().ok(); }

bool convertToWav(const fs::path& in, const fs::path& out, std::string& error, std::atomic<double>* progress, const std::atomic<bool>* cancel) {
    if (!systemConverter()) {
        error = "Esta edición de Windows no trae los componentes multimedia";
        return false;
    }
    Session session;
    if (!session.mf) {
        error = "No se han podido abrir los componentes multimedia de Windows";
        return false;
    }
    Com<IMFSourceReader> reader;
    HRESULT hr = foundation().openReader(in.c_str(), nullptr, &reader.p);
    if (SUCCEEDED(hr)) hr = reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    if (SUCCEEDED(hr)) hr = reader->SetStreamSelection(kAudio, TRUE);
    bool isFloat = true;
    UINT32 channels = 0, rate = 0;
    if (SUCCEEDED(hr)) hr = chooseFormat(reader.p, isFloat, channels, rate);
    if (FAILED(hr)) {
        error = reason(hr);
        return false;
    }
    double total = 0;  // en unidades de 100 ns
    PROPVARIANT v;
    PropVariantInit(&v);
    if (SUCCEEDED(reader->GetPresentationAttribute(DWORD(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &v)) && v.vt == VT_UI8) total = double(v.uhVal.QuadPart);

    const int outCh = channels == 1 ? 1 : 2;
    WavStreamWriter w;
    if (!w.open(out, outCh, int(rate), error)) return false;
    std::vector<float> block;
    bool good = true;
    while (good) {
        if (cancel && cancel->load()) {
            error = "Cancelado";
            good = false;
            break;
        }
        DWORD flags = 0;
        LONGLONG at = 0;
        Com<IMFSample> sample;
        hr = reader->ReadSample(kAudio, 0, nullptr, &flags, &at, &sample.p);
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR)) {
            error = FAILED(hr) ? reason(hr) : "El archivo está dañado";
            good = false;
            break;
        }
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            error = "El archivo cambia de formato a la mitad";
            good = false;
            break;
        }
        if (sample.p) {
            Com<IMFMediaBuffer> buf;
            BYTE* data = nullptr;
            DWORD bytes = 0;
            if (FAILED(sample->ConvertToContiguousBuffer(&buf.p)) || FAILED(buf->Lock(&data, nullptr, &bytes))) {
                error = "El archivo está dañado";
                good = false;
                break;
            }
            const size_t frames = bytes / ((isFloat ? 4 : 2) * size_t(channels));
            block.resize(frames * size_t(outCh));
            auto value = [&](size_t i) { return isFloat ? reinterpret_cast<const float*>(data)[i] : float(reinterpret_cast<const int16_t*>(data)[i]) / 32768.0f; };
            for (size_t i = 0; i < frames; ++i) {
                const size_t b = i * size_t(channels);
                if (outCh == 1) {
                    block[i] = value(b);
                } else {
                    // De mas de dos canales (video 5.1): el central y los de atras, 3 dB por debajo en los dos lados. Sin el de graves.
                    float l = value(b), r = value(b + 1);
                    if (channels >= 3) l += 0.7071f * value(b + 2), r += 0.7071f * value(b + 2);
                    for (size_t c = channels >= 6 ? 4 : 3; c < channels; ++c) ((c % 2 == 0) == (channels >= 6) ? l : r) += 0.7071f * value(b + c);
                    block[2 * i] = l;
                    block[2 * i + 1] = r;
                }
            }
            buf->Unlock();
            if (!w.append(block.data(), frames)) {
                error = "No se ha podido escribir el WAV: puede que el disco esté lleno";
                good = false;
            }
        }
        if (progress && total > 0) progress->store(std::clamp(double(at) / total, 0.0, 1.0));
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
    }
    if (good && w.frames() == 0) {
        error = "El archivo no tiene sonido";
        good = false;
    }
    std::string closing;
    if (!w.close(closing) && good) {
        error = closing;
        good = false;
    }
    if (!good) {
        std::error_code ec;
        fs::remove(out, ec);
    }
    return good;
}

#else

bool systemConverter() { return false; }

bool convertToWav(const fs::path&, const fs::path&, std::string& error, std::atomic<double>*, const std::atomic<bool>*) {
    error = "Este sistema no trae un conversor";
    return false;
}

#endif

}  // namespace surge::import
