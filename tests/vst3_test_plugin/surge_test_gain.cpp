// Plugin VST3 minimo para las pruebas automaticas del anfitrion de SURGE.
//
// "SURGE Prueba Ganancia": efecto estereo con un parametro de ganancia (normalizado
// 0..1 -> 0..2 veces; 0,5 = sin cambio) y una latencia fija de kLatency muestras
// (la salida es la entrada retrasada y multiplicada). Guarda la ganancia en su estado.
// Un solo objeto hace de procesador y de controlador. No forma parte del programa.

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/vstspeaker.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace Steinberg {
DEF_CLASS_IID(Vst::IComponent)
DEF_CLASS_IID(Vst::IAudioProcessor)
DEF_CLASS_IID(Vst::IEditController)
DEF_CLASS_IID(Vst::IParamValueQueue)
DEF_CLASS_IID(Vst::IParameterChanges)
DEF_CLASS_IID(Vst::IComponentHandler)
}  // namespace Steinberg

namespace {

constexpr int kLatency = 64;
constexpr ParamID kGainId = 7;
// Identificador de la clase (inventado para las pruebas).
const TUID kClassId = INLINE_UID(0x53524745, 0x54455354, 0x4741494E, 0x30303031);

void copyStr(String128 dst, const char* s) {
    int i = 0;
    for (; s[i] && i < 127; ++i) dst[i] = TChar(s[i]);
    dst[i] = 0;
}

class TestGain final : public IComponent, public IAudioProcessor, public IEditController {
public:
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (FUnknownPrivate::iidEqual(iid, FUnknown::iid) || FUnknownPrivate::iidEqual(iid, IPluginBase::iid) ||
            FUnknownPrivate::iidEqual(iid, IComponent::iid))
            *obj = static_cast<IComponent*>(this);
        else if (FUnknownPrivate::iidEqual(iid, IAudioProcessor::iid))
            *obj = static_cast<IAudioProcessor*>(this);
        else if (FUnknownPrivate::iidEqual(iid, IEditController::iid))
            *obj = static_cast<IEditController*>(this);
        else {
            *obj = nullptr;
            return kNoInterface;
        }
        addRef();
        return kResultOk;
    }
    uint32 PLUGIN_API addRef() override { return ++refs_; }
    uint32 PLUGIN_API release() override {
        uint32 r = --refs_;
        if (r == 0) delete this;
        return r;
    }

    // IPluginBase
    tresult PLUGIN_API initialize(FUnknown*) override { return kResultOk; }
    tresult PLUGIN_API terminate() override { return kResultOk; }

    // IComponent
    tresult PLUGIN_API getControllerClassId(TUID) override { return kNotImplemented; }
    tresult PLUGIN_API setIoMode(IoMode) override { return kResultOk; }
    int32 PLUGIN_API getBusCount(MediaType type, BusDirection) override { return type == kAudio ? 1 : 0; }
    tresult PLUGIN_API getBusInfo(MediaType type, BusDirection dir, int32 index, BusInfo& bus) override {
        if (type != kAudio || index != 0) return kInvalidArgument;
        bus.mediaType = kAudio;
        bus.direction = dir;
        bus.channelCount = 2;
        copyStr(bus.name, dir == kInput ? "Entrada" : "Salida");
        bus.busType = kMain;
        bus.flags = BusInfo::kDefaultActive;
        return kResultOk;
    }
    tresult PLUGIN_API getRoutingInfo(RoutingInfo&, RoutingInfo&) override { return kNotImplemented; }
    tresult PLUGIN_API activateBus(MediaType, BusDirection, int32, TBool) override { return kResultOk; }
    tresult PLUGIN_API setActive(TBool state) override {
        if (state) {
            for (auto& d : delay_) d.assign(kLatency, 0.0f);
            pos_ = 0;
        }
        return kResultOk;
    }
    tresult PLUGIN_API setState(IBStream* s) override {
        float g = 0;
        int32 got = 0;
        if (!s || s->read(&g, sizeof g, &got) != kResultOk || got != int32(sizeof g)) return kResultFalse;
        if (!(g >= 0.0f && g <= 1.0f)) return kResultFalse;
        gain_.store(g);
        return kResultOk;
    }
    tresult PLUGIN_API getState(IBStream* s) override {
        float g = gain_.load();
        int32 put = 0;
        return (s && s->write(&g, sizeof g, &put) == kResultOk && put == int32(sizeof g)) ? kResultOk : kResultFalse;
    }

