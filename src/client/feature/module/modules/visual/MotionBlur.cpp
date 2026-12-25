#include "pch.h"
#include "MotionBlur.h"
#include "client/render/Renderer.h"
#include "client/Latite.h"

#include "client/event/events/RendererInitEvent.h"

MotionBlur::MotionBlur()
    : Module("MotionBlur", LocalizeString::get("client.module.motionBlur.name"),
             LocalizeString::get("client.module.motionBlur.desc"), GAME) {
    addSliderSetting("amount", L"Amount %", L"Higher leaves a longer trail", amount, FloatValue(5.f), FloatValue(100.f),
                     FloatValue(5.f));

    listen<RendererCleanupEvent>(&MotionBlur::onCleanup, true);
    listen<RenderOverlayEvent>(&MotionBlur::onRenderOverlay, true, 100);
    listen<RendererInitEvent>(&MotionBlur::onRendererInit, true);
}

void MotionBlur::clear() {
    SafeRelease(&trail);
    filled = false;
}

// The render thread owns the bitmap, so turning the module on or off only drops what is in it
void MotionBlur::onEnable() {
    filled = false;
}

void MotionBlur::onDisable() {
    filled = false;
}

void MotionBlur::onCleanup(Event&) {
    clear();
}

void MotionBlur::onRendererInit(Event&) {
    clear();
}

bool MotionBlur::copyScreen(ID2D1DeviceContext* ctx) {
    auto* screen = Latite::getRenderer().getBitmap();
    if (!screen) return false;
    const auto size = screen->GetPixelSize();
    if (trail) {
        const auto old = trail->GetPixelSize();
        if (old.width != size.width || old.height != size.height) clear();
    }
    // The blend drawn just now has to reach the screen before it is copied, or the trail never builds up
    ctx->Flush();
    // Ignoring alpha keeps the picture solid. Fall back to the screen's own format if the copy is not allowed.
    for (const auto alpha : { D2D1_ALPHA_MODE_IGNORE, screen->GetPixelFormat().alphaMode }) {
        if (!trail) {
            const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                                       D2D1::PixelFormat(screen->GetPixelFormat().format, alpha));
            if (FAILED(ctx->CreateBitmap(size, nullptr, 0, props, &trail))) {
                trail = nullptr;
                continue;
            }
        }
        if (SUCCEEDED(trail->CopyFromBitmap(nullptr, screen, nullptr))) return true;
        clear();
    }
    return false;
}

void MotionBlur::onRenderOverlay(Event& genericEv) {
    auto* client = SDK::ClientInstance::get();
    if (!isEnabled() || !client || !client->minecraft || !client->minecraft->getLevel() || !client->getLocalPlayer() ||
        !client->minecraftGame->isCursorGrabbed()) {
        filled = false;
        return;
    }

    auto* ctx = reinterpret_cast<RenderOverlayEvent&>(genericEv).getDeviceContext();
    const auto now = std::chrono::steady_clock::now();
    const float passed = std::chrono::duration<float, std::milli>(now - updated).count();
    if (passed > 250.f) filled = false;

    // How long the trail lasts: about 10 ms at the lowest setting and 160 ms at the highest
    const float share = std::clamp(std::get<FloatValue>(amount).value / 100.f, 0.f, 1.f);
    const float fade = 10.f + 150.f * share * share;
    // At very high frame rates the trail is redrawn each frame but refreshed about 120 times a second. That keeps
    // small color steps from rounding away and leaving ghosts.
    const bool refresh = !filled || passed >= 8.f;
    if (filled) {
        const float keep = std::min(std::exp(-std::max(passed, 1.f) / fade), 0.95f);
        const auto size = Latite::getRenderer().getScreenSize();
        const auto area = D2D1::RectF(0.f, 0.f, size.width, size.height);
        ctx->DrawBitmap(trail, &area, keep);
    }
    if (refresh) {
        filled = copyScreen(ctx);
        updated = now;
    }
}
