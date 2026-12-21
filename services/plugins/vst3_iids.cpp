// Identificadores de las interfaces VST3 que usa SURGE (equivale a vstinitiids.cpp del SDK).
#ifndef __EMSCRIPTEN__
#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivsthostapplication.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"

namespace Steinberg {
DEF_CLASS_IID(Vst::IComponent)
DEF_CLASS_IID(Vst::IAudioProcessor)
DEF_CLASS_IID(Vst::IEditController)
DEF_CLASS_IID(Vst::IConnectionPoint)
DEF_CLASS_IID(Vst::IComponentHandler)
DEF_CLASS_IID(Vst::IParamValueQueue)
DEF_CLASS_IID(Vst::IParameterChanges)
DEF_CLASS_IID(Vst::IEventList)
DEF_CLASS_IID(Vst::IMessage)
DEF_CLASS_IID(Vst::IHostApplication)
DEF_CLASS_IID(Vst::IAttributeList)
}  // namespace Steinberg
#endif
