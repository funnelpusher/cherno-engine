#pragma once
#include "client/event/Event.h"
#include "util/Crypto.h"

class WeatherEvent : public Event {
public:
    static const uint32_t hash = TOHASH(WeatherEvent);

    WeatherEvent() {}

    void setShowWeather(bool showWeather) { this->showWeather = showWeather; }

    bool shouldShowWeather() { return showWeather; }

    void setLevels(float rain, float thunder) { levels = { rain, thunder }; }
    std::optional<std::pair<float, float>> getLevels() { return levels; }

protected:
    bool showWeather = true;
    std::optional<std::pair<float, float>> levels;
};