    // IAudioProcessor
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement* in, int32 nIn, SpeakerArrangement* out,
                                          int32 nOut) override {
        return (nIn == 1 && nOut == 1 && in[0] == SpeakerArr::kStereo && out[0] == SpeakerArr::kStereo) ? kResultTrue
                                                                                                        : kResultFalse;
    }
    tresult PLUGIN_API getBusArrangement(BusDirection, int32 index, SpeakerArrangement& arr) override {
        if (index != 0) return kInvalidArgument;
        arr = SpeakerArr::kStereo;
        return kResultOk;
    }
    tresult PLUGIN_API canProcessSampleSize(int32 s) override { return s == kSample32 ? kResultOk : kResultFalse; }
    uint32 PLUGIN_API getLatencySamples() override { return kLatency; }
    tresult PLUGIN_API setupProcessing(ProcessSetup& setup) override {
        maxBlock_ = setup.maxSamplesPerBlock;
        return setup.symbolicSampleSize == kSample32 ? kResultOk : kResultFalse;
    }
    tresult PLUGIN_API setProcessing(TBool) override { return kResultOk; }
    tresult PLUGIN_API process(ProcessData& data) override {
        if (data.inputParameterChanges) {
            for (int32 i = 0; i < data.inputParameterChanges->getParameterCount(); ++i) {
                IParamValueQueue* q = data.inputParameterChanges->getParameterData(i);
                if (!q || q->getParameterId() != kGainId || q->getPointCount() <= 0) continue;
                int32 off = 0;
                ParamValue v = 0;
                if (q->getPoint(q->getPointCount() - 1, off, v) == kResultOk) gain_.store(float(v));
            }
        }
        if (data.numSamples <= 0 || data.numInputs < 1 || data.numOutputs < 1) return kResultOk;
        if (data.numSamples > maxBlock_) return kResultFalse;
        const float g = 2.0f * gain_.load();
        for (int c = 0; c < 2; ++c) {
            const float* in = data.inputs[0].channelBuffers32[c];
            float* out = data.outputs[0].channelBuffers32[c];
            int p = pos_;
            for (int32 i = 0; i < data.numSamples; ++i) {
                const float x = in[i];
                out[i] = g * delay_[c][size_t(p)];
                delay_[c][size_t(p)] = x;
                p = (p + 1) % kLatency;
            }
            if (c == 1) pos_ = p;
        }
        return kResultOk;
    }
    uint32 PLUGIN_API getTailSamples() override { return kLatency; }

    // IEditController
    tresult PLUGIN_API setComponentState(IBStream* s) override {
        const tresult r = setState(s);
        if (r == kResultOk) ctrlGain_ = gain_.load();
        return r;
    }
    int32 PLUGIN_API getParameterCount() override { return 1; }
    tresult PLUGIN_API getParameterInfo(int32 index, ParameterInfo& info) override {
        if (index != 0) return kInvalidArgument;
        info = ParameterInfo{};
        info.id = kGainId;
        copyStr(info.title, "Ganancia");
        copyStr(info.shortTitle, "Gan");
        copyStr(info.units, "dB");
        info.stepCount = 0;
        info.defaultNormalizedValue = 0.5;
        info.flags = ParameterInfo::kCanAutomate;
        return kResultOk;
    }
    tresult PLUGIN_API getParamStringByValue(ParamID id, ParamValue v, String128 s) override {
        if (id != kGainId) return kInvalidArgument;
        char b[32];
        const double g = 2.0 * v;
        if (g <= 0.0)
            std::strcpy(b, "-inf");
        else
            std::snprintf(b, sizeof b, "%.1f", 20.0 * std::log10(g));
        copyStr(s, b);
        return kResultOk;
    }
    tresult PLUGIN_API getParamValueByString(ParamID, TChar*, ParamValue&) override { return kNotImplemented; }
    ParamValue PLUGIN_API normalizedParamToPlain(ParamID, ParamValue v) override { return 2.0 * v; }
    ParamValue PLUGIN_API plainParamToNormalized(ParamID, ParamValue v) override { return v / 2.0; }
    ParamValue PLUGIN_API getParamNormalized(ParamID id) override { return id == kGainId ? ctrlGain_ : 0.0; }
    tresult PLUGIN_API setParamNormalized(ParamID id, ParamValue v) override {
        if (id != kGainId) return kInvalidArgument;
        // Como un plugin real: el valor del controlador no cambia el audio hasta que el anfitrion
        // lo manda al procesador por IParameterChanges.
        ctrlGain_ = float(v);
        return kResultOk;
    }
    tresult PLUGIN_API setComponentHandler(IComponentHandler*) override { return kResultOk; }
    IPlugView* PLUGIN_API createView(FIDString) override { return nullptr; }

