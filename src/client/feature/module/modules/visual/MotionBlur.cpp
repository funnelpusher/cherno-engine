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
    SafeRelease(&frame);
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

bool MotionBlur::prepare(ID2D1DeviceContext* ctx, ID2D1Bitmap1* screen) {
    const auto size = screen->GetPixelSize();
    if (trail) {
        const auto old = trail->GetPixelSize();
        if (old.width != size.width || old.height != size.height) clear();
    }
    if (!trail) {
        const auto props =
            D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
                                    D2D1::PixelFormat(DXGI_FORMAT_R16G16B16A16_FLOAT, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(ctx->CreateBitmap(size, nullptr, 0, props, &trail))) {
            trail = nullptr;
            return false;
        }
        filled = false;
    }
    // Ignoring alpha keeps the picture solid. Fall back to the screen's own format if the copy is not allowed.
    for (const auto alpha : { D2D1_ALPHA_MODE_IGNORE, screen->GetPixelFormat().alphaMode }) {
        if (!frame) {
            const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                                       D2D1::PixelFormat(screen->GetPixelFormat().format, alpha));
            if (FAILED(ctx->CreateBitmap(size, nullptr, 0, props, &frame))) {
                frame = nullptr;
                continue;
            }
        }
        if (SUCCEEDED(frame->CopyFromBitmap(nullptr, screen, nullptr))) return true;
        SafeRelease(&frame);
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
    auto* screen = Latite::getRenderer().getBitmap();
    if (!screen) return;
    ctx->Flush();
    if (!prepare(ctx, screen)) return;

    const auto now = std::chrono::steady_clock::now();
    const float passed = std::chrono::duration<float, std::milli>(now - updated).count();
    updated = now;
    if (passed > 250.f) filled = false;
    // Even out small hitches between frames, so the trail does not flicker in length
    step = filled ? step + (std::clamp(passed, 0.5f, 50.f) - step) * 0.15f : std::clamp(passed, 0.5f, 50.f);

    // How long the trail lasts: about 12 ms at the lowest setting and 190 ms at the highest
    const float share = std::clamp(std::get<FloatValue>(amount).value / 100.f, 0.f, 1.f);
    const float fade = 12.f + 178.f * share * share;
    const float fresh = filled ? 1.f - std::exp(-step / fade) : 1.f;

    const auto size = Latite::getRenderer().getScreenSize();
    const auto area = D2D1::RectF(0.f, 0.f, size.width, size.height);
    ID2D1Image* before = nullptr;
    ctx->GetTarget(&before);
    ctx->SetTarget(trail);
    if (!filled) ctx->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 1.f));
    ctx->DrawBitmap(frame, area, fresh, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    ctx->SetTarget(before);
    SafeRelease(&before);
    ctx->DrawBitmap(trail, area, 1.f, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    filled = true;
}
