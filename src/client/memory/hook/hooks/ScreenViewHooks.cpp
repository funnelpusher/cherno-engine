#include "pch.h"
#include "ScreenViewHooks.h"
#include "PacketHooks.h"
#include "client/event/Eventing.h"
#include "client/event/events/RenderLayerEvent.h"
#include "client/event/events/RenderGameEvent.h"
#include "mc/common/client/gui/controls/VisualTree.h"
#include "mc/common/client/gui/controls/UIControl.h"
#include "../Hooks.h"
#include <client/script/PluginManager.h>
#include "client/misc/ChernoLink.h"

namespace {
    std::shared_ptr<Hook> setupAndRenderHook;
}

namespace {
    // Moves the crosshair that is part of the HUD off the screen, and puts it back afterwards
    void moveCrosshair(SDK::UIControl* root, bool hide) {
        static const Vec2 away { -9999.f, -9999.f };
        static Vec2 home {};
        static bool moved = false;
        if (!hide && !moved) return;
        auto* cursor = root->findFirstDescendantWithName("cursor_renderer");
        if (!cursor) cursor = root->findFirstDescendantWithName("cursor");
        if (!cursor) return;
        if (hide && !(cursor->position == away)) {
            home = cursor->position;
            cursor->position = away;
            moved = true;
        } else if (!hide) {
            if (cursor->position == away) cursor->position = home;
            moved = false;
        }
    }
}

void __fastcall ScreenViewHooks::setupAndRender(SDK::ScreenView* view, void* ctx) {
    if (auto* root = view->visualTree->rootControl) {
        const bool hide = ChernoLink::get().hidesCrosshair();
        if (hide && root->name == "hud_crosshair_screen") return;
        if (root->name == "hud_screen") moveCrosshair(root, hide);
    }
    setupAndRenderHook->oFunc<decltype(&setupAndRender)>()(view, ctx);
    RenderLayerEvent ev { view, reinterpret_cast<SDK::MinecraftUIRenderContext*>(ctx) };
    Eventing::get().dispatch(ev);

    if (view->visualTree->rootControl->name == "debug_screen") {
        PluginManager::Event ev { L"render2d", {}, false };
        Latite::getPluginManager().dispatchEvent(ev);
    }

    static bool hasInitPacketSender = false;
    if (!hasInitPacketSender) {
        if (SDK::ClientInstance::get()->getLocalPlayer()) {
            Latite::getHooks().get<PacketHooks>().initPacketSender(
                SDK::ClientInstance::get()->getLocalPlayer()->packetSender);
            hasInitPacketSender = true;
        }
    }

    RenderGameEvent evt {};
    Eventing::get().dispatch(evt);
}

ScreenViewHooks::ScreenViewHooks()
    : HookGroup("ScreenView") {
    setupAndRenderHook =
        addHook(Signatures::ScreenView_setupAndRender.result, setupAndRender, "ScreenView::setupAndRender");
}
