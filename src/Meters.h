#pragma once
#include "Session.h"

namespace afm {
class Meters {
public:
    var sample(Session&, bool playing);
private:
    struct Subscription {
        explicit Subscription(te::LevelMeasurer&);
        ~Subscription();
        juce::WeakReference<te::LevelMeasurer> measurer;
        te::LevelMeasurer::Client client;
        var read(bool playing);
    };
    std::map<String, std::unique_ptr<Subscription>> tracks;
    std::unique_ptr<Subscription> master;
};
}
