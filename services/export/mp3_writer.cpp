#include "services/export/mp3_writer.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <type_traits>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__EMSCRIPTEN__)
#include <emscripten.h>
#else
#include <dlfcn.h>
#endif

namespace surge {

namespace {

// API minima de LAME 3.100 (include/lame.h). Se declara aqui para no depender de sus cabeceras.
using lame_t = void*;
struct LameApi {
    lame_t (*init)() = nullptr;
    int (*set_in_samplerate)(lame_t, int) = nullptr;
    int (*set_out_samplerate)(lame_t, int) = nullptr;
    int (*set_num_channels)(lame_t, int) = nullptr;
    int (*set_mode)(lame_t, int) = nullptr;
    int (*set_brate)(lame_t, int) = nullptr;
    int (*set_VBR)(lame_t, int) = nullptr;
    int (*set_VBR_quality)(lame_t, float) = nullptr;
    int (*set_quality)(lame_t, int) = nullptr;
    int (*set_bWriteVbrTag)(lame_t, int) = nullptr;
    int (*init_params)(lame_t) = nullptr;
    int (*encode_float)(lame_t, const float*, const float*, int, unsigned char*, int) = nullptr;
    int (*encode_flush)(lame_t, unsigned char*, int) = nullptr;
    size_t (*get_lametag_frame)(lame_t, unsigned char*, size_t) = nullptr;
    int (*close)(lame_t) = nullptr;
    const char* (*version)() = nullptr;
    void (*id3_init)(lame_t) = nullptr;
    void (*id3_v2_only)(lame_t) = nullptr;
    void (*id3_title)(lame_t, const char*) = nullptr;
    void (*id3_comment)(lame_t, const char*) = nullptr;
};

std::mutex g_mu;
bool g_tried = false;
bool g_ok = false;
std::string g_why;
std::string g_dir;
LameApi g_api;

#if defined(__EMSCRIPTEN__)
// En el navegador LAME es otro modulo de WebAssembly, con su propia memoria (build/lame/web). Lo carga la pagina la primera vez que hace falta
// (web/app.html, surgeWeb.mp3) y aqui se le pasa el audio, copiado a un hueco suyo.
int at(const void* p) { return int(reinterpret_cast<intptr_t>(p)); }
int call(const char* name, lame_t l, double v = 0) {
    return EM_ASM_INT({ return globalThis.surgeWeb.lame['_' + UTF8ToString($0)]($1, $2); }, name, at(l), v);
}
int callText(const char* name, lame_t l, const char* text) {
    return EM_ASM_INT({
        const L = globalThis.surgeWeb.lame;
        const p = L.sitio($3 + 1);
        if (!p) return -1;
        L.HEAPU8.set(HEAPU8.subarray($2, $2 + $3 + 1), p);
        return L['_' + UTF8ToString($0)]($1, p);
    }, name, at(l), text, int(std::strlen(text)));
}
// Lo que devuelve bytes: los deja en 'out'. Sin sitio en su memoria, -2, que es como lo dice LAME.
int callBytes(const char* name, lame_t l, unsigned char* out, int cap) {
    return EM_ASM_INT({
        const L = globalThis.surgeWeb.lame;
        const p = L.sitio($3);
        if (!p) return -2;
        const n = L['_' + UTF8ToString($0)]($1, p, $3);
        if (n > 0) HEAPU8.set(L.HEAPU8.subarray(p, p + Math.min(n, $3)), $2);
        return n;
    }, name, at(l), out, cap);
}
int encode(lame_t l, const float* a, const float* b, int n, unsigned char* out, int cap) {
    return EM_ASM_INT({
        const L = globalThis.surgeWeb.lame;
        const p = L.sitio($3 * 8 + $5);
        if (!p) return -2;
        L.HEAPF32.set(HEAPF32.subarray($1 >> 2, ($1 >> 2) + $3), p >> 2);
        L.HEAPF32.set(HEAPF32.subarray($2 >> 2, ($2 >> 2) + $3), (p >> 2) + $3);
        const n = L._lame_encode_buffer_ieee_float($0, p, p + $3 * 4, $3, p + $3 * 8, $5);
        if (n > 0) HEAPU8.set(L.HEAPU8.subarray(p + $3 * 8, p + $3 * 8 + n), $4);
        return n;
    }, at(l), a, b, n, out, cap);
}
const char* versionText() {
    static char text[32] = {};
    EM_ASM({
        const L = globalThis.surgeWeb.lame;
        const p = L._get_lame_version();
        for (let i = 0; i < 31 && L.HEAPU8[p + i]; ++i) HEAPU8[$0 + i] = L.HEAPU8[p + i];
    }, text);
    return text;
}
void bindJs() {
    g_api.init = [] { return reinterpret_cast<lame_t>(intptr_t(EM_ASM_INT({ return globalThis.surgeWeb.lame._lame_init(); }))); };
    g_api.set_in_samplerate = [](lame_t l, int v) { return call("lame_set_in_samplerate", l, v); };
    g_api.set_out_samplerate = [](lame_t l, int v) { return call("lame_set_out_samplerate", l, v); };
    g_api.set_num_channels = [](lame_t l, int v) { return call("lame_set_num_channels", l, v); };
    g_api.set_mode = [](lame_t l, int v) { return call("lame_set_mode", l, v); };
    g_api.set_brate = [](lame_t l, int v) { return call("lame_set_brate", l, v); };
    g_api.set_VBR = [](lame_t l, int v) { return call("lame_set_VBR", l, v); };
    g_api.set_VBR_quality = [](lame_t l, float v) { return call("lame_set_VBR_quality", l, double(v)); };
    g_api.set_quality = [](lame_t l, int v) { return call("lame_set_quality", l, v); };
    g_api.set_bWriteVbrTag = [](lame_t l, int v) { return call("lame_set_bWriteVbrTag", l, v); };
    g_api.init_params = [](lame_t l) { return call("lame_init_params", l); };
    g_api.encode_float = encode;
    g_api.encode_flush = [](lame_t l, unsigned char* out, int cap) { return callBytes("lame_encode_flush", l, out, cap); };
    g_api.get_lametag_frame = [](lame_t l, unsigned char* out, size_t cap) { return size_t(callBytes("lame_get_lametag_frame", l, out, int(cap))); };
    g_api.close = [](lame_t l) { return call("lame_close", l); };
    g_api.version = versionText;
    g_api.id3_init = [](lame_t l) { call("id3tag_init", l); };
    g_api.id3_v2_only = [](lame_t l) { call("id3tag_v2_only", l); };
    g_api.id3_title = [](lame_t l, const char* t) { callText("id3tag_set_title", l, t); };
    g_api.id3_comment = [](lame_t l, const char* t) { callText("id3tag_set_comment", l, t); };
}
#else
void* openLib(const std::string& path) {
#if defined(_WIN32)
    return (void*)LoadLibraryW(pathFromUtf8(path).wstring().c_str());
#else
    return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
}
void* sym(void* h, const char* name) {
#if defined(_WIN32)
    return (void*)GetProcAddress((HMODULE)h, name);
#else
    return dlsym(h, name);
#endif
}
#endif

bool load() {
    if (g_tried) return g_ok;
#if defined(__EMSCRIPTEN__)
    // 0: se está bajando (se pide la primera vez que se pregunta); 1: listo; -1: no ha llegado.
    const int how = EM_ASM_INT({ const w = globalThis.surgeWeb; return w && w.mp3 ? w.mp3() : -1; });
    g_why = how == 0 ? "Preparando el MP3. Prueba otra vez en un momento." : "No se ha podido preparar el MP3: mira la conexión y prueba otra vez, o saca la canción en WAV.";
    if (how != 1) return false;
    g_tried = g_ok = true;
    bindJs();
#else
    g_tried = true;
#if defined(_WIN32)
    const char* libName = "libmp3lame-0.dll";
#else
    const char* libName = "libmp3lame.so.0";
#endif
    std::vector<std::string> tries;
    if (const char* env = std::getenv("SURGE_LAME_PATH")) tries.push_back(env);
    if (!g_dir.empty()) tries.push_back(pathToUtf8(pathFromUtf8(g_dir) / libName));
    tries.push_back(libName);
    void* h = nullptr;
    for (const std::string& t : tries)
        if ((h = openLib(t))) break;
    if (!h) {
        g_why = std::string("No se encuentra el codificador MP3 (") + libName + "). En Windows va junto a SurgeStudio.exe; "
#if defined(_WIN32)
                "vuelve a descomprimir el programa.";
#else
                "en Linux instala el paquete libmp3lame0.";
#endif
        return false;
    }
    bool ok = true;
    auto get = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(sym(h, name));
        if (!fn) ok = false;
    };
    get(g_api.init, "lame_init");
    get(g_api.set_in_samplerate, "lame_set_in_samplerate");
    get(g_api.set_out_samplerate, "lame_set_out_samplerate");
    get(g_api.set_num_channels, "lame_set_num_channels");
    get(g_api.set_mode, "lame_set_mode");
    get(g_api.set_brate, "lame_set_brate");
    get(g_api.set_VBR, "lame_set_VBR");
    get(g_api.set_VBR_quality, "lame_set_VBR_quality");
    get(g_api.set_quality, "lame_set_quality");
    get(g_api.set_bWriteVbrTag, "lame_set_bWriteVbrTag");
    get(g_api.init_params, "lame_init_params");
    get(g_api.encode_float, "lame_encode_buffer_ieee_float");
    get(g_api.encode_flush, "lame_encode_flush");
    get(g_api.get_lametag_frame, "lame_get_lametag_frame");
    get(g_api.close, "lame_close");
    get(g_api.version, "get_lame_version");
    get(g_api.id3_init, "id3tag_init");
    get(g_api.id3_v2_only, "id3tag_v2_only");
    get(g_api.id3_title, "id3tag_set_title");
    get(g_api.id3_comment, "id3tag_set_comment");
    if (!ok) {
        g_why = "La biblioteca MP3 encontrada no es compatible (faltan funciones de LAME 3.100).";
        return false;
    }
    g_ok = true;
#endif
    return g_ok;
}

}  // namespace