private:
    std::atomic<uint32> refs_{1};
    std::atomic<float> gain_{0.5f};
    float ctrlGain_ = 0.5f;
    std::vector<float> delay_[2] = {std::vector<float>(kLatency, 0.0f), std::vector<float>(kLatency, 0.0f)};
    int pos_ = 0;
    int32 maxBlock_ = 4096;
};

class Factory final : public IPluginFactory2 {
public:
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (FUnknownPrivate::iidEqual(iid, FUnknown::iid) || FUnknownPrivate::iidEqual(iid, IPluginFactory::iid) ||
            FUnknownPrivate::iidEqual(iid, IPluginFactory2::iid)) {
            *obj = this;
            addRef();
            return kResultOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
    tresult PLUGIN_API getFactoryInfo(PFactoryInfo* info) override {
        *info = PFactoryInfo{};
        std::strcpy(info->vendor, "RICJURAM STUDIOS (prueba)");
        info->flags = PFactoryInfo::kUnicode;
        return kResultOk;
    }
    int32 PLUGIN_API countClasses() override { return 1; }
    tresult PLUGIN_API getClassInfo(int32 index, PClassInfo* info) override {
        if (index != 0) return kInvalidArgument;
        *info = PClassInfo{};
        std::memcpy(info->cid, kClassId, sizeof(TUID));
        info->cardinality = PClassInfo::kManyInstances;
        std::strcpy(info->category, kVstAudioEffectClass);
        std::strcpy(info->name, "SURGE Prueba Ganancia");
        return kResultOk;
    }
    tresult PLUGIN_API getClassInfo2(int32 index, PClassInfo2* info) override {
        if (index != 0) return kInvalidArgument;
        *info = PClassInfo2{};
        std::memcpy(info->cid, kClassId, sizeof(TUID));
        info->cardinality = PClassInfo::kManyInstances;
        std::strcpy(info->category, kVstAudioEffectClass);
        std::strcpy(info->name, "SURGE Prueba Ganancia");
        std::strcpy(info->subCategories, "Fx|Tools");
        std::strcpy(info->vendor, "RICJURAM STUDIOS (prueba)");
        std::strcpy(info->version, "1.0.0");
        std::strcpy(info->sdkVersion, "VST 3.8");
        return kResultOk;
    }
    tresult PLUGIN_API createInstance(FIDString cid, FIDString iid, void** obj) override {
        *obj = nullptr;
        if (!FUnknownPrivate::iidEqual(cid, kClassId)) return kInvalidArgument;
        TestGain* p = new TestGain;
        tresult r = p->queryInterface(iid, obj);
        p->release();
        return r;
    }
};

Factory gFactory;

}  // namespace

#if defined(_WIN32)
#define SURGE_EXPORT extern "C" __declspec(dllexport)
#else
#define SURGE_EXPORT extern "C" __attribute__((visibility("default")))
#endif

SURGE_EXPORT IPluginFactory* PLUGIN_API GetPluginFactory() { return &gFactory; }
SURGE_EXPORT bool ModuleEntry(void*) { return true; }
SURGE_EXPORT bool ModuleExit() { return true; }
SURGE_EXPORT bool InitDll() { return true; }
SURGE_EXPORT bool ExitDll() { return true; }
