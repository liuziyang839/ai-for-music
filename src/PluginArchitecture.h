#pragma once
#include <juce_core/juce_core.h>

namespace afm {
// Inspect PE headers without executing an untrusted DLL. Zero means malformed or
// unsupported (including ARM). 32-bit is identified only to reject it without loading.
inline int pluginBinaryBits(const juce::File& file) {
    juce::FileInputStream stream(file);
    if (!stream.openedOk() || stream.getTotalLength() < 64 || stream.readShort() != 0x5a4d) return 0;
    stream.setPosition(0x3c);
    const auto offset = stream.readInt();
    if (offset < 64 || offset > stream.getTotalLength() - 26 || !stream.setPosition(offset)) return 0;
    if (stream.readInt() != 0x4550) return 0;
    const auto machine = (uint16_t)stream.readShort();
    stream.setPosition(offset + 24);
    const auto optional = (uint16_t)stream.readShort();
    return machine == 0x8664 && optional == 0x20b ? 64 : machine == 0x14c && optional == 0x10b ? 32 : 0;
}
}