void mp3SetSearchDir(const std::string& dirUtf8) {
    std::lock_guard<std::mutex> lock(g_mu);
    if (!g_tried) g_dir = dirUtf8;
}

bool mp3Available(std::string* why) {
    std::lock_guard<std::mutex> lock(g_mu);
    const bool ok = load();
    if (why) *why = ok ? std::string() : g_why;
    return ok;
}

std::string mp3EncoderVersion() {
    std::lock_guard<std::mutex> lock(g_mu);
    if (!load() || !g_api.version) return {};
    return std::string("LAME ") + g_api.version();
}

// id3tag_set_title escribe ISO-8859-1: se convierte (los caracteres fuera de Latin-1 pasan a '?').
std::string utf8ToLatin1(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        uint32_t cp = c;
        int n = 1;
        if (c >= 0xF0) { n = 4; cp = c & 0x07; }
        else if (c >= 0xE0) { n = 3; cp = c & 0x0F; }
        else if (c >= 0xC0) { n = 2; cp = c & 0x1F; }
        for (int k = 1; k < n && i + size_t(k) < s.size(); ++k) cp = (cp << 6) | ((unsigned char)s[i + size_t(k)] & 0x3F);
        out.push_back(cp < 0x100 ? char(cp) : '?');
        i += size_t(n);
    }
    return out;
}

