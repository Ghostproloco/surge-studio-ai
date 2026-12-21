// Alojamiento de plugins VST3. Ver vst3_host.h.
#include "services/plugins/vst3_host.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>

#include "json.hpp"

#include "services/util/paths.h"

#ifndef __EMSCRIPTEN__
#define SURGE_VST3_NATIVE 1
#endif

#if SURGE_VST3_NATIVE
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivsthostapplication.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/vstspeaker.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <sys/utsname.h>
#endif
#endif

namespace surge::vst3 {

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

}  // namespace

std::vector<std::string> defaultFolders() {
    std::vector<std::string> out;
#ifdef _WIN32
    auto env = [](const wchar_t* name) -> std::string {
        const wchar_t* v = _wgetenv(name);
        return v ? pathToUtf8(fs::path(v)) : std::string();
    };
    std::string common = env(L"CommonProgramFiles");
    if (!common.empty()) out.push_back(pathToUtf8(pathFromUtf8(common) / "VST3"));
    std::string local = env(L"LOCALAPPDATA");
    if (!local.empty()) out.push_back(pathToUtf8(pathFromUtf8(local) / "Programs" / "Common" / "VST3"));
#elif defined(__APPLE__)
    if (const char* h = std::getenv("HOME")) out.push_back(std::string(h) + "/Library/Audio/Plug-Ins/VST3");
    out.push_back("/Library/Audio/Plug-Ins/VST3");
#else
    if (const char* h = std::getenv("HOME")) out.push_back(std::string(h) + "/.vst3");
    out.push_back("/usr/lib/vst3");
    out.push_back("/usr/local/lib/vst3");
#endif
    return out;
}

std::vector<BundleInfo> scan(const std::vector<std::string>& folders) {
    std::vector<BundleInfo> out;
#if SURGE_VST3_NATIVE
    for (const std::string& f : folders) {
        std::error_code ec;
        const fs::path root = pathFromUtf8(f);
        if (!fs::is_directory(root, ec)) continue;
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            if (it.depth() > 4) {
                it.disable_recursion_pending();
                continue;
            }
            const fs::path& p = it->path();
            if (lower(pathToUtf8(p.extension())) != ".vst3") continue;
            std::error_code e2;
            if (it->is_directory(e2)) it.disable_recursion_pending();  // paquete: no entrar
            out.push_back({pathToUtf8(p), pathToUtf8(p.stem())});
            if (out.size() >= 2000) return out;
        }
    }
    std::sort(out.begin(), out.end(), [](const BundleInfo& a, const BundleInfo& b) {
        return lower(a.name) < lower(b.name);
    });
    out.erase(std::unique(out.begin(), out.end(), [](const BundleInfo& a, const BundleInfo& b) { return a.path == b.path; }),
              out.end());
#endif
    return out;
}

namespace {
// moduleinfo.json es JSON5: el SDK escribe comas finales ("a": 1, }). Se quitan fuera de las cadenas.
std::string stripTrailingCommas(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    bool str = false, esc = false;
    for (size_t i = 0; i < in.size(); ++i) {
        const char c = in[i];
        if (str) {
            out += c;
            if (esc) esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"') str = false;
            continue;
        }
        if (c == '"') str = true;
        if (c == ',') {
            size_t j = i + 1;
            while (j < in.size() && std::isspace(static_cast<unsigned char>(in[j]))) ++j;
            if (j < in.size() && (in[j] == '}' || in[j] == ']')) continue;
        }
        out += c;
    }
    return out;
}
}  // namespace

std::vector<ClassInfo> readModuleInfo(const std::string& bundlePath) {
    std::vector<ClassInfo> out;
    const fs::path file = pathFromUtf8(bundlePath) / "Contents" / "Resources" / "moduleinfo.json";
    std::string text, err;
    std::error_code ec;
    if (!fs::is_regular_file(file, ec) || fs::file_size(file, ec) > (4u << 20)) return out;
    if (!readFileToString(file, text, err)) return out;
    nlohmann::json j = nlohmann::json::parse(stripTrailingCommas(text), nullptr, false, true);
    if (j.is_discarded() || !j.is_object() || !j.contains("Classes") || !j["Classes"].is_array()) return out;
    auto str = [](const nlohmann::json& o, const char* k) {
        return (o.contains(k) && o[k].is_string()) ? o[k].get<std::string>() : std::string();
    };
    for (const auto& c : j["Classes"]) {
        if (!c.is_object() || str(c, "Category") != "Audio Module Class") continue;
        ClassInfo ci;
        ci.uid = str(c, "CID");
        ci.name = str(c, "Name");
        ci.vendor = str(c, "Vendor");
        ci.version = str(c, "Version");
        if (c.contains("Sub Categories") && c["Sub Categories"].is_array()) {
            for (const auto& s : c["Sub Categories"]) {
                if (!s.is_string()) continue;
                if (!ci.subCategories.empty()) ci.subCategories += "|";
                ci.subCategories += s.get<std::string>();
            }
        }
        ci.instrument = lower(ci.subCategories).find("instrument") != std::string::npos;
        out.push_back(std::move(ci));
    }
    return out;
}

