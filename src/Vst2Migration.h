#pragma once
#include <map>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include "Commands.h"
#include "PluginCatalog.h"
#include "PluginArchitecture.h"
#include "RemotePluginInstance.h"

namespace afm {
struct WrappedVst2 {
    juce::File binary;
    int uid = 0;
    bool active = true;
    juce::MemoryBlock chunk;
    std::map<int, float> parameters;
};
inline WrappedVst2 extractWrappedVst2(const juce::MemoryBlock& state) {
    using namespace juce;
    auto wrapper = AudioProcessor::getXmlFromBinary(state.getData(), (int)state.getSize());
    require(wrapper != nullptr && wrapper->getChildByName("IComponent"), "Unrecognized Ildaeil VST3 state wrapper");
    MemoryBlock component;
    require(component.fromBase64Encoding(wrapper->getChildByName("IComponent")->getAllSubText()), "Invalid Ildaeil component state");
    constexpr char prefix[] = "__dpf_state_begin__\0project\0";
    require(component.getSize() > sizeof(prefix) && std::memcmp(component.getData(), prefix, sizeof(prefix)-1) == 0,
            "Unrecognized Ildaeil/Carla project state");
    auto xml = XmlDocument::parse(String::fromUTF8((const char*)component.getData()+sizeof(prefix)-1,
                                   (int)component.getSize()-(int)sizeof(prefix)+1));
    require(xml && xml->hasTagName("CARLA-PROJECT"), "Invalid Carla project XML");
    XmlElement* embedded = nullptr;
    for (auto* item : xml->getChildIterator()) if (item->hasTagName("Plugin")) {
        require(!embedded, "Carla contains multiple plugins; conversion leaves the wrapper unchanged");
        embedded = item;
    }
    require(embedded != nullptr, "Carla contains no plugin");
    const auto text = [](XmlElement* node, const char* key) { auto* c = node ? node->getChildByName(key) : nullptr; return c ? c->getAllSubText().trim() : String(); };
    auto* info = embedded->getChildByName("Info"); auto* data = embedded->getChildByName("Data");
    require(info && data, "Carla plugin identity or state is missing");
    require(text(info, "Type") == "VST2", "Embedded plugin is not VST2");
    WrappedVst2 result;
    require(File::isAbsolutePath(text(info, "Binary")), "Embedded VST2 has no absolute DLL path");
    result.binary = File(text(info, "Binary"));
    const auto uidText = text(info, "UniqueID");
    char* uidEnd = nullptr;
    const auto uid = std::strtoll(uidText.toRawUTF8(), &uidEnd, 10);
    require(uidText.isNotEmpty() && uidText.length() <= 11 && uidEnd != uidText.toRawUTF8() && *uidEnd == 0
            && uid >= -2147483648LL && uid <= 4294967295LL, "Invalid embedded VST2 UID");
    result.uid = (int)uid;
    require(result.binary.existsAsFile() && pluginBinaryBits(result.binary) == 64, "Embedded x64 VST2 DLL is missing or unsupported");
    require(text(data, "ControlChannel").isEmpty() || text(data, "ControlChannel") == "N", "Carla MIDI control-channel routing cannot be mapped");
    for (auto key : {"Volume", "DryWet", "BalanceLeft", "BalanceRight", "Panning"})
        require(text(data, key).isEmpty(), "Carla mixer settings require manual conversion: " + String(key));
    require(!data || !data->getChildByName("CustomData"), "Carla custom state requires manual conversion");
    result.active = !text(data, "Active").equalsIgnoreCase("No");
    MemoryOutputStream decoded;
    const auto chunk = text(data, "Chunk").removeCharacters(" \t\r\n");
    if (chunk.isNotEmpty()) {
        require(Base64::convertFromBase64(decoded, chunk), "Invalid embedded VST2 chunk");
        result.chunk = decoded.getMemoryBlock();
    } else if (data) {
        for (auto* item : data->getChildIterator()) if (item->hasTagName("Parameter")) {
            const auto indexText = text(item, "Index"), valueText = text(item, "Value");
            require(indexText.isNotEmpty() && indexText.length() <= 5 && indexText.containsOnly("0123456789") && valueText.isNotEmpty(), "Unrecognized Carla parameter state");
            const auto index = indexText.getIntValue();
            char* end = nullptr;
            const auto value = std::strtod(valueText.toRawUTF8(), &end);
            require(end != valueText.toRawUTF8() && *end == 0, "Invalid Carla parameter value");
            require(index >= 0 && index < 65536 && std::isfinite(value) && value >= 0 && value <= 1 && !result.parameters.count(index), "Invalid or duplicate Carla VST2 parameter");
            result.parameters.emplace(index, (float)value);
        }
        require(!result.parameters.empty(), "Embedded VST2 state is missing");
    }
    require(result.chunk.getSize() <= 32*1024*1024, "Embedded VST2 chunk exceeds conversion limit");
    return result;
}
inline juce::MemoryBlock wrappedChunkBank(const WrappedVst2& source) {
    juce::MemoryOutputStream out;
    out.write("CcnK",4); out.writeIntBigEndian((int)source.chunk.getSize()+152);
    out.write("FBCh",4); out.writeIntBigEndian(1); out.writeIntBigEndian(source.uid);
    out.writeIntBigEndian(1); out.writeIntBigEndian(1);
    for (int i=0;i<128;++i) out.writeByte(0);
    out.writeIntBigEndian((int)source.chunk.getSize()); out.write(source.chunk.getData(),source.chunk.getSize());
    return out.getMemoryBlock();
}
}