int mp3OutputRate(int r) {
    if (r == 32000 || r == 44100 || r == 48000) return r;
    return r % 11025 == 0 ? 44100 : 48000;  // familia de 44,1 kHz (22050, 88200...) a 44,1; el resto a 48
}

namespace {

class Mp3Sink : public AudioSink {
public:
    ~Mp3Sink() override {
        if (lame_) g_api.close(lame_);
    }

    bool open(const fs::path& path, const AudioShape& shape, const Mp3Options& opt, std::string& error) {
        const LameApi& L = g_api;
        if (shape.frames <= 0 || shape.channels <= 0) {
            error = "No hay audio que codificar";
            return false;
        }
        if (lame_ = L.init(); !lame_) {
            error = "No se pudo iniciar el codificador MP3";
            return false;
        }
        channels_ = shape.channels >= 2 ? 2 : 1;
        L.set_in_samplerate(lame_, shape.sampleRate);
        L.set_out_samplerate(lame_, mp3OutputRate(shape.sampleRate));
        L.set_num_channels(lame_, channels_);
        L.set_mode(lame_, channels_ == 2 ? 1 /* JOINT_STEREO */ : 3 /* MONO */);
        L.set_quality(lame_, 2);  // alta calidad
        L.set_bWriteVbrTag(lame_, 1);  // cabecera Xing/LAME: duracion exacta y reproduccion sin huecos
        if (opt.vbr) {
            L.set_VBR(lame_, 4 /* vbr_mtrh */);
            L.set_VBR_quality(lame_, float(std::max(0, std::min(9, opt.vbrQuality))));
        } else {
            L.set_VBR(lame_, 0 /* vbr_off */);
            L.set_brate(lame_, opt.bitrateKbps);
        }
        L.id3_init(lame_);
        L.id3_v2_only(lame_);
        if (!opt.title.empty()) L.id3_title(lame_, utf8ToLatin1(opt.title).c_str());
        L.id3_comment(lame_, "SURGE STUDIO AI");
        if (L.init_params(lame_) < 0) {
            error = "Parámetros de MP3 no válidos";
            return false;
        }
        return file_.open(path, 0, error);
    }