bool splitState(const std::string& blob, std::string& component, std::string& controller,
                std::vector<std::pair<uint32_t, double>>* params) {
    auto rd32 = [&](size_t at, uint32_t& v) {
        if (at > blob.size() || blob.size() - at < 4) return false;
        v = uint32_t(uint8_t(blob[at])) | uint32_t(uint8_t(blob[at + 1])) << 8 | uint32_t(uint8_t(blob[at + 2])) << 16 |
            uint32_t(uint8_t(blob[at + 3])) << 24;
        return true;
    };
    if (blob.size() < 16 || blob.compare(0, 4, "SV3S") != 0) return false;
    uint32_t ver = 0, a = 0, b = 0, n = 0;
    if (!rd32(4, ver) || ver != 2 || !rd32(8, a) || size_t(a) > blob.size() - 12) return false;
    const size_t bAt = 12 + size_t(a);
    if (!rd32(bAt, b) || size_t(b) > blob.size() - bAt - 4) return false;
    const size_t nAt = bAt + 4 + size_t(b);
    if (!rd32(nAt, n) || (blob.size() - nAt - 4) != size_t(n) * 12) return false;
    component = blob.substr(12, a);
    controller = blob.substr(bAt + 4, b);
    if (params) {
        params->clear();
        for (uint32_t i = 0; i < n; ++i) {
            const size_t at = nAt + 4 + size_t(i) * 12;
            uint32_t id = 0;
            rd32(at, id);
            uint64_t bits = 0;
            for (int k = 0; k < 8; ++k) bits |= uint64_t(uint8_t(blob[at + 4 + size_t(k)])) << (8 * k);
            double v;
            std::memcpy(&v, &bits, 8);
            if (!(v >= 0.0 && v <= 1.0)) return false;
            params->push_back({id, v});
        }
    }
    return true;
}

#if !SURGE_VST3_NATIVE

bool available() { return false; }

struct Plugin::Impl {
    ClassInfo info;
    std::string path;
    std::vector<ParamInfo> params;
};
Plugin::Plugin(std::unique_ptr<Impl> impl) : d_(std::move(impl)) {}
Plugin::~Plugin() = default;
std::unique_ptr<Plugin> Plugin::load(const std::string&, const std::string&, int, int, std::string& err) {
    err = "Los plugins VST3 solo funcionan en la aplicacion de escritorio.";
    return nullptr;
}
const ClassInfo& Plugin::info() const { return d_->info; }
const std::string& Plugin::path() const { return d_->path; }
int Plugin::inputChannels() const { return 0; }
int Plugin::outputChannels() const { return 0; }
const std::vector<ParamInfo>& Plugin::params() const { return d_->params; }
double Plugin::paramValue(uint32_t) const { return 0; }
std::string Plugin::paramText(uint32_t, double) const { return {}; }
void Plugin::setParam(uint32_t, double) {}
bool Plugin::getState(std::string&) const { return false; }
bool Plugin::setState(const std::string&) { return false; }
int Plugin::latency() const { return 0; }
int64_t Plugin::tailSamples() const { return 0; }
bool Plugin::takeRestartRequest() { return false; }
void Plugin::process(float*, float*, int, double) {}
void Plugin::reset() {}

#else  // SURGE_VST3_NATIVE

bool available() { return true; }

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

// ---------------------------------------------------------------------------
// Utilidades
// ---------------------------------------------------------------------------

std::string utf16ToUtf8(const char16_t* s, size_t max) {
    std::string out;
    for (size_t i = 0; i < max && s[i]; ++i) {
        uint32_t c = s[i];
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < max && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
            c = 0x10000 + ((c - 0xD800) << 10) + (uint32_t(s[i + 1]) - 0xDC00);
            ++i;
        }
        if (c < 0x80) {
            out += char(c);
        } else if (c < 0x800) {
            out += char(0xC0 | (c >> 6));
            out += char(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += char(0xE0 | (c >> 12));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        } else {
            out += char(0xF0 | (c >> 18));
            out += char(0x80 | ((c >> 12) & 0x3F));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        }
    }
    return out;
}

void asciiToUtf16(const char* s, char16_t* out, size_t max) {
    size_t i = 0;
    for (; s[i] && i + 1 < max; ++i) out[i] = char16_t(static_cast<unsigned char>(s[i]));
    out[i] = 0;
}

