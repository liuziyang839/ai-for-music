#pragma once
#include "Session.h"

namespace afm {
inline constexpr auto rackMidiZoneType = "afm_rack_midi_zone";

struct RackZoneRange {
    int low = 0;
    int high = 127;
    int fadeIn = 0;
    int fadeOut = 0;
    float gain(int value) const noexcept;
};

struct RackNote {
    int pitch = 0;
    int velocity = 0;
};

struct RackZones {
    RackZoneRange keys, velocity{1, 127}, selector;
    int transpose = 0;
    RackNote route(int pitch, int force, int position) const noexcept;
};

RackZones parseRackZones(const var&);
var describeRackZones(const RackZones&);
RackZones storedRackZones(const te::Plugin*);
void setRackZones(te::Plugin&, const RackZones&);
void registerRackMidiZone(te::Engine&);
}
