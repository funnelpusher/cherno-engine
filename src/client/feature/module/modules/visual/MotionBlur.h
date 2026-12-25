#pragma once
#include "client/event/Eventing.h"
#include "client/event/events/RenderOverlayEvent.h"
#include "client/event/events/RendererCleanupEvent.h"
#include "../../Module.h"
#include <chrono>

// Keeps a trail of earlier frames that fades by time, so it looks the same at any frame rate.
class MotionBlur : public Module {
public:
    MotionBlur();
    ~MotionBlur() = default;

    void onEnable() override;
    void onDisable() override;

    void onRenderOverlay(Event& genericEv);
    void onCleanup(Event& genericEv);
    void onRendererInit(Event& genericEv);

private:
    void clear();
    bool copyScreen(ID2D1DeviceContext* ctx);

    ID2D1Bitmap1* trail = nullptr;
    bool filled = false;
    std::chrono::steady_clock::time_point updated {};
    ValueType amount = FloatValue(50.f);
};