std::string hexOf(const uint8_t* b, const int* order) {
    static const char* hx = "0123456789ABCDEF";
    std::string s;
    for (int i = 0; i < 16; ++i) {
        const uint8_t v = b[order[i]];
        s += hx[v >> 4];
        s += hx[v & 15];
    }
    return s;
}
// Bytes del TUID tal cual.
std::string tuidHex(const TUID t) {
    static const int plain[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    return hexOf(reinterpret_cast<const uint8_t*>(t), plain);
}
// Forma de texto de los identificadores compatibles con COM (Windows, moduleinfo.json).
std::string tuidHexCom(const TUID t) {
    static const int com[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
    return hexOf(reinterpret_cast<const uint8_t*>(t), com);
}
std::string upper(std::string s) {
    for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// FUnknown con cuenta de referencias para objetos del anfitrion que se entregan al plugin.
template <class... I>
class HostObject : public I... {
public:
    virtual ~HostObject() = default;
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        *obj = nullptr;
        if (FUnknownPrivate::iidEqual(iid, FUnknown::iid)) {
            *obj = static_cast<FUnknown*>(static_cast<First*>(this));
        } else {
            (tryCast<I>(iid, obj) || ...);
        }
        if (!*obj) return kNoInterface;
        addRef();
        return kResultOk;
    }
    uint32 PLUGIN_API addRef() override { return ++refs_; }
    uint32 PLUGIN_API release() override {
        const uint32 r = --refs_;
        if (r == 0) delete this;
        return r;
    }

private:
    using First = std::tuple_element_t<0, std::tuple<I...>>;
    template <class X>
    bool tryCast(const TUID iid, void** obj) {
        if (!FUnknownPrivate::iidEqual(iid, X::iid)) return false;
        *obj = static_cast<X*>(this);
        return true;
    }
    std::atomic<uint32> refs_{1};
};

// Flujo en memoria (estado de los plugins).
class MemoryStream final : public HostObject<IBStream> {
public:
    MemoryStream() = default;
    explicit MemoryStream(std::string d) : data_(std::move(d)) {}
    tresult PLUGIN_API read(void* buffer, int32 n, int32* got) override {
        if (n < 0 || !buffer) return kInvalidArgument;
        const int64 avail = int64(data_.size()) - pos_;
        const int32 k = int32(std::max<int64>(0, std::min<int64>(n, avail)));
        if (k > 0) std::memcpy(buffer, data_.data() + pos_, size_t(k));
        pos_ += k;
        if (got) *got = k;
        return kResultOk;
    }
    tresult PLUGIN_API write(void* buffer, int32 n, int32* put) override {
        if (n < 0 || (!buffer && n > 0)) return kInvalidArgument;
        if (int64(data_.size()) + n > (int64(256) << 20)) return kOutOfMemory;  // 256 MB por plugin
        if (pos_ > int64(data_.size())) data_.resize(size_t(pos_), '\0');
        const size_t end = size_t(pos_) + size_t(n);
        if (end > data_.size()) data_.resize(end);
        if (n > 0) std::memcpy(&data_[size_t(pos_)], buffer, size_t(n));
        pos_ += n;
        if (put) *put = n;
        return kResultOk;
    }
    tresult PLUGIN_API seek(int64 p, int32 mode, int64* result) override {
        int64 np = mode == kIBSeekSet ? p : mode == kIBSeekCur ? pos_ + p : int64(data_.size()) + p;
        if (np < 0) return kInvalidArgument;
        pos_ = np;
        if (result) *result = pos_;
        return kResultOk;
    }
    tresult PLUGIN_API tell(int64* p) override {
        if (!p) return kInvalidArgument;
        *p = pos_;
        return kResultOk;
    }
    const std::string& data() const { return data_; }

private:
    std::string data_;
    int64 pos_ = 0;
};

// Lista de atributos y mensajes (comunicacion entre procesador y controlador).
class AttributeList final : public HostObject<IAttributeList> {
public:
    tresult PLUGIN_API setInt(AttrID id, int64 v) override {
        if (!id) return kInvalidArgument;
        ints_[id] = v;
        return kResultOk;
    }
    tresult PLUGIN_API getInt(AttrID id, int64& v) override {
        auto it = id ? ints_.find(id) : ints_.end();
        if (it == ints_.end()) return kResultFalse;
        v = it->second;
        return kResultOk;
    }
    tresult PLUGIN_API setFloat(AttrID id, double v) override {
        if (!id) return kInvalidArgument;
        floats_[id] = v;
        return kResultOk;
    }
    tresult PLUGIN_API getFloat(AttrID id, double& v) override {
        auto it = id ? floats_.find(id) : floats_.end();
        if (it == floats_.end()) return kResultFalse;
        v = it->second;
        return kResultOk;
    }
    tresult PLUGIN_API setString(AttrID id, const TChar* s) override {
        if (!id || !s) return kInvalidArgument;
        strings_[id] = std::u16string(reinterpret_cast<const char16_t*>(s));
        return kResultOk;
    }
    tresult PLUGIN_API getString(AttrID id, TChar* s, uint32 sizeInBytes) override {
        auto it = id ? strings_.find(id) : strings_.end();
        if (it == strings_.end() || !s || sizeInBytes < sizeof(TChar)) return kResultFalse;
        const size_t maxChars = sizeInBytes / sizeof(TChar) - 1;
        const size_t n = std::min(maxChars, it->second.size());
        std::memcpy(s, it->second.data(), n * sizeof(TChar));
        s[n] = 0;
        return kResultOk;
    }
    tresult PLUGIN_API setBinary(AttrID id, const void* data, uint32 size) override {
        if (!id || (!data && size)) return kInvalidArgument;
        binaries_[id] = std::string(static_cast<const char*>(data), size);
        return kResultOk;
    }
    tresult PLUGIN_API getBinary(AttrID id, const void*& data, uint32& size) override {
        auto it = id ? binaries_.find(id) : binaries_.end();
        if (it == binaries_.end()) return kResultFalse;
        data = it->second.data();
        size = uint32(it->second.size());
        return kResultOk;
    }

private:
    std::map<std::string, int64> ints_;
    std::map<std::string, double> floats_;
    std::map<std::string, std::u16string> strings_;
    std::map<std::string, std::string> binaries_;
};

class Message final : public HostObject<IMessage> {
public:
    Message() : attrs_(new AttributeList) {}
    ~Message() override { attrs_->release(); }
    FIDString PLUGIN_API getMessageID() override { return id_.c_str(); }
    void PLUGIN_API setMessageID(FIDString id) override { id_ = id ? id : ""; }
    IAttributeList* PLUGIN_API getAttributes() override { return attrs_; }

private:
    std::string id_;
    AttributeList* attrs_;
};

class HostApplication final : public HostObject<IHostApplication> {
public:
    tresult PLUGIN_API getName(String128 name) override {
        asciiToUtf16("SURGE STUDIO AI", reinterpret_cast<char16_t*>(name), 128);
        return kResultOk;
    }
    tresult PLUGIN_API createInstance(TUID cid, TUID iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        *obj = nullptr;
        if (FUnknownPrivate::iidEqual(cid, IMessage::iid) && FUnknownPrivate::iidEqual(iid, IMessage::iid)) {
            *obj = static_cast<IMessage*>(new Message);
            return kResultOk;
        }
        if (FUnknownPrivate::iidEqual(cid, IAttributeList::iid) && FUnknownPrivate::iidEqual(iid, IAttributeList::iid)) {
            *obj = static_cast<IAttributeList*>(new AttributeList);
            return kResultOk;
        }
        return kResultFalse;
    }
};

// Cola de valores de un parametro dentro de un bloque (memoria fija: hilo de audio).
class ParamQueue final : public IParamValueQueue {
public:
    static constexpr int kMaxPoints = 32;
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (FUnknownPrivate::iidEqual(iid, IParamValueQueue::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) {
            *obj = this;
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
    ParamID PLUGIN_API getParameterId() override { return id; }
    int32 PLUGIN_API getPointCount() override { return count; }
    tresult PLUGIN_API getPoint(int32 i, int32& off, ParamValue& v) override {
        if (i < 0 || i >= count) return kResultFalse;
        off = offs[i];
        v = vals[i];
        return kResultOk;
    }
    tresult PLUGIN_API addPoint(int32 off, ParamValue v, int32& index) override {
        int32 i = 0;
        while (i < count && offs[i] <= off) ++i;
        if (i > 0 && offs[i - 1] == off) {  // mismo instante: se sustituye
            vals[i - 1] = v;
            index = i - 1;
            return kResultOk;
        }
        if (count >= kMaxPoints) {  // llena: el ultimo valor gana
            vals[count - 1] = v;
            index = count - 1;
            return kResultOk;
        }
        for (int32 k = count; k > i; --k) {
            offs[k] = offs[k - 1];
            vals[k] = vals[k - 1];
        }
        offs[i] = off;
        vals[i] = v;
        ++count;
        index = i;
        return kResultOk;
    }
    ParamID id = 0;
    int32 count = 0;
    int32 offs[kMaxPoints] = {};
    ParamValue vals[kMaxPoints] = {};
};

class ParamChanges final : public IParameterChanges {
public:
    static constexpr int kMaxQueues = 256;
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (FUnknownPrivate::iidEqual(iid, IParameterChanges::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) {
            *obj = this;
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
    int32 PLUGIN_API getParameterCount() override { return used_; }
    IParamValueQueue* PLUGIN_API getParameterData(int32 i) override {
        return (i >= 0 && i < used_) ? &q_[i] : nullptr;
    }
    IParamValueQueue* PLUGIN_API addParameterData(const ParamID& id, int32& index) override {
        for (int32 i = 0; i < used_; ++i) {
            if (q_[i].id == id) {
                index = i;
                return &q_[i];
            }
        }
        if (used_ >= kMaxQueues) return nullptr;
        ParamQueue& q = q_[used_];
        q.id = id;
        q.count = 0;
        index = used_++;
        return &q;
    }
    void clear() { used_ = 0; }

private:
    ParamQueue q_[kMaxQueues];
    int32 used_ = 0;
};

class EmptyEvents final : public IEventList {
public:
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (FUnknownPrivate::iidEqual(iid, IEventList::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) {
            *obj = this;
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
    int32 PLUGIN_API getEventCount() override { return 0; }
    tresult PLUGIN_API getEvent(int32, Event&) override { return kResultFalse; }
    tresult PLUGIN_API addEvent(Event&) override { return kResultFalse; }
};

// Cambios de parametros del hilo de interfaz al de audio (un productor, un consumidor).
struct ParamRing {
    static constexpr uint32_t kSize = 8192;
    struct Item {
        ParamID id;
        double value;
    };
    Item items[kSize];
    std::atomic<uint32_t> head{0}, tail{0};
    bool push(ParamID id, double v) {
        const uint32_t h = head.load(std::memory_order_relaxed);
        if (h - tail.load(std::memory_order_acquire) >= kSize) return false;
        items[h % kSize] = {id, v};
        head.store(h + 1, std::memory_order_release);
        return true;
    }
    // f devuelve false si no cabe mas en este bloque: el resto queda para el siguiente.
    template <class F>
    void drain(F&& f) {
        uint32_t t = tail.load(std::memory_order_relaxed);
        const uint32_t h = head.load(std::memory_order_acquire);
        for (; t != h; ++t)
            if (!f(items[t % kSize])) break;
        tail.store(t, std::memory_order_release);
    }
};

class ComponentHandler final : public HostObject<IComponentHandler> {
public:
    tresult PLUGIN_API beginEdit(ParamID) override { return kResultOk; }
    tresult PLUGIN_API performEdit(ParamID id, ParamValue v) override {
        if (ring) ring->push(id, v);
        return kResultOk;
    }
    tresult PLUGIN_API endEdit(ParamID) override { return kResultOk; }
    tresult PLUGIN_API restartComponent(int32) override {
        restart.store(true);
        return kResultOk;
    }
    ParamRing* ring = nullptr;
    std::atomic<bool> restart{false};
};

// ---------------------------------------------------------------------------
// Modulo (biblioteca cargada). Se comparte entre instancias del mismo paquete.
// ---------------------------------------------------------------------------

#ifdef _WIN32
using LibHandle = HMODULE;
#else
using LibHandle = void*;
#endif

void* symbol(LibHandle h, const char* name) {
#ifdef _WIN32
    return reinterpret_cast<void*>(GetProcAddress(h, name));
#else
    return dlsym(h, name);
#endif
}

struct Module {
    LibHandle handle = nullptr;
    IPluginFactory* factory = nullptr;
    std::string path;
    ~Module() {
        if (factory) factory->release();
        if (!handle) return;
#ifdef _WIN32
        using ExitFn = bool(PLUGIN_API*)();
        if (auto f = reinterpret_cast<ExitFn>(symbol(handle, "ExitDll"))) f();
        FreeLibrary(handle);
#else
        using ExitFn = bool(PLUGIN_API*)();
        if (auto f = reinterpret_cast<ExitFn>(symbol(handle, "ModuleExit"))) f();
        dlclose(handle);
#endif
    }
};

std::string libraryFile(const fs::path& bundle, std::string& err) {
    std::error_code ec;
    if (!fs::exists(bundle, ec)) {
        err = "No se encuentra el plugin: " + pathToUtf8(bundle);
        return {};
    }
    if (!fs::is_directory(bundle, ec)) return pathToUtf8(bundle);  // .vst3 antiguo (un solo archivo)
#ifdef _WIN32
    fs::path lib = bundle / "Contents" / "x86_64-win" / bundle.filename();
#else
    struct utsname u {};
    uname(&u);
    fs::path lib = bundle / "Contents" / (std::string(u.machine) + "-linux") / (pathToUtf8(bundle.stem()) + ".so");
#endif
    if (!fs::is_regular_file(lib, ec)) {
        err = "El paquete no trae la biblioteca para este sistema (" + pathToUtf8(lib) + ").";
        return {};
    }
    return pathToUtf8(lib);
}

std::shared_ptr<Module> openModule(const std::string& path, std::string& err) {
    static std::mutex mu;
    static std::map<std::string, std::weak_ptr<Module>> cache;
    std::lock_guard<std::mutex> lock(mu);
    if (auto m = cache[path].lock()) return m;

    const std::string lib = libraryFile(pathFromUtf8(path), err);
    if (lib.empty()) return nullptr;
    auto m = std::make_shared<Module>();
    m->path = path;
#ifdef _WIN32
    m->handle = LoadLibraryW(pathFromUtf8(lib).wstring().c_str());
    if (!m->handle) {
        err = "Windows no pudo cargar la biblioteca del plugin (error " + std::to_string(GetLastError()) + ").";
        return nullptr;
    }
    using InitFn = bool(PLUGIN_API*)();
    if (auto f = reinterpret_cast<InitFn>(symbol(m->handle, "InitDll")); f && !f()) {
        err = "El plugin fallo al iniciarse (InitDll).";
        return nullptr;
    }
#else
    m->handle = dlopen(lib.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!m->handle) {
        const char* e = dlerror();
        err = std::string("No se pudo cargar la biblioteca del plugin: ") + (e ? e : "error desconocido");
        return nullptr;
    }
    using EntryFn = bool(PLUGIN_API*)(void*);
    auto entry = reinterpret_cast<EntryFn>(symbol(m->handle, "ModuleEntry"));
    if (!entry) {
        err = "La biblioteca no es un plugin VST3 valido (falta ModuleEntry).";
        return nullptr;
    }
    if (!entry(m->handle)) {
        err = "El plugin fallo al iniciarse (ModuleEntry).";
        return nullptr;
    }
#endif
    using FactoryFn = IPluginFactory*(PLUGIN_API*)();
    auto getFactory = reinterpret_cast<FactoryFn>(symbol(m->handle, "GetPluginFactory"));
    if (!getFactory) {
        err = "La biblioteca no es un plugin VST3 valido (falta GetPluginFactory).";
        return nullptr;
    }
    m->factory = getFactory();
    if (!m->factory) {
        err = "El plugin no entrego su fabrica de clases.";
        return nullptr;
    }
    cache[path] = m;
    return m;
}

template <class T>
T* query(FUnknown* u) {
    if (!u) return nullptr;
    void* p = nullptr;
    if (u->queryInterface(T::iid, &p) != kResultOk) return nullptr;
    return static_cast<T*>(p);
}

constexpr int kMaxBusChannels = 16;

}  // namespace

// ---------------------------------------------------------------------------
// Instancia
// ---------------------------------------------------------------------------

struct Plugin::Impl {
    std::shared_ptr<Module> mod;
    ClassInfo info;
    std::string path;
    HostApplication* host = nullptr;
    ComponentHandler* handler = nullptr;
    IComponent* comp = nullptr;
    IAudioProcessor* proc = nullptr;
    IEditController* ctrl = nullptr;
    bool ctrlSeparate = false;
    bool compInit = false, ctrlInit = false;
    IConnectionPoint* cpComp = nullptr;
    IConnectionPoint* cpCtrl = nullptr;
    bool active = false, processing = false;

    int sr = 48000, maxBlock = 2048;
    int inCh = 0, outCh = 2;  // canales del bus principal
    std::vector<AudioBusBuffers> ins, outs;
    std::vector<float*> chanPtrs;
    std::vector<float> scratch;
    std::vector<std::pair<float*, int>> auxIns;  // se ponen a cero en cada bloque
    float* mainIn[2] = {nullptr, nullptr};
    float* mainOut[2] = {nullptr, nullptr};
    ParamChanges inChanges, outChanges;
    EmptyEvents inEvents, outEvents;
    ParamRing ring;
    ProcessContext ctx{};
    std::vector<ParamInfo> params;

    ~Impl() {
        if (proc && processing) proc->setProcessing(false);
        if (comp && active) comp->setActive(false);
        if (cpComp && cpCtrl) {
            cpComp->disconnect(cpCtrl);
            cpCtrl->disconnect(cpComp);
        }
        if (cpComp) cpComp->release();
        if (cpCtrl) cpCtrl->release();
        if (ctrl) {
            ctrl->setComponentHandler(nullptr);
            if (ctrlSeparate && ctrlInit) ctrl->terminate();
            ctrl->release();
        }
        if (proc) proc->release();
        if (comp) {
            if (compInit) comp->terminate();
            comp->release();
        }
        if (handler) handler->release();
        if (host) host->release();
        // 'mod' se suelta el ultimo (descarga la biblioteca si nadie mas la usa).
    }
};

Plugin::Plugin(std::unique_ptr<Impl> impl) : d_(std::move(impl)) {}
Plugin::~Plugin() = default;

namespace {
// Envia al procesador los valores actuales del controlador. Algunos procesadores arrancan con
// valores internos distintos (el AGain de ejemplo de Steinberg empieza en ganancia 0).
void flushParams(Plugin::Impl& d) {
    if (!d.ctrl) return;
    for (const ParamInfo& p : d.params)
        if (!p.readOnly && !d.ring.push(p.id, d.ctrl->getParamNormalized(p.id))) break;
}
}  // namespace

std::unique_ptr<Plugin> Plugin::load(const std::string& path, const std::string& want, int sampleRate, int maxBlock,
                                     std::string& err) {
    auto d = std::make_unique<Impl>();
    d->path = path;
    d->sr = sampleRate;
    d->maxBlock = std::max(16, maxBlock);
    d->mod = openModule(path, err);
    if (!d->mod) return nullptr;
    IPluginFactory* f = d->mod->factory;

    // Clase pedida (por id en cualquiera de sus dos formas de texto, o por nombre).
    IPluginFactory2* f2 = query<IPluginFactory2>(f);
    TUID cid{};
    bool found = false;
    const std::string wantU = upper(want);
    const int32 n = f->countClasses();
    for (int32 i = 0; i < n && !found; ++i) {
        PClassInfo ci{};
        if (f->getClassInfo(i, &ci) != kResultOk) continue;
        if (std::strncmp(ci.category, kVstAudioEffectClass, PClassInfo::kCategorySize) != 0) continue;
        ClassInfo info;
        info.uid = tuidHex(ci.cid);
        info.name = std::string(ci.name, strnlen(ci.name, PClassInfo::kNameSize));
        PClassInfo2 c2{};
        if (f2 && f2->getClassInfo2(i, &c2) == kResultOk) {
            info.vendor = std::string(c2.vendor, strnlen(c2.vendor, PClassInfo2::kVendorSize));
            info.version = std::string(c2.version, strnlen(c2.version, PClassInfo2::kVersionSize));
            info.subCategories = std::string(c2.subCategories, strnlen(c2.subCategories, PClassInfo2::kSubCategoriesSize));
        }
        info.instrument = lower(info.subCategories).find("instrument") != std::string::npos;
        const bool match = want.empty() ? !info.instrument
                                        : (wantU == info.uid || wantU == tuidHexCom(ci.cid) || want == info.name);
        if (!match) continue;
        if (info.vendor.empty()) {
            PFactoryInfo fi{};
            if (f->getFactoryInfo(&fi) == kResultOk) info.vendor = std::string(fi.vendor, strnlen(fi.vendor, PFactoryInfo::kNameSize));
        }
        std::memcpy(cid, ci.cid, sizeof(TUID));
        d->info = info;
        found = true;
    }
    if (f2) f2->release();
    if (!found) {
        err = want.empty() ? "El paquete no contiene ningun efecto de audio VST3 (puede que solo tenga instrumentos)."
                           : "El paquete ya no contiene la clase de plugin guardada (" + want + ").";
        return nullptr;
    }

    d->host = new HostApplication;
    d->handler = new ComponentHandler;
    d->handler->ring = &d->ring;

    void* obj = nullptr;
    if (f->createInstance(cid, IComponent::iid, &obj) != kResultOk || !obj) {
        err = "El plugin no pudo crear su componente de audio.";
        return nullptr;
    }
    d->comp = static_cast<IComponent*>(obj);
    if (d->comp->initialize(static_cast<IHostApplication*>(d->host)) != kResultOk) {
        err = "El plugin fallo al inicializarse.";
        return nullptr;
    }
    d->compInit = true;

    // Controlador: el mismo objeto o una clase aparte.
    d->ctrl = query<IEditController>(d->comp);
    if (!d->ctrl) {
        TUID ccid{};
        if (d->comp->getControllerClassId(ccid) == kResultOk) {
            obj = nullptr;
            if (f->createInstance(ccid, IEditController::iid, &obj) == kResultOk && obj) {
                d->ctrl = static_cast<IEditController*>(obj);
                d->ctrlSeparate = true;
                if (d->ctrl->initialize(static_cast<IHostApplication*>(d->host)) == kResultOk) {
                    d->ctrlInit = true;
                } else {
                    d->ctrl->release();
                    d->ctrl = nullptr;
                }
            }
        }
    }
    if (d->ctrl) {
        d->ctrl->setComponentHandler(d->handler);
        if (d->ctrlSeparate) {
            d->cpComp = query<IConnectionPoint>(d->comp);
            d->cpCtrl = query<IConnectionPoint>(d->ctrl);
            if (d->cpComp && d->cpCtrl) {
                d->cpComp->connect(d->cpCtrl);
                d->cpCtrl->connect(d->cpComp);
            }
        }
        MemoryStream* s = new MemoryStream;
        if (d->comp->getState(s) == kResultOk) {
            s->seek(0, IBStream::kIBSeekSet, nullptr);
            d->ctrl->setComponentState(s);
        }
        s->release();
    }

    d->proc = query<IAudioProcessor>(d->comp);
    if (!d->proc) {
        err = "El plugin no procesa audio (no ofrece IAudioProcessor).";
        return nullptr;
    }
    if (d->proc->canProcessSampleSize(kSample32) != kResultOk) {
        err = "El plugin no admite audio de 32 bits en coma flotante.";
        return nullptr;
    }

    // Buses: el principal de entrada y el de salida en estereo (o mono si el plugin no acepta otro).
    const int32 nIn = d->comp->getBusCount(kAudio, kInput);
    const int32 nOut = d->comp->getBusCount(kAudio, kOutput);
    if (nOut < 1) {
        err = "El plugin no tiene salida de audio.";
        return nullptr;
    }
    std::vector<SpeakerArrangement> inArr(static_cast<size_t>(std::max(0, nIn)), 0);
    std::vector<SpeakerArrangement> outArr(static_cast<size_t>(nOut), 0);
    for (int32 i = 0; i < nIn; ++i) d->proc->getBusArrangement(kInput, i, inArr[size_t(i)]);
    for (int32 i = 0; i < nOut; ++i) d->proc->getBusArrangement(kOutput, i, outArr[size_t(i)]);
    if (nIn > 0) inArr[0] = SpeakerArr::kStereo;
    outArr[0] = SpeakerArr::kStereo;
    if (d->proc->setBusArrangements(nIn > 0 ? inArr.data() : nullptr, nIn, outArr.data(), nOut) != kResultTrue) {
        for (int32 i = 0; i < nIn; ++i) d->proc->getBusArrangement(kInput, i, inArr[size_t(i)]);
        for (int32 i = 0; i < nOut; ++i) d->proc->getBusArrangement(kOutput, i, outArr[size_t(i)]);
    }
    d->inCh = nIn > 0 ? SpeakerArr::getChannelCount(inArr[0]) : 0;
    d->outCh = SpeakerArr::getChannelCount(outArr[0]);
    if (d->outCh < 1 || d->outCh > 2 || d->inCh > 2) {
        err = "El plugin usa una configuracion de canales que SURGE aun no admite (" + std::to_string(d->inCh) +
              " entrada, " + std::to_string(d->outCh) + " salida).";
        return nullptr;
    }
    if (nIn > 0) d->comp->activateBus(kAudio, kInput, 0, true);
    d->comp->activateBus(kAudio, kOutput, 0, true);

    // Memoria de todos los buses (los auxiliares reciben silencio).
    size_t totalCh = 0;
    for (auto a : inArr) totalCh += size_t(std::min(kMaxBusChannels, SpeakerArr::getChannelCount(a)));
    for (auto a : outArr) totalCh += size_t(std::min(kMaxBusChannels, SpeakerArr::getChannelCount(a)));
    d->scratch.assign(totalCh * size_t(d->maxBlock), 0.0f);
    d->chanPtrs.assign(totalCh, nullptr);
    size_t next = 0;
    auto setupBus = [&](SpeakerArrangement arr, AudioBusBuffers& b, bool input, bool main) {
        const int ch = std::min(kMaxBusChannels, SpeakerArr::getChannelCount(arr));
        b.numChannels = ch;
        b.silenceFlags = 0;
        b.channelBuffers32 = ch > 0 ? &d->chanPtrs[next] : nullptr;
        for (int c = 0; c < ch; ++c) {
            float* mem = &d->scratch[(next + size_t(c)) * size_t(d->maxBlock)];
            d->chanPtrs[next + size_t(c)] = mem;
            if (main && c < 2) (input ? d->mainIn : d->mainOut)[c] = mem;
            if (input && !main) d->auxIns.push_back({mem, 0});
        }
        next += size_t(ch);
    };
    d->ins.resize(inArr.size());
    d->outs.resize(outArr.size());
    for (size_t i = 0; i < inArr.size(); ++i) setupBus(inArr[i], d->ins[i], true, i == 0);
    for (size_t i = 0; i < outArr.size(); ++i) setupBus(outArr[i], d->outs[i], false, i == 0);

    ProcessSetup setup{kRealtime, kSample32, d->maxBlock, double(sampleRate)};
    if (d->proc->setupProcessing(setup) != kResultOk) {
        err = "El plugin no acepta la frecuencia de muestreo o el tamano de bloque.";
        return nullptr;
    }
    if (d->comp->setActive(true) != kResultOk) {
        err = "El plugin no se pudo activar.";
        return nullptr;
    }
    d->active = true;
    d->proc->setProcessing(true);  // puede responder kNotImplemented: no es un error
    d->processing = true;

    if (d->ctrl) {
        const int32 np = d->ctrl->getParameterCount();
        for (int32 i = 0; i < np && i < 10000; ++i) {
            ParameterInfo pi{};
            if (d->ctrl->getParameterInfo(i, pi) != kResultOk) continue;
            ParamInfo p;
            p.id = pi.id;
            p.title = utf16ToUtf8(reinterpret_cast<const char16_t*>(pi.title), 128);
            p.units = utf16ToUtf8(reinterpret_cast<const char16_t*>(pi.units), 128);
            p.stepCount = pi.stepCount;
            p.defaultValue = std::clamp(pi.defaultNormalizedValue, 0.0, 1.0);
            p.readOnly = (pi.flags & ParameterInfo::kIsReadOnly) != 0;
            p.hidden = (pi.flags & ParameterInfo::kIsHidden) != 0;
            p.bypass = (pi.flags & ParameterInfo::kIsBypass) != 0;
            p.list = (pi.flags & ParameterInfo::kIsList) != 0;
            d->params.push_back(std::move(p));
        }
    }
    flushParams(*d);
    d->ctx.sampleRate = sampleRate;
    d->ctx.timeSigNumerator = 4;
    d->ctx.timeSigDenominator = 4;
    return std::unique_ptr<Plugin>(new Plugin(std::move(d)));
}

const ClassInfo& Plugin::info() const { return d_->info; }
const std::string& Plugin::path() const { return d_->path; }
int Plugin::inputChannels() const { return d_->inCh; }
int Plugin::outputChannels() const { return d_->outCh; }
const std::vector<ParamInfo>& Plugin::params() const { return d_->params; }

double Plugin::paramValue(uint32_t id) const { return d_->ctrl ? d_->ctrl->getParamNormalized(id) : 0.0; }

std::string Plugin::paramText(uint32_t id, double v) const {
    if (!d_->ctrl) return {};
    String128 buf{};
    std::string s;
    if (d_->ctrl->getParamStringByValue(id, v, buf) == kResultOk)
        s = utf16ToUtf8(reinterpret_cast<const char16_t*>(buf), 128);
    else
        s = std::to_string(int(std::lround(v * 100))) + " %";
    for (const ParamInfo& p : d_->params) {
        if (p.id == id && !p.units.empty()) {
            s += " " + p.units;
            break;
        }
    }
    return s;
}

void Plugin::setParam(uint32_t id, double v) {
    v = std::clamp(v, 0.0, 1.0);
    if (d_->ctrl) d_->ctrl->setParamNormalized(id, v);
    d_->ring.push(id, v);
}

bool Plugin::getState(std::string& out) const {
    MemoryStream* c = new MemoryStream;
    MemoryStream* k = new MemoryStream;
    const bool okC = d_->comp->getState(c) == kResultOk;
    if (d_->ctrl && d_->ctrlSeparate) d_->ctrl->getState(k);
    auto put32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) out += char((v >> (8 * i)) & 0xFF);
    };
    if (okC) {
        out = "SV3S";
        put32(2);
        put32(uint32_t(c->data().size()));
        out += c->data();
        put32(uint32_t(k->data().size()));
        out += k->data();
        std::vector<std::pair<uint32_t, double>> vals;
        if (d_->ctrl)
            for (const ParamInfo& p : d_->params)
                if (!p.readOnly) vals.push_back({p.id, std::clamp(d_->ctrl->getParamNormalized(p.id), 0.0, 1.0)});
        put32(uint32_t(vals.size()));
        for (const auto& [id, v] : vals) {
            put32(id);
            uint64_t bits;
            std::memcpy(&bits, &v, 8);
            for (int i = 0; i < 8; ++i) out += char((bits >> (8 * i)) & 0xFF);
        }
    }
    c->release();
    k->release();
    return okC;
}

bool Plugin::setState(const std::string& in) {
    std::string cs, ks;
    std::vector<std::pair<uint32_t, double>> vals;
    if (!splitState(in, cs, ks, &vals)) return false;
    MemoryStream* c = new MemoryStream(cs);
    const bool ok = d_->comp->setState(c) == kResultOk;
    if (ok && d_->ctrl) {
        c->seek(0, IBStream::kIBSeekSet, nullptr);
        d_->ctrl->setComponentState(c);
        if (d_->ctrlSeparate && !ks.empty()) {
            MemoryStream* k = new MemoryStream(ks);
            d_->ctrl->setState(k);
            k->release();
        }
        for (const auto& [id, v] : vals) d_->ctrl->setParamNormalized(id, v);
        flushParams(*d_);
    }
    c->release();
    return ok;
}

int Plugin::latency() const { return int(std::min<uint32>(d_->proc->getLatencySamples(), 1u << 20)); }

int64_t Plugin::tailSamples() const {
    const uint32 t = d_->proc->getTailSamples();
    return t == kInfiniteTail ? -1 : int64_t(t);
}

bool Plugin::takeRestartRequest() { return d_->handler->restart.exchange(false); }

void Plugin::process(float* L, float* R, int n, double bpm) {
    Impl& d = *d_;
    int done = 0;
    while (done < n) {
        const int m = std::min(n - done, d.maxBlock);
        float* l = L + done;
        float* r = R + done;
        d.inChanges.clear();
        d.outChanges.clear();
        d.ring.drain([&](const ParamRing::Item& it) {
            int32 idx = 0;
            IParamValueQueue* q = d.inChanges.addParameterData(it.id, idx);
            if (!q) return false;
            int32 pi = 0;
            q->addPoint(0, it.value, pi);
            return true;
        });
        if (d.inCh == 2) {
            std::memcpy(d.mainIn[0], l, sizeof(float) * size_t(m));
            std::memcpy(d.mainIn[1], r, sizeof(float) * size_t(m));
        } else if (d.inCh == 1) {
            for (int i = 0; i < m; ++i) d.mainIn[0][i] = 0.5f * (l[i] + r[i]);
        }
        for (auto& a : d.auxIns) std::memset(a.first, 0, sizeof(float) * size_t(m));
        d.ctx.state = ProcessContext::kTempoValid | ProcessContext::kTimeSigValid;
        d.ctx.tempo = bpm > 0 ? bpm : 120.0;
        ProcessData data;
        data.processMode = kRealtime;
        data.symbolicSampleSize = kSample32;
        data.numSamples = m;
        data.numInputs = int32(d.ins.size());
        data.numOutputs = int32(d.outs.size());
        data.inputs = d.ins.empty() ? nullptr : d.ins.data();
        data.outputs = d.outs.data();
        data.inputParameterChanges = &d.inChanges;
        data.outputParameterChanges = &d.outChanges;
        data.inputEvents = &d.inEvents;
        data.outputEvents = &d.outEvents;
        data.processContext = &d.ctx;
        for (auto& b : d.outs) b.silenceFlags = 0;
        if (d.proc->process(data) == kResultOk) {
            if (d.outCh == 2) {
                std::memcpy(l, d.mainOut[0], sizeof(float) * size_t(m));
                std::memcpy(r, d.mainOut[1], sizeof(float) * size_t(m));
            } else {
                std::memcpy(l, d.mainOut[0], sizeof(float) * size_t(m));
                std::memcpy(r, d.mainOut[0], sizeof(float) * size_t(m));
            }
        }
        d.ctx.projectTimeSamples += m;
        done += m;
    }
}

void Plugin::reset() {
    if (!d_->proc) return;
    d_->proc->setProcessing(false);
    d_->proc->setProcessing(true);
    d_->ctx.projectTimeSamples = 0;
}

#endif  // SURGE_VST3_NATIVE

}  // namespace surge::vst3