    bool write(const float* const* ch, int64_t frames, std::string& error) override {
        for (int64_t pos = 0; pos < frames; pos += kChunk) {
            const int n = int(std::min<int64_t>(kChunk, frames - pos));
            for (int c = 0; c < channels_; ++c)
                for (int i = 0; i < n; ++i) in_[c][size_t(i)] = std::clamp(ch[c][pos + i], -1.0f, 1.0f);  // LAME espera [-1, 1]
            const int w = g_api.encode_float(lame_, in_[0].data(), in_[channels_ - 1].data(), n, out_.data(), int(out_.size()));
            if (w < 0) {
                error = "Error del codificador MP3 (" + std::to_string(w) + ")";
                return false;
            }
            put(w);
        }
        if (file_.out()) return true;
        error = "No se ha podido escribir el audio: el disco está lleno o no deja escribir";
        return false;
    }

    bool finish(std::string& error) override {
        const int w = g_api.encode_flush(lame_, out_.data(), int(out_.size()));
        if (w < 0) {
            error = "Error al terminar el MP3";
            return false;
        }
        put(w);
        // Cabecera LAME: sustituye al primer fotograma (reservado), justo despues de la etiqueta ID3v2.
        std::vector<unsigned char> tag(4096);
        const size_t tagLen = g_api.get_lametag_frame(lame_, tag.data(), tag.size());
        if (tagLen > 0 && tagLen <= tag.size()) {  // sin sitio en la web: -2, que aquí es enorme
            std::fstream& f = file_.out();
            f.flush();
            f.seekg(0);
            unsigned char hdr[10] = {};
            f.read(reinterpret_cast<char*>(hdr), 10);
            std::streamoff off = 0;
            if (f && std::memcmp(hdr, "ID3", 3) == 0) {
                off = 10 + ((std::streamoff(hdr[6] & 0x7f) << 21) | (std::streamoff(hdr[7] & 0x7f) << 14) |
                            (std::streamoff(hdr[8] & 0x7f) << 7) | std::streamoff(hdr[9] & 0x7f));
                if (hdr[5] & 0x10) off += 10;  // pie de pagina
            }
            f.clear();
            f.seekp(off);
            f.write(reinterpret_cast<const char*>(tag.data()), std::streamsize(tagLen));
        }
        return file_.commit(error);
    }

private:
    static constexpr int kChunk = 8192;
    void put(int bytes) { file_.out().write(reinterpret_cast<const char*>(out_.data()), bytes); }

    lame_t lame_ = nullptr;
    int channels_ = 2;
    PartFile file_;
    std::vector<float> in_[2] = {std::vector<float>(kChunk), std::vector<float>(kChunk)};
    std::vector<unsigned char> out_ = std::vector<unsigned char>(size_t(1.25 * kChunk + 7200));
};

}  // namespace

std::unique_ptr<AudioSink> openMp3(const fs::path& path, const AudioShape& shape, const Mp3Options& opt, std::string& error) {
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (!load()) {
            error = g_why;
            return nullptr;
        }
    }
    auto s = std::make_unique<Mp3Sink>();
    if (!s->open(path, shape, opt, error)) return nullptr;
    return s;
}

bool writeMp3(const fs::path& path, const AudioBuffer& buf, const Mp3Options& opt, std::string& error) {
    return writeAll(openMp3(path, {buf.numChannels(), buf.sampleRate, buf.frames}, opt, error), buf, error);
}

}  // namespace surge
