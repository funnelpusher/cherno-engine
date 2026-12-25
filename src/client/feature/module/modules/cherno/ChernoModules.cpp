#include "pch.h"
#include "ChernoModules.h"

#include <algorithm>
#include <cmath>

#include <Psapi.h>

#include "client/event/events/AfterMoveEvent.h"
#include "client/event/events/ChatMessageEvent.h"
#include "client/event/events/ClickEvent.h"
#include "client/Latite.h"
#include "client/event/events/GammaEvent.h"
#include "client/event/events/GetTimeEvent.h"
#include "client/event/events/KeyUpdateEvent.h"
#include "client/event/events/PerspectiveEvent.h"
#include "client/event/events/RenderLayerEvent.h"
#include "client/event/events/RenderLevelEvent.h"
#include "client/event/events/SendPacketEvent.h"
#include "client/event/events/SensitivityEvent.h"
#include "client/event/events/TickEvent.h"
#include "client/event/events/UpdateEvent.h"
#include "client/event/events/WeatherEvent.h"
#include "mc/common/client/gui/controls/UIControl.h"
#include "mc/common/client/gui/controls/VisualTree.h"
#include "mc/common/client/input/ClientInputHandler.h"
#include "mc/common/client/renderer/game/CameraComponent.h"
#include "mc/common/entity/component/ActorEquipmentComponent.h"
#include "mc/common/network/packet/CommandRequestPacket.h"
#include "mc/common/world/level/BlockSource.h"
#include "mc/common/world/level/HitResult.h"
#include "mc/common/world/level/Level.h"
#include "mc/common/world/level/block/Block.h"
#include "mc/common/world/level/block/BlockLegacy.h"
#include "util/DrawUtil3D.h"
#include "util/WorldToScreen.h"

namespace {
    using Clock = std::chrono::steady_clock;

    // Bedrock actor flag numbers
    constexpr int flagSneaking = 1;
    constexpr int flagRiding = 2;
    constexpr int flagSprinting = 3;
    constexpr int flagGliding = 32;
    constexpr int flagSwimming = 56;

    SDK::LocalPlayer* player() {
        auto* client = SDK::ClientInstance::get();
        return client ? client->getLocalPlayer() : nullptr;
    }

    SDK::Inventory* inventory() {
        auto* p = player();
        return p && p->supplies ? p->supplies->inventory : nullptr;
    }

    SDK::Item* itemOf(SDK::ItemStack* stack) {
        return stack && stack->item && stack->itemCount > 0 ? *stack->item : nullptr;
    }

    SDK::ItemStack* heldStack() {
        auto* inv = inventory();
        if (!inv) return nullptr;
        const int slot = player()->supplies->selectedSlot;
        return slot >= 0 && slot < 9 ? inv->getItem(slot) : nullptr;
    }

    SDK::ItemStack* offhandStack() {
        auto* p = player();
        auto* gear = p ? p->tryGetComponent<SDK::ActorEquipmentComponent>() : nullptr;
        return gear && gear->handContainer ? gear->handContainer->getItem(1) : nullptr;
    }

    int countOf(std::string_view id) {
        auto* inv = inventory();
        if (!inv) return 0;
        int n = 0;
        for (int i = 0; i < 36; i++) {
            auto* stack = inv->getItem(i);
            if (auto* item = itemOf(stack); item && item->id.getString() == id) n += stack->itemCount;
        }
        return n;
    }

    // "iron_ingot" -> "Iron Ingot"
    std::wstring pretty(std::string s) {
        bool up = true;
        for (auto& c : s) {
            if (c == '_' || c == '.') c = ' ';
            if (up && c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
            up = c == ' ';
        }
        return util::StrToWStr(s);
    }

    bool isBow(std::string const& id) { return id == "bow" || id == "crossbow" || id == "trident"; }

    // How far a bow is drawn, from 0 to 1
    float bowDraw() {
        auto* p = player();
        auto* stack = heldStack();
        auto* item = itemOf(stack);
        if (!p || !item || !isBow(item->id.getString())) return 0.f;
        const int left = p->getItemUseDuration();
        if (left <= 0) return 0.f;
        return std::clamp(static_cast<float>(item->getMaxUseDuration(stack) - left) / 20.f, 0.05f, 1.f);
    }

    // Changes the view angle for the next frame. fov 1.2 means 20% wider.
    void scaleFov(RenderLevelEvent& ev, float fov) {
        auto* level = ev.getLevelRenderer();
        auto* lrp = level ? level->getLevelRendererPlayer() : nullptr;
        if (!lrp) return;
        float& fx = lrp->getFovX();
        float& fy = lrp->getFovY();
        if (!(fy > 0.05f) || !(fx > 0.05f)) return;
        // These hold 1 / tan(fov / 2)
        const float half = std::min(std::atan(1.f / fy) * fov, 1.35f);
        const float ratio = (1.f / std::tan(half)) / fy;
        fx *= ratio;
        fy *= ratio;
    }

    std::vector<std::string> splitList(std::wstring const& text) {
        std::vector<std::string> out;
        std::stringstream list(util::WStrToStr(text));
        for (std::string one; std::getline(list, one, ',');) {
            const auto a = one.find_first_not_of(' ');
            if (a != std::string::npos) out.push_back(one.substr(a, one.find_last_not_of(' ') - a + 1));
        }
        return out;
    }

    std::string lower(std::string s) {
        for (auto& ch : s)
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + 32);
        return s;
    }

    struct Food {
        int hunger;
        float saturation;
    };
    const std::map<std::string, Food, std::less<>> foods = {
        { "apple", { 4, 2.4f } },
        { "golden_apple", { 4, 9.6f } },
        { "enchanted_golden_apple", { 4, 9.6f } },
        { "bread", { 5, 6.f } },
        { "cooked_beef", { 8, 12.8f } },
        { "beef", { 3, 1.8f } },
        { "cooked_porkchop", { 8, 12.8f } },
        { "porkchop", { 3, 1.8f } },
        { "cooked_chicken", { 6, 7.2f } },
        { "chicken", { 2, 1.2f } },
        { "cooked_mutton", { 6, 9.6f } },
        { "mutton", { 2, 1.2f } },
        { "cooked_rabbit", { 5, 6.f } },
        { "rabbit", { 3, 1.8f } },
        { "cooked_cod", { 5, 6.f } },
        { "cooked_salmon", { 6, 9.6f } },
        { "baked_potato", { 5, 6.f } },
        { "potato", { 1, 0.6f } },
        { "carrot", { 3, 3.6f } },
        { "golden_carrot", { 6, 14.4f } },
        { "beetroot", { 1, 1.2f } },
        { "cookie", { 2, 0.4f } },
        { "melon_slice", { 2, 1.2f } },
        { "pumpkin_pie", { 8, 4.8f } },
        { "sweet_berries", { 2, 0.4f } },
        { "glow_berries", { 2, 0.4f } },
        { "dried_kelp", { 1, 0.6f } },
        { "mushroom_stew", { 6, 7.2f } },
        { "beetroot_soup", { 6, 7.2f } },
        { "rabbit_stew", { 10, 12.f } },
        { "honey_bottle", { 6, 1.2f } },
        { "rotten_flesh", { 4, 0.8f } },
    };

    struct Sound {
        std::string text;
        Clock::time_point time;
    };
    std::mutex soundLock;
    std::deque<Sound> sounds;
}

IconCounter::IconCounter(std::string const& name, std::wstring const& title, std::wstring const& desc,
                         std::string itemId, std::string texture, std::wstring label)
    : HUDModule(name, title, desc, HUD)
    , itemId(std::move(itemId))
    , texture(std::move(texture))
    , label(std::move(label)) {
    style.addEntry(EnumEntry { 0, std::wstring(L"Icon and number") });
    style.addEntry(EnumEntry { 1, std::wstring(L"Text and number") });
    style.addEntry(EnumEntry { 2, std::wstring(L"Icon, number and text") });
    addEnumSetting("style", L"Show", L"", style);
    addSetting("showEmpty", L"Show when you have none", L"", showEmpty);
    addSetting("textColor", L"Text color", L"", textColor);
}

void IconCounter::render(DrawUtil& generic, bool, bool inEditor) {
    constexpr float height = 40.f;
    rect.bottom = rect.top + height;
    if (!generic.isMinecraft() || !inventory()) return;
    auto& dc = reinterpret_cast<MCDrawUtil&>(generic);

    int n = countOf(itemId);
    if (auto* item = itemOf(offhandStack()); item && item->id.getString() == itemId) n += offhandStack()->itemCount;
    if (!inEditor && ((!n && !std::get<BoolValue>(showEmpty)) || !wanted())) return;

    float x = 0.f;
    if (style.getSelectedKey() != 1) {
        SDK::TexturePtr image {};
        dc.renderCtx->getTexture(&image, SDK::ResourceLocation(texture.c_str(), 0), false);
        dc.drawImage(image, { 0.f, 0.f }, { height, height }, d2d::Colors::WHITE);
        x = height + 6.f;
    }
    std::wstring text = std::to_wstring(n);
    if (style.getSelectedKey() != 0) text += L" " + label;
    const auto size = dc.getTextSize(text, Renderer::FontSelection::PrimaryRegular, 28.f);
    dc.drawText({ x, 0.f, x + size.x + 4.f, height }, text, std::get<ColorValue>(textColor).getMainColor(),
                Renderer::FontSelection::PrimaryRegular, 28.f, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    rect.right = rect.left + x + size.x + 4.f;
}

ArrowCounter::ArrowCounter()
    : IconCounter("ArrowCounter", L"Arrow Counter", L"Shows how many arrows you have.", "arrow",
                  "textures/items/arrow", L"arrows") {
    addSetting("onlyWithBow", L"Only when holding a bow", L"", onlyWithBow);
}

bool ArrowCounter::wanted() {
    if (!std::get<BoolValue>(onlyWithBow)) return true;
    auto* item = itemOf(heldStack());
    return item && isBow(item->id.getString());
}

TotemCounter::TotemCounter()
    : IconCounter("TotemCounter", L"Totem Counter", L"Shows how many totems you have, counting your offhand.",
                  "totem_of_undying", "textures/items/totem", L"totems") {}

BetterHunger::BetterHunger()
    : TextModule("BetterHunger", L"Better Hunger Bar", L"Shows hunger, saturation and what held food restores.", HUD) {
    addSetting("showSaturation", L"Show saturation", L"", showSaturation);
    addSetting("showFood", L"Show held food", L"", showFood);
}

std::wstringstream BetterHunger::text(bool, bool) {
    std::wstringstream out;
    auto* p = player();
    if (!p) return out;
    out << std::fixed << std::setprecision(0) << p->getHunger().value_or(20.f) << L"/20";
    if (std::get<BoolValue>(showSaturation)) {
        out << L"  Sat " << std::setprecision(1) << p->getSaturation().value_or(0.f);
    }
    if (std::get<BoolValue>(showFood)) {
        if (auto* item = itemOf(heldStack())) {
            if (auto it = foods.find(item->id.getString()); it != foods.end()) {
                out << L"  (+" << it->second.hunger << L", +" << std::setprecision(1) << it->second.saturation << L")";
            }
        }
    }
    return out;
}

BedwarsResources::BedwarsResources()
    : HUDModule("BedwarsResources", L"Bedwars Resource Counter", L"Counts the resources in your inventory.", HUD) {
    addSetting("iron", L"Iron", L"", iron);
    addSetting("gold", L"Gold", L"", gold);
    addSetting("diamond", L"Diamonds", L"", diamond);
    addSetting("emerald", L"Emeralds", L"", emerald);
    addSetting("hideEmpty", L"Hide when you have none", L"", hideEmpty);
    direction.addEntry(EnumEntry { 0, std::wstring(L"Vertical") });
    direction.addEntry(EnumEntry { 1, std::wstring(L"Horizontal") });
    addEnumSetting("direction", L"Direction", L"", direction);
    addSetting("textColor", L"Text color", L"", textColor);
}

void BedwarsResources::render(DrawUtil& generic, bool, bool inEditor) {
    if (!generic.isMinecraft() || !inventory()) return;
    auto& dc = reinterpret_cast<MCDrawUtil&>(generic);

    struct Row {
        ValueType& setting;
        const char* id;
        const char* texture;
    };
    const Row rows[] = { { iron, "iron_ingot", "textures/items/iron_ingot" },
                         { gold, "gold_ingot", "textures/items/gold_ingot" },
                         { diamond, "diamond", "textures/items/diamond" },
                         { emerald, "emerald", "textures/items/emerald" } };

    const bool across = direction.getSelectedKey() == 1;
    Vec2 at { 0.f, 0.f };
    for (auto& row : rows) {
        if (!std::get<BoolValue>(row.setting)) continue;
        const int n = countOf(row.id);
        if (!n && std::get<BoolValue>(hideEmpty) && !inEditor) continue;

        SDK::TexturePtr texture {};
        dc.renderCtx->getTexture(&texture, SDK::ResourceLocation(row.texture, 0), false);
        dc.drawImage(texture, at, { 40.f, 40.f }, d2d::Colors::WHITE);
        dc.drawText({ at.x + 46.f, at.y, at.x + 140.f, at.y + 40.f }, std::to_wstring(n),
                    std::get<ColorValue>(textColor).getMainColor(), Renderer::FontSelection::PrimaryRegular, 28.f,
                    DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        (across ? at.x : at.y) += across ? 112.f : 42.f;
    }
    rect.right = rect.left + (across ? std::max(at.x, 112.f) : 120.f);
    rect.bottom = rect.top + (across ? 40.f : std::max(at.y, 40.f));
}

InventoryHUD::InventoryHUD()
    : HUDModule("InventoryHUD", L"Inventory HUD", L"Shows your inventory on screen.", HUD) {
    look.addEntry(EnumEntry { 0, std::wstring(L"Minecraft slots") });
    look.addEntry(EnumEntry { 1, std::wstring(L"Dark slots") });
    look.addEntry(EnumEntry { 2, std::wstring(L"Plain box") });
    look.addEntry(EnumEntry { 3, std::wstring(L"No background") });
    addEnumSetting("look", L"Background", L"", look);
    direction.addEntry(EnumEntry { 0, std::wstring(L"Horizontal") });
    direction.addEntry(EnumEntry { 1, std::wstring(L"Vertical") });
    addEnumSetting("direction", L"Direction", L"", direction);
    addSliderSetting("opacity", L"Slot opacity %", L"", opacity, FloatValue(10.f), FloatValue(100.f), FloatValue(5.f));
    addSetting("bgColor", L"Plain box color", L"", bgColor);
}

void InventoryHUD::render(DrawUtil& generic, bool, bool) {
    constexpr float cell = 54.f;
    constexpr float pad = 6.f;
    const bool tall = direction.getSelectedKey() == 1;
    const int columns = tall ? 3 : 9;
    const float width = cell * static_cast<float>(columns) + pad * 2.f;
    const float height = cell * static_cast<float>(27 / columns) + pad * 2.f;
    rect.right = rect.left + width;
    rect.bottom = rect.top + height;

    auto* inv = inventory();
    if (!generic.isMinecraft() || !inv) return;
    auto& dc = reinterpret_cast<MCDrawUtil&>(generic);

    auto corner = [&](int i) {
        // Tall mode keeps each inventory row together as a column
        const int col = tall ? i / 9 : i % 9;
        const int row = tall ? i % 9 : i / 9;
        return Vec2 { pad + static_cast<float>(col) * cell, pad + static_cast<float>(row) * cell };
    };

    const int style = look.getSelectedKey();
    const float alpha = std::get<FloatValue>(opacity).value / 100.f;
    if (style == 2) {
        dc.fillRectangle({ 0.f, 0.f, width, height }, std::get<ColorValue>(bgColor).getMainColor());
    } else if (style < 2) {
        const bool dark = style == 1;
        const auto gray = [&](float light, float darkValue) {
            const float v = dark ? darkValue : light;
            return d2d::Color(v, v, v, alpha);
        };
        dc.fillRectangle({ 0.f, 0.f, width, height }, gray(0.776f, 0.10f));
        for (int i = 0; i < 27; i++) {
            const auto at = corner(i);
            // Shadow on the top and left, light on the bottom and right, like a real slot
            dc.fillRectangle({ at.x, at.y, at.x + cell, at.y + cell }, gray(1.f, 0.30f));
            dc.fillRectangle({ at.x, at.y, at.x + cell - 3.f, at.y + cell - 3.f }, gray(0.216f, 0.04f));
            dc.fillRectangle({ at.x + 3.f, at.y + 3.f, at.x + cell - 3.f, at.y + cell - 3.f }, gray(0.545f, 0.16f));
        }
    }
    dc.flush();

    for (int i = 0; i < 27; i++) {
        auto* stack = inv->getItem(i + 9);
        if (!itemOf(stack)) continue;
        const auto at = corner(i);
        const auto rc = dc.drawItem(stack, { at.x + 3.f, at.y + 3.f }, 1.f, 1.f);
        if (stack->itemCount > 1) {
            dc.drawText(rc, std::to_wstring(stack->itemCount), d2d::Colors::WHITE,
                        Renderer::FontSelection::PrimaryRegular, 22.f, DWRITE_TEXT_ALIGNMENT_TRAILING,
                        DWRITE_PARAGRAPH_ALIGNMENT_FAR);
        }
    }
}

ItemTracker::ItemTracker()
    : TextModule("ItemTracker", L"Item Tracker", L"Lists items as you pick them up or lose them.", HUD) {
    addSliderSetting("seconds", L"Seconds on screen", L"", seconds, FloatValue(1.f), FloatValue(15.f), FloatValue(1.f));
    addSetting("showLost", L"Show items you lose", L"", showLost);
    listen<TickEvent>((EventListenerFunc)&ItemTracker::onTick);
}

void ItemTracker::onEnable() {
    std::lock_guard guard(lock);
    primed = false;
    entries.clear();
}

void ItemTracker::onTick(Event&) {
    auto* inv = inventory();
    std::lock_guard guard(lock);
    if (!inv) {
        primed = false;
        return;
    }

    std::map<std::string, int> now;
    for (int i = 0; i < 36; i++) {
        auto* stack = inv->getItem(i);
        if (auto* item = itemOf(stack)) now[item->id.getString()] += stack->itemCount;
    }

    if (primed && now != last) {
        const auto time = Clock::now();
        auto add = [&](std::string const& id, int change) {
            if (!change || (change < 0 && !std::get<BoolValue>(showLost))) return;
            for (auto& e : entries) {
                if (e.id == id && (e.amount > 0) == (change > 0)) {
                    e.amount += change;
                    e.time = time;
                    return;
                }
            }
            entries.push_back({ id, change, time });
            if (entries.size() > 6) entries.pop_front();
        };
        for (auto& [id, n] : now) {
            const auto it = last.find(id);
            add(id, n - (it == last.end() ? 0 : it->second));
        }
        for (auto& [id, n] : last) {
            if (!now.contains(id)) add(id, -n);
        }
    }
    last = std::move(now);
    primed = true;

    const auto keep = std::chrono::duration<float>(std::get<FloatValue>(seconds).value);
    std::erase_if(entries, [&](Entry const& e) {
        return Clock::now() - e.time > keep;
    });
}

std::wstringstream ItemTracker::text(bool, bool inEditor) {
    std::wstringstream out;
    std::lock_guard guard(lock);
    if (entries.empty() && inEditor) out << L"+1 Item";
    bool first = true;
    for (auto& e : entries) {
        if (!first) out << L"\n";
        first = false;
        out << (e.amount > 0 ? L"+" : L"") << e.amount << L" " << pretty(e.id);
    }
    return out;
}

AudioSubtitles::AudioSubtitles()
    : TextModule("AudioSubtitles", L"Audio Subtitles",
                 L"Lists sounds near you. Turn on the game's own subtitles if nothing shows.", HUD) {
    addSliderSetting("seconds", L"Seconds on screen", L"", seconds, FloatValue(1.f), FloatValue(10.f), FloatValue(1.f));
}

void AudioSubtitles::onSound(std::string const& subtitle) {
    if (subtitle.empty() || subtitle.size() > 200) return;
    std::lock_guard guard(soundLock);
    std::erase_if(sounds, [&](Sound const& s) {
        return s.text == subtitle;
    });
    sounds.push_back({ subtitle, Clock::now() });
    if (sounds.size() > 5) sounds.pop_front();
}

std::wstringstream AudioSubtitles::text(bool, bool inEditor) {
    std::wstringstream out;
    const auto keep = std::chrono::duration<float>(std::get<FloatValue>(seconds).value);
    std::lock_guard guard(soundLock);
    std::erase_if(sounds, [&](Sound const& s) {
        return Clock::now() - s.time > keep;
    });
    if (sounds.empty() && inEditor) out << L"Footsteps";
    bool first = true;
    for (auto& s : sounds) {
        if (!first) out << L"\n";
        first = false;
        // The game may pass a translation key such as subtitles.block.chest.open
        const bool isKey = s.text.starts_with("subtitle") && s.text.find(' ') == std::string::npos;
        const auto dot = s.text.find('.');
        out << (isKey && dot != std::string::npos ? pretty(s.text.substr(dot + 1)) : util::StrToWStr(s.text));
    }
    return out;
}

InventoryLock::InventoryLock()
    : Module("InventoryLock", L"Inventory Lock",
             L"Stops the drop key from throwing items in the hotbar slots you lock. Does not cover the inventory "
             L"screen.",
             GAME, nokeybind) {
    addSetting("dropKey", L"Your drop key", L"", dropKey);
    for (size_t i = 0; i < slots.size(); i++) {
        slots[i] = BoolValue(i == 0);
        addSetting("slot" + std::to_string(i + 1), L"Lock slot " + std::to_wstring(i + 1), L"", slots[i]);
    }
    listen<KeyUpdateEvent>((EventListenerFunc)&InventoryLock::onKey);
}

void InventoryLock::onKey(Event& evG) {
    auto& ev = reinterpret_cast<KeyUpdateEvent&>(evG);
    if (!ev.isDown() || ev.getKey() != std::get<KeyValue>(dropKey).value || ev.inUI()) return;
    auto* p = player();
    if (!p || !p->supplies) return;
    const int slot = p->supplies->selectedSlot;
    if (slot >= 0 && slot < 9 && std::get<BoolValue>(slots[static_cast<size_t>(slot)])) ev.setCancelled(true);
}

BowSensitivity::BowSensitivity()
    : Module("BowSensitivity", L"Bow Sensitivity", L"Uses a different sensitivity while you draw a bow.", GAME) {
    addSliderSetting("amount", L"Sensitivity %", L"", amount, FloatValue(10.f), FloatValue(150.f), FloatValue(5.f));
    listen<SensitivityEvent>((EventListenerFunc)&BowSensitivity::onSensitivity);
}

void BowSensitivity::onSensitivity(Event& evG) {
    auto& ev = reinterpret_cast<SensitivityEvent&>(evG);
    if (bowDraw() > 0.f) ev.getValue() *= std::get<FloatValue>(amount).value / 100.f;
}

AutoPerspective::AutoPerspective()
    : Module("AutoPerspective", L"Auto Perspective", L"Switches the camera while you do certain things.", GAME) {
    view.addEntry(EnumEntry { 0, std::wstring(L"Behind you") });
    view.addEntry(EnumEntry { 1, std::wstring(L"In front of you") });
    addEnumSetting("view", L"Camera", L"", view);
    addSetting("gliding", L"While gliding", L"", gliding);
    addSetting("swimming", L"While swimming", L"", swimming);
    addSetting("riding", L"While riding", L"", riding);
    addSetting("sneaking", L"While sneaking", L"", sneaking);
    listen<TickEvent>((EventListenerFunc)&AutoPerspective::onTick);
    listen<PerspectiveEvent>((EventListenerFunc)&AutoPerspective::onPerspective);
}

void AutoPerspective::onTick(Event&) {
    auto* p = player();
    active = p && ((std::get<BoolValue>(gliding) && p->getStatusFlag(flagGliding)) ||
                   (std::get<BoolValue>(swimming) && p->getStatusFlag(flagSwimming)) ||
                   (std::get<BoolValue>(riding) && p->getStatusFlag(flagRiding)) ||
                   (std::get<BoolValue>(sneaking) && p->getStatusFlag(flagSneaking)));
}

void AutoPerspective::onPerspective(Event& evG) {
    auto& ev = reinterpret_cast<PerspectiveEvent&>(evG);
    if (active && ev.getView() == 0) ev.getView() = view.getSelectedKey() == 0 ? 1 : 2;
}

JavaDynamicFOV::JavaDynamicFOV()
    : Module("JavaDynamicFOV", L"Java Dynamic FOV",
             L"Widens your view when you sprint and narrows it when you draw a bow, like Java. Turn off the game's own "
             L"gameplay FOV option first.",
             GAME) {
    addSliderSetting("strength", L"Strength %", L"", strength, FloatValue(10.f), FloatValue(200.f), FloatValue(10.f));
    addSetting("bowZoom", L"Zoom when drawing a bow", L"", bowZoom);
    listen<TickEvent>((EventListenerFunc)&JavaDynamicFOV::onTick);
    listen<RenderLevelEvent>((EventListenerFunc)&JavaDynamicFOV::onRenderLevel);
}

void JavaDynamicFOV::onTick(Event&) {
    float fov = 1.f;
    if (auto* p = player()) {
        if (p->getStatusFlag(flagSprinting)) fov *= 1.15f;
        if (std::get<BoolValue>(bowZoom)) {
            const float d = bowDraw();
            fov *= 1.f - d * d * 0.15f;
        }
    }
    target = 1.f + (fov - 1.f) * std::get<FloatValue>(strength).value / 100.f;
}

void JavaDynamicFOV::onRenderLevel(Event& evG) {
    auto& ev = reinterpret_cast<RenderLevelEvent&>(evG);
    const auto now = Clock::now();
    const float dt = std::clamp(std::chrono::duration<float>(now - lastFrame).count(), 0.f, 0.1f);
    lastFrame = now;
    current += (target - current) * (1.f - std::exp(-dt * 14.f)); // Java closes half the gap each tick
    if (std::abs(current - 1.f) < 0.001f) return;

    scaleFov(ev, current);
}

ActionConfirmation::ActionConfirmation()
    : Module("ActionConfirmation", L"Action Confirmation",
             L"Makes you send commands such as /hub twice, so you do not leave a match by accident.", GAME) {
    addSetting("commands", L"Commands to confirm", L"Separate them with commas", commands);
    addSliderSetting("seconds", L"Seconds to confirm", L"", seconds, FloatValue(2.f), FloatValue(15.f),
                     FloatValue(1.f));
    listen<SendPacketEvent>((EventListenerFunc)&ActionConfirmation::onPacket);
}

void ActionConfirmation::onPacket(Event& evG) {
    auto& ev = reinterpret_cast<SendPacketEvent&>(evG);
    if (ev.getPacket()->getID() != SDK::PacketID::COMMAND_REQUEST) return;
    std::string cmd = reinterpret_cast<SDK::CommandRequestPacket*>(ev.getPacket())->command;
    while (!cmd.empty() && cmd.back() == ' ')
        cmd.pop_back();

    bool listed = false;
    std::stringstream list(util::WStrToStr(std::get<TextValue>(commands).str));
    for (std::string one; std::getline(list, one, ',');) {
        std::erase(one, ' ');
        if (!one.empty() && one == cmd) listed = true;
    }
    if (!listed) return;

    const auto now = Clock::now();
    if (pending == cmd &&
        now - pendingAt < std::chrono::duration<float>(std::get<FloatValue>(seconds).value)) {
        pending.clear();
        return;
    }
    pending = cmd;
    pendingAt = now;
    ev.setCancelled(true);
    Latite::getClientMessageQueue().push(std::string("Send " + cmd + " again to confirm."));
}

ChatTweaks::ChatTweaks()
    : Module("ChatTweaks", L"Chat Tweaks", L"Cleans up chat: hides repeats and words you pick, and pings you by name.",
             GAME) {
    addSetting("hideRepeats", L"Hide repeated messages", L"", hideRepeats);
    addSliderSetting("repeatSeconds", L"Repeat window (seconds)", L"", repeatSeconds, FloatValue(1.f), FloatValue(60.f),
                     FloatValue(1.f), "hideRepeats"_istrue);
    addSetting("hideWords", L"Hide messages with", L"Separate words with commas", hideWords);
    addSetting("mentionSound", L"Sound when someone says your name", L"", mentionSound);
    listen<ChatMessageEvent>((EventListenerFunc)&ChatTweaks::onMessage);
}

void ChatTweaks::onMessage(Event& evG) {
    auto& ev = reinterpret_cast<ChatMessageEvent&>(evG);
    const std::string msg = ev.getMessage();
    const auto now = Clock::now();
    auto* client = SDK::ClientInstance::get();
    // The game expects a previous message to exist when one is hidden
    const bool canHide = client && client->getGuiData() && !client->getGuiData()->messages.empty();
    const auto low = lower(msg);

    if (canHide) {
        for (auto& word : splitList(std::get<TextValue>(hideWords).str)) {
            if (low.find(lower(word)) != std::string::npos) {
                ev.setCancelled(true);
                return;
            }
        }
    }

    if (std::get<BoolValue>(hideRepeats)) {
        const auto window = std::chrono::duration<float>(std::get<FloatValue>(repeatSeconds).value);
        std::erase_if(seen, [&](auto const& s) {
            return now - s.second > window;
        });
        const bool repeat = seen.contains(msg);
        seen[msg] = now;
        if (repeat && canHide) {
            ev.setCancelled(true);
            return;
        }
    }

    if (std::get<BoolValue>(mentionSound)) {
        if (auto* p = player()) {
            const std::string name = lower(p->playerName);
            const auto at = name.size() > 2 ? low.find(name) : std::string::npos;
            // Skip your own messages, which start with your name
            if (at != std::string::npos && at > 24) util::PlaySoundUI("random.orb", 0.6f);
        }
    }
}

BetterTooltips::BetterTooltips()
    : TextModule("BetterTooltips", L"Better Tooltips", L"Shows details about the item you are holding.", HUD) {
    addSetting("showDurability", L"Show durability", L"", showDurability);
    addSetting("showId", L"Show item ID", L"", showId);
    listen<TickEvent>((EventListenerFunc)&BetterTooltips::onTick);
}

void BetterTooltips::onTick(Event&) {
    std::wstringstream out;
    auto* stack = heldStack();
    if (auto* item = itemOf(stack)) {
        const auto name = stack->getHoverName();
        const auto id = item->id.getString();
        out << (name.empty() ? pretty(id) : util::StrToWStr(name));
        if (stack->itemCount > 1) out << L" x" << static_cast<int>(stack->itemCount);
        if (std::get<BoolValue>(showDurability)) {
            if (const int max = item->getMaxDamage(); max > 0) {
                const int left = max - stack->getDamageValue();
                out << L"\nDurability " << left << L"/" << max << L" (" << left * 100 / max << L"%)";
            }
        }
        if (std::get<BoolValue>(showId)) out << L"\n" << util::StrToWStr(id);
    }
    std::lock_guard guard(lock);
    current = out.str();
}

std::wstringstream BetterTooltips::text(bool, bool inEditor) {
    std::wstringstream out;
    std::lock_guard guard(lock);
    out << (current.empty() && inEditor ? L"Held item" : current);
    return out;
}

BetterThirdPerson::BetterThirdPerson()
    : Module("BetterThirdPerson", L"Better Third Person",
             L"Widens or narrows your view only in third person, so the camera looks farther away or closer.", GAME) {
    addSliderSetting("amount", L"View width %", L"", amount, FloatValue(60.f), FloatValue(160.f), FloatValue(5.f));
    listen<PerspectiveEvent>((EventListenerFunc)&BetterThirdPerson::onPerspective, false, -10);
    listen<RenderLevelEvent>((EventListenerFunc)&BetterThirdPerson::onRenderLevel);
}

void BetterThirdPerson::onPerspective(Event& evG) {
    thirdPerson = reinterpret_cast<PerspectiveEvent&>(evG).getView() != 0;
}

void BetterThirdPerson::onRenderLevel(Event& evG) {
    if (thirdPerson) scaleFov(reinterpret_cast<RenderLevelEvent&>(evG), std::get<FloatValue>(amount).value / 100.f);
}

TimeChanger::TimeChanger()
    : Module("TimeChanger", L"Time Changer", L"Changes the time of day that you see. Nobody else sees it.", GAME) {
    for (auto* name : { L"Pick an hour", L"Sunrise", L"Noon", L"Sunset", L"Midnight" })
        preset.addEntry(EnumEntry { 0, std::wstring(name) });
    addEnumSetting("preset", L"Time", L"", preset);
    addSliderSetting("hour", L"Hour (0 to 24)", L"", hour, FloatValue(0.f), FloatValue(24.f), FloatValue(0.25f),
                     Setting::Condition("preset", Setting::Condition::EQUALS, { 0 }));
    listen<GetTimeEvent>((EventListenerFunc)&TimeChanger::onTime);
}

void TimeChanger::onTime(Event& evG) {
    constexpr float presets[] = { 0.f, 6.f, 12.f, 18.f, 0.f };
    const int p = preset.getSelectedKey();
    const float h = p > 0 && p < 5 ? presets[p] : std::get<FloatValue>(hour).value;
    // The game uses 0 for noon and 0.5 for midnight
    reinterpret_cast<GetTimeEvent&>(evG).setTime(std::fmod((h - 12.f) / 24.f + 1.f, 1.f));
}

WeatherChanger::WeatherChanger()
    : Module("WeatherChanger", L"Weather Changer", L"Changes the weather that you see. Nobody else sees it.", GAME) {
    for (auto* name : { L"Clear", L"Rain or snow", L"Thunderstorm" })
        kind.addEntry(EnumEntry { 0, std::wstring(name) });
    std::get<EnumValue>(*kind.getValue()).val = 1;
    addEnumSetting("kind", L"Weather", L"", kind);
    addSliderSetting("intensity", L"Intensity %", L"", intensity, FloatValue(5.f), FloatValue(100.f), FloatValue(5.f),
                     Setting::Condition("kind", Setting::Condition::NOT, { 0 }));
    listen<WeatherEvent>((EventListenerFunc)&WeatherChanger::onWeather);
}

void WeatherChanger::onWeather(Event& evG) {
    const int k = kind.getSelectedKey();
    const float level = k ? std::get<FloatValue>(intensity).value / 100.f : 0.f;
    reinterpret_cast<WeatherEvent&>(evG).setLevels(level, k == 2 ? level : 0.f);
}

DoubleClickPrevent::DoubleClickPrevent()
    : Module("DoubleClickPrevent", L"Double Click Prevent",
             L"Throws away clicks that come too fast after the last one, so a worn mouse or drag clicking does not "
             L"send extra clicks.",
             GAME, nokeybind) {
    addSliderSetting("gap", L"Smallest gap (ms)", L"", gap, FloatValue(20.f), FloatValue(120.f), FloatValue(5.f));
    addSetting("left", L"Left click", L"", left);
    addSetting("right", L"Right click", L"", right);
    listen<ClickEvent>((EventListenerFunc)&DoubleClickPrevent::onClick, false, 100);
}

void DoubleClickPrevent::onClick(Event& evG) {
    auto& ev = reinterpret_cast<ClickEvent&>(evG);
    const int b = ev.getMouseButton();
    if (b != 1 && b != 2) return;
    const auto i = static_cast<size_t>(b);

    if (!ev.isDown()) {
        // The release of a click that was thrown away has to go too
        if (dropped[i]) ev.setCancelled(true);
        dropped[i] = false;
        return;
    }
    dropped[i] = false;
    if (!std::get<BoolValue>(b == 1 ? left : right)) return;
    auto* client = SDK::ClientInstance::get();
    if (!client || !client->minecraftGame || !client->minecraftGame->isCursorGrabbed()) return;

    const auto now = Clock::now();
    if (now - last[i] < std::chrono::duration<float, std::milli>(std::get<FloatValue>(gap).value)) {
        dropped[i] = true;
        ev.setCancelled(true);
        return;
    }
    last[i] = now;
}

namespace {
    void setBlockPose(float value) {
        auto* p = player();
        if (!p || !Signatures::MolangVariable__findOrAddVariableIndex.result ||
            !Signatures::MolangVariableMap__getOrAddMolangVariable.result)
            return;
        static const std::string name = "variable.cherno_block";
        p->molangVariableMap.setMolangVariable(util::fnv1a_64(name), name.c_str(), value);
    }
}

SwordBlock::SwordBlock()
    : Module("SwordBlock", L"1.8 Sword Block",
             L"Holds your sword in the old blocking pose while you hold right click. Only looks different: it does not "
             L"block damage. Needs the Swing Animations pack.",
             GAME) {
    listen<UpdateEvent>((EventListenerFunc)&SwordBlock::onUpdate);
}

void SwordBlock::onDisable() {
    if (amount != 0.f) setBlockPose(0.f);
    amount = 0.f;
}

void SwordBlock::onUpdate(Event&) {
    auto* client = SDK::ClientInstance::get();
    auto* item = itemOf(heldStack());
    const bool block = item && item->id.getString().ends_with("_sword") && client->minecraftGame &&
                       client->minecraftGame->isCursorGrabbed() && (GetAsyncKeyState(VK_RBUTTON) & 0x8000);
    const float before = amount;
    amount += ((block ? 1.f : 0.f) - amount) * 0.45f;
    if (std::abs(amount - (block ? 1.f : 0.f)) < 0.01f) amount = block ? 1.f : 0.f;
    if (amount != before || amount > 0.f) setBlockPose(amount);
}

ShulkerPreview::ShulkerPreview()
    : TextModule("ShulkerPreview", L"Shulker Preview", L"Lists what is inside the shulker box you are holding.", HUD) {
    addSliderSetting("maxLines", L"Most lines to show", L"", maxLines, FloatValue(3.f), FloatValue(27.f),
                     FloatValue(1.f));
    listen<TickEvent>((EventListenerFunc)&ShulkerPreview::onTick);
}

void ShulkerPreview::onTick(Event&) {
    auto* stack = heldStack();
    auto* item = itemOf(stack);
    const bool box = item && item->id.getString().ends_with("shulker_box");
    const int slot = box ? player()->supplies->selectedSlot : -1;
    void* tag = box ? stack->tag.get() : nullptr;
    // Reading the box is slow, so only do it when it changes, or once a second
    if (slot == lastSlot && tag == lastTag && ++ticks < 20) return;
    ticks = 0;
    lastSlot = slot;
    lastTag = tag;

    std::wstring out;
    if (box) {
        std::vector<std::pair<std::string, int>> found;
        constexpr uint8_t compoundId = 10;
        if (tag && stack->tag->getId() == compoundId) {
            SDK::BasicPrintStream stream {};
            stack->tag->print("", stream);

            // The dump has one value per line, with braces around each item
            struct Frame {
                std::string name;
                int count = 0;
            };
            std::vector<Frame> frames(1);
            std::istringstream lines(stream.mStr);
            for (std::string line; std::getline(lines, line);) {
                const auto last = line.find_last_not_of(" \r\t");
                if (last == std::string::npos) continue;
                line.resize(last + 1);
                if (line.back() == '{') {
                    frames.emplace_back();
                    continue;
                }
                if (line.back() == '}') {
                    if (frames.size() > 1) {
                        const auto f = frames.back();
                        frames.pop_back();
                        if (!f.name.empty() && f.count > 0) found.emplace_back(f.name, f.count);
                    }
                    continue;
                }
                if (const auto at = line.find("minecraft:"); at != std::string::npos) {
                    auto name = line.substr(at + 10);
                    name = name.substr(0, name.find_first_of("\"' ,"));
                    if (frames.back().name.empty()) frames.back().name = name;
                } else if (line.find("Count") != std::string::npos) {
                    const auto digit = line.find_last_not_of("0123456789");
                    if (digit != std::string::npos && digit + 1 < line.size() && line.size() - digit < 5)
                        frames.back().count = std::stoi(line.substr(digit + 1));
                }
            }
        }
        std::vector<std::pair<std::string, int>> total;
        for (auto& [name, n] : found) {
            auto it = std::find_if(total.begin(), total.end(), [&](auto const& t) {
                return t.first == name;
            });
            if (it == total.end())
                total.emplace_back(name, n);
            else
                it->second += n;
        }
        const auto most = static_cast<size_t>(std::get<FloatValue>(maxLines).value);
        for (size_t i = 0; i < total.size() && i < most; i++)
            out += (i ? L"\n" : L"") + std::to_wstring(total[i].second) + L"x " + pretty(total[i].first);
        if (total.size() > most) out += L"\nand " + std::to_wstring(total.size() - most) + L" more";
        if (total.empty()) out = L"Nothing found inside";
    }
    std::lock_guard guard(lock);
    current = std::move(out);
}

std::wstringstream ShulkerPreview::text(bool, bool inEditor) {
    std::wstringstream out;
    std::lock_guard guard(lock);
    out << (current.empty() && inEditor ? L"Shulker box" : current);
    return out;
}

SoupCounter::SoupCounter()
    : IconCounter("SoupCounter", L"Soup Counter", L"Shows how many mushroom stews you have.", "mushroom_stew",
                  "textures/items/mushroom_stew", L"soups") {}

PotionCounter::PotionCounter()
    : IconCounter("PotionCounter", L"Potion Counter", L"Shows how many splash potions you have.", "splash_potion",
                  "textures/items/potion_bottle_splash_heal", L"potions") {}

HandItemCounter::HandItemCounter()
    : TextModule("HandItemCounter", L"Hand Item Counter", L"Counts all of the item you are holding.", HUD) {}

std::wstringstream HandItemCounter::text(bool, bool inEditor) {
    std::wstringstream out;
    if (auto* item = itemOf(heldStack()))
        out << countOf(item->id.getString());
    else if (inEditor)
        out << L"64";
    return out;
}

DayCounter::DayCounter()
    : TextModule("DayCounter", L"Day Counter", L"Shows which day your world is on.", HUD) {}

std::wstringstream DayCounter::text(bool, bool) {
    std::wstringstream out;
    out << L"Day " << worldTime / 24000 + 1;
    return out;
}

MemoryUsage::MemoryUsage()
    : TextModule("MemoryUsage", L"Memory Usage", L"Shows how much memory your PC and Minecraft are using.", HUD) {
    addSetting("showGame", L"Show Minecraft too", L"", showGame);
}

std::wstringstream MemoryUsage::text(bool, bool) {
    if (Clock::now() - checked > std::chrono::seconds(1)) {
        checked = Clock::now();
        std::wstringstream s;
        MEMORYSTATUSEX all {};
        all.dwLength = sizeof(all);
        if (GlobalMemoryStatusEx(&all)) s << L"RAM " << all.dwMemoryLoad << L"%";
        PROCESS_MEMORY_COUNTERS game {};
        if (std::get<BoolValue>(showGame) && K32GetProcessMemoryInfo(GetCurrentProcess(), &game, sizeof(game)))
            s << L"  Game " << game.WorkingSetSize / 1048576 << L" MB";
        current = s.str();
    }
    std::wstringstream out;
    out << current;
    return out;
}

TNTTimer::TNTTimer()
    : TextModule("TNTTimer", L"TNT Timer", L"Counts down lit TNT near you. The time is an estimate from when you first "
                                           L"see it.",
                 HUD) {
    addSliderSetting("fuse", L"Fuse length (seconds)", L"Servers can use a different fuse", fuse, FloatValue(1.f),
                     FloatValue(10.f), FloatValue(0.1f));
    listen<TickEvent>((EventListenerFunc)&TNTTimer::onTick);
}

void TNTTimer::onTick(Event&) {
    constexpr uint32_t primedTnt = 65;
    auto* client = SDK::ClientInstance::get();
    auto* p = player();
    auto* level = client && client->minecraft ? client->minecraft->getLevel() : nullptr;
    std::vector<std::pair<float, float>> found;
    std::map<uint64_t, Clock::time_point> still;
    if (p && level) {
        const auto now = Clock::now();
        const auto me = p->getPos();
        for (auto* actor : level->getRuntimeActorList()) {
            if (!actor || actor->getEntityTypeID() != primedTnt) continue;
            const auto id = actor->getRuntimeID();
            const auto it = seen.find(id);
            const auto since = it == seen.end() ? now : it->second;
            still[id] = since;
            const auto at = actor->getPos();
            const float dx = at.x - me.x, dy = at.y - me.y, dz = at.z - me.z;
            const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            const float left = std::get<FloatValue>(fuse).value - std::chrono::duration<float>(now - since).count();
            if (dist < 48.f) found.emplace_back(dist, std::max(left, 0.f));
        }
    }
    std::sort(found.begin(), found.end());
    if (found.size() > 4) found.resize(4);
    seen = std::move(still);
    std::lock_guard guard(lock);
    nearby = std::move(found);
}

std::wstringstream TNTTimer::text(bool, bool inEditor) {
    std::wstringstream out;
    out << std::fixed << std::setprecision(1);
    std::lock_guard guard(lock);
    if (nearby.empty() && inEditor) out << L"TNT 2.5s";
    for (size_t i = 0; i < nearby.size(); i++)
        out << (i ? L"\n" : L"") << L"TNT " << nearby[i].second << L"s  " << nearby[i].first << L"m";
    return out;
}

NullMovement::NullMovement()
    : Module("NullMovement", L"Null Movement",
             L"When you hold two opposite movement keys, the one you pressed last wins. Some servers do not allow this.",
             GAME) {
    listen<AfterMoveEvent>((EventListenerFunc)&NullMovement::afterMove);
}

void NullMovement::afterMove(Event& evG) {
    auto* handler = reinterpret_cast<AfterMoveEvent&>(evG).getMoveInputHandler();
    if (!handler) return;
    auto& in = handler->rawInputState;
    const bool l = in.left, r = in.right, u = in.up, d = in.down;
    if (l && !left) lastLeft = true;
    if (r && !right) lastLeft = false;
    if (u && !up) lastUp = true;
    if (d && !down) lastUp = false;
    left = l;
    right = r;
    up = u;
    down = d;
    if (l && r) (lastLeft ? in.right = false : in.left = false);
    if (u && d) (lastUp ? in.down = false : in.up = false);
}

CropProtector::CropProtector()
    : Module("CropProtector", L"Crop Protector",
             L"Stops left click from breaking crops. Sneak when you want to break one.", GAME) {
    listen<ClickEvent>((EventListenerFunc)&CropProtector::onClick, false, 50);
}

void CropProtector::onClick(Event& evG) {
    auto& ev = reinterpret_cast<ClickEvent&>(evG);
    if (ev.getMouseButton() != 1 || !ev.isDown()) return;
    auto* client = SDK::ClientInstance::get();
    auto* p = player();
    if (!p || !client->minecraftGame->isCursorGrabbed() || p->getStatusFlag(flagSneaking)) return;
    auto* level = client->minecraft ? client->minecraft->getLevel() : nullptr;
    auto* hit = level ? level->getHitResult() : nullptr;
    if (!hit || hit->hitType != SDK::HitType::BLOCK || !client->getRegion()) return;
    auto* block = client->getRegion()->getBlock(hit->hitBlock);
    auto* type = block ? block->getBlockType() : nullptr;
    if (!type) return;
    const std::string name = type->name.getString();
    for (auto* crop : { "wheat", "carrots", "potatoes", "beetroot", "melon_stem", "pumpkin_stem", "nether_wart",
                        "torchflower_crop", "pitcher_crop", "cocoa", "sweet_berry_bush" }) {
        if (name == crop || name == std::string("minecraft:") + crop) {
            ev.setCancelled(true);
            return;
        }
    }
}

namespace {
    struct BlockLook {
        uint32_t color = 0; // 0 means nothing is drawn, like air
        bool full = false;  // mobs can stand on it
    };

    bool has(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

    BlockLook lookOf(std::string const& id) {
        const auto any = [&](std::initializer_list<std::string_view> parts) {
            return std::any_of(parts.begin(), parts.end(), [&](std::string_view p) {
                return has(id, p);
            });
        };
        if (id.empty() || id == "air" || id == "minecraft:air" || any({ "barrier", "light_block", "structure_void" }))
            return {};
        // Small things you walk through: skip them so the ground shows
        if (any({ "torch", "short_grass", "tall_grass", "tallgrass", "fern", "flower", "sapling", "rail", "button",
                  "lever", "sign", "wire", "tripwire", "ladder", "vine", "dead_bush", "deadbush", "dandelion",
                  "poppy", "tulip", "orchid", "allium", "daisy", "cornflower", "lilac", "peony", "rose_bush" }) &&
            !any({ "flowering", "grass_block", "chorus" }))
            return {};
        const bool thin = any({ "carpet", "slab", "fence", "wall", "door", "pane", "glass", "leaves", "water", "lava",
                                "pressure_plate", "stairs", "snow_layer", "bed", "chest", "anvil" });
        const auto c = [&](uint32_t rgb) {
            return BlockLook { rgb, !thin };
        };
        if (has(id, "water")) return c(0x3F76E4);
        if (has(id, "lava")) return c(0xE8641B);
        if (has(id, "grass_block") || id == "grass" || id == "minecraft:grass") return c(0x6AA84F);
        if (has(id, "leaves")) return c(has(id, "cherry") ? 0xF0B4CD : 0x3F7A32);
        if (any({ "snow", "powder_snow" })) return c(0xF4FAFA);
        if (has(id, "ice")) return c(0x9CC3F5);
        // Colored blocks: wool, concrete, terracotta, glass, beds and so on
        static constexpr std::pair<std::string_view, uint32_t> dyes[] = {
            { "light_blue", 0x3AAFD9 }, { "light_gray", 0x9D9D97 }, { "silver", 0x9D9D97 }, { "white", 0xE9ECEC },
            { "orange", 0xF07613 },     { "magenta", 0xBD44B3 },    { "yellow", 0xF8C627 }, { "lime", 0x70B919 },
            { "pink", 0xED8DAC },       { "gray", 0x3E4447 },       { "cyan", 0x158991 },   { "purple", 0x792AAC },
            { "blue", 0x35399D },       { "brown", 0x724728 },      { "green", 0x546D1B },  { "red", 0xA12722 },
            { "black", 0x141519 },
        };
        for (auto& [name, rgb] : dyes)
            if (id.starts_with(name) || has(id, std::string("minecraft:").append(name))) return c(rgb);
        if (any({ "sandstone", "sand", "end_stone", "end_bricks" })) return c(0xDBD3A0);
        if (has(id, "gravel")) return c(0x847F7E);
        if (any({ "dirt", "farmland", "mud", "podzol", "path" })) return c(0x866043);
        if (has(id, "mycelium")) return c(0x6F6265);
        if (any({ "netherrack", "nether_brick", "nether_wart", "crimson" })) return c(0x6E2A2A);
        if (has(id, "warped")) return c(0x2B7A76);
        if (any({ "obsidian", "bedrock", "deepslate", "blackstone", "basalt" })) return c(0x3B3B44);
        if (has(id, "gold")) return c(0xF6D03D);
        if (has(id, "diamond")) return c(0x62EDE4);
        if (has(id, "emerald")) return c(0x2BD15B);
        if (has(id, "iron")) return c(0xDCDCDC);
        if (has(id, "quartz")) return c(0xECE6DF);
        if (has(id, "terracotta") || has(id, "hardened_clay")) return c(0x985E43);
        if (has(id, "brick")) return c(0x97614F);
        if (any({ "planks", "log", "wood", "oak", "spruce", "birch", "jungle", "acacia", "mangrove", "cherry", "bamboo",
                  "chest", "barrel", "crafting", "ladder", "fence", "door" }))
            return c(has(id, "dark") || has(id, "spruce") ? 0x5B3F24 : has(id, "birch") ? 0xC5B77C : 0x9C7F4E);
        return c(0x7D7D7D);
    }

    BlockLook const& lookAt(SDK::BlockSource* region, int x, int y, int z) {
        static thread_local std::unordered_map<SDK::BlockLegacy*, BlockLook> known;
        static const BlockLook nothing {};
        auto* block = region->getBlock(BlockPos(x, y, z));
        auto* type = block ? block->getBlockType() : nullptr;
        if (!type) return nothing;
        const auto it = known.find(type);
        if (it != known.end()) return it->second;
        if (known.size() > 6000) known.clear();
        return known.emplace(type, lookOf(type->name.getString())).first->second;
    }

    SDK::Level* level() {
        auto* client = SDK::ClientInstance::get();
        return client && client->minecraft ? client->minecraft->getLevel() : nullptr;
    }

    int floorOf(float v) { return static_cast<int>(std::floor(v)); }

    std::wstring plural(int seconds) {
        std::wstringstream s;
        s << seconds / 60 << L":" << std::setw(2) << std::setfill(L'0') << seconds % 60;
        return s.str();
    }

    // Reads the light level through the game's own function. If a game update moved it, this fails instead of crashing.
    bool readLight(SDK::BlockSource* region, BlockPos const& pos, uint8_t* sky, uint8_t* block) {
        alignas(16) uint8_t out[64];
        std::memset(out, 0xFF, sizeof(out));
        __try {
            using Fn = void* (*)(void*, void*, BlockPos const&);
            auto** table = *reinterpret_cast<void***>(region);
            reinterpret_cast<Fn>(table[0x13])(region, out, pos);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
        *sky = out[0];
        *block = out[1];
        return out[0] <= 15 && out[1] <= 15;
    }

    struct Effect {
        int id, ticks, level;
    };

    // Copies active effects out of the game's list. Checks everything it reads, since the layout can change.
    int readEffects(void* component, Effect* out, int most) {
        int n = 0;
        __try {
            auto* begin = *reinterpret_cast<uint8_t**>(component);
            auto* end = *(reinterpret_cast<uint8_t**>(component) + 1);
            const ptrdiff_t bytes = end - begin;
            if (!begin || bytes <= 0 || bytes > 0x4000) return 0;
            for (const int step : { 0x88, 0x80, 0x90, 0x98, 0x78 }) {
                if (bytes % step) continue;
                bool good = true;
                n = 0;
                for (auto* at = begin; at < end; at += step) {
                    const int id = *reinterpret_cast<int*>(at);
                    const int ticks = *reinterpret_cast<int*>(at + 4);
                    const int level = *reinterpret_cast<int*>(at + (step == 0x80 ? 0x14 : 0x20));
                    if (id < 0 || id > 60) {
                        good = false;
                        break;
                    }
                    if (id && n < most) out[n++] = { id, ticks, level >= 0 && level < 256 ? level : 0 };
                }
                if (good) return n;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return 0;
        }
        return 0;
    }

    struct EffectsComponent : IEntityComponent {
        static constexpr uint32_t type_hash = 0xE6A1B550;
        void* list[3];
    };

    std::wstring effectName(int id) {
        static constexpr const wchar_t* names[] = {
            L"",           L"Speed",         L"Slowness",     L"Haste",        L"Mining Fatigue",  L"Strength",
            L"Healing",    L"Harming",       L"Jump Boost",   L"Nausea",       L"Regeneration",    L"Resistance",
            L"Fire Resistance", L"Water Breathing", L"Invisibility", L"Blindness", L"Night Vision", L"Hunger",
            L"Weakness",   L"Poison",        L"Wither",       L"Health Boost", L"Absorption",      L"Saturation",
            L"Levitation", L"Fatal Poison",  L"Conduit Power", L"Slow Falling", L"Bad Omen", L"Hero of the Village",
            L"Darkness",   L"Trial Omen",    L"Wind Charged", L"Weaving",      L"Oozing",          L"Infested",
            L"Raid Omen"
        };
        return id > 0 && id < static_cast<int>(std::size(names)) ? names[id] : L"Effect " + std::to_wstring(id);
    }
}

WorldMinimap::WorldMinimap()
    : HUDModule("Minimap", L"Minimap", L"Shows the ground around you from above. North is up. It does not show players.",
                HUD) {
    addSliderSetting("zoom", L"Zoom", L"Bigger is closer", zoom, FloatValue(2.f), FloatValue(8.f), FloatValue(1.f));
    addSetting("coords", L"Show coordinates", L"", showCoords);
    listen<TickEvent>((EventListenerFunc)&WorldMinimap::onTick);
}

void WorldMinimap::onTick(Event&) {
    auto* p = player();
    auto* region = SDK::ClientInstance::get()->getRegion();
    if (!p || !region || !p->dimension) return;
    const auto pos = p->getPos();
    const int px = floorOf(pos.x), py = floorOf(pos.y), pz = floorOf(pos.z);
    std::lock_guard guard(lock);
    if (lastDimension != p->dimension.get()) {
        lastDimension = p->dimension.get();
        cells.fill({});
    }
    // The Nether has a roof, so look for ground near the player there
    const bool roof = has(p->dimension->dimensionName, "ether");
    const int top = roof ? py + 6 : std::min(py + 70, 319);
    // A few columns each tick, so the map never slows the game down
    for (int n = 0; n < 256; n++, next = (next + 1) % (size * size)) {
        const int x = px - size / 2 + next % size, z = pz - size / 2 + next / size;
        Cell cell { x, z, 0, 0 };
        for (int y = top; y > std::max(py - 60, -65); y--) {
            const auto& look = lookAt(region, x, y, z);
            if (look.color) {
                cell.color = look.color;
                cell.y = y;
                break;
            }
        }
        cells[static_cast<size_t>((z & (size - 1)) * size + (x & (size - 1)))] = cell;
    }
}

void WorldMinimap::render(DrawUtil& dc, bool, bool) {
    constexpr float width = 220.f;
    rect.right = rect.left + width;
    const bool coords = std::get<BoolValue>(showCoords);
    rect.bottom = rect.top + width + (coords ? 28.f : 0.f);
    auto* p = player();
    dc.fillRectangle({ 0.f, 0.f, width, width + (coords ? 28.f : 0.f) }, d2d::Color(0.05f, 0.04f, 0.08f, 0.85f));
    if (!p) return;
    const auto pos = p->getPos();
    const float px = std::get<FloatValue>(zoom).value * 1.2f;
    const int half = std::min(static_cast<int>(width / px / 2.f), size / 2 - 1);
    const int cx = floorOf(pos.x), cz = floorOf(pos.z);
    const float step = width / static_cast<float>(half * 2);
    {
        std::lock_guard guard(lock);
        const auto at = [&](int x, int z) -> Cell const* {
            const auto& c = cells[static_cast<size_t>((z & (size - 1)) * size + (x & (size - 1)))];
            return c.x == x && c.z == z && c.color ? &c : nullptr;
        };
        const auto shade = [&](int x, int z) -> uint32_t {
            const auto* c = at(x, z);
            if (!c) return 0;
            const auto* north = at(x, z - 1);
            const float k = !north || north->y == c->y ? 0.88f : north->y < c->y ? 1.f : 0.72f;
            const auto part = [&](int s) {
                return static_cast<uint32_t>(static_cast<float>(c->color >> s & 255) * k) << s;
            };
            return part(16) | part(8) | part(0) | 0x1000000;
        };
        for (int j = 0; j < half * 2; j++) {
            for (int i = 0; i < half * 2;) {
                const uint32_t color = shade(cx - half + i, cz - half + j);
                int run = 1;
                while (i + run < half * 2 && shade(cx - half + i + run, cz - half + j) == color)
                    run++;
                if (color) {
                    dc.fillRectangle({ static_cast<float>(i) * step, static_cast<float>(j) * step,
                                       static_cast<float>(i + run) * step + 0.5f,
                                       static_cast<float>(j + 1) * step + 0.5f },
                                     d2d::Color(static_cast<float>(color >> 16 & 255) / 255.f,
                                                static_cast<float>(color >> 8 & 255) / 255.f,
                                                static_cast<float>(color & 255) / 255.f, 1.f));
                }
                i += run;
            }
        }
    }
    // The player, with a short line of dots toward where they look
    const float yaw = p->getRot().y * 3.14159265f / 180.f;
    const float mx = width / 2.f, my = width / 2.f;
    for (int i = 0; i < 5; i++) {
        const float d = static_cast<float>(i) * 4.f, r = i ? 2.f : 5.f;
        const float x = mx - std::sin(yaw) * d, y = my + std::cos(yaw) * d;
        dc.fillRectangle({ x - r - 1.f, y - r - 1.f, x + r + 1.f, y + r + 1.f }, d2d::Color(0.f, 0.f, 0.f, 0.8f));
        dc.fillRectangle({ x - r, y - r, x + r, y + r }, d2d::Color(1.f, 1.f, 1.f, 1.f));
    }
    dc.drawText({ 0.f, 2.f, width, 26.f }, L"N", d2d::Color(1.f, 1.f, 1.f, 1.f),
                Renderer::FontSelection::PrimaryRegular, 18.f, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (coords) {
        const auto text =
            std::to_wstring(cx) + L"  " + std::to_wstring(floorOf(pos.y)) + L"  " + std::to_wstring(cz);
        dc.drawText({ 0.f, width + 3.f, width, width + 27.f }, text, d2d::Color(1.f, 1.f, 1.f, 1.f),
                    Renderer::FontSelection::PrimaryRegular, 18.f, DWRITE_TEXT_ALIGNMENT_CENTER,
                    DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
    }
}

PlaceWaypoints::PlaceWaypoints()
    : Module("Waypoints", L"Waypoints", L"Marks places in the world so you can find them again.", GAME) {
    addSetting("addKey", L"Add a waypoint here", L"", addKey);
    addSetting("removeKey", L"Remove the nearest waypoint", L"", removeKey);
    addSetting("name", L"Name for the next one", L"Leave empty to number them", nextName);
    addSetting("deaths", L"Mark where you died", L"", deaths);
    addSetting("beams", L"Show a line up to the sky", L"", beams);
    addSliderSetting("distance", L"Hide farther than (blocks)", L"", maxDistance, FloatValue(100.f),
                     FloatValue(10000.f), FloatValue(100.f));
    addSliderSetting("textSize", L"Text size", L"", textSize, FloatValue(12.f), FloatValue(48.f), FloatValue(1.f));
    addSetting("color", L"Color", L"", color);
    listen<KeyUpdateEvent>((EventListenerFunc)&PlaceWaypoints::onKey);
    listen<TickEvent>((EventListenerFunc)&PlaceWaypoints::onTick);
    listen<RenderLayerEvent>((EventListenerFunc)&PlaceWaypoints::onLayer);
    listen<RenderLevelEvent>((EventListenerFunc)&PlaceWaypoints::onLevel);
}

void PlaceWaypoints::load() {
    loaded = true;
    std::ifstream file(util::GetLatitePath() / "cherno_waypoints.json");
    if (!file) return;
    const auto data = nlohmann::json::parse(file, nullptr, false);
    if (!data.is_array()) return;
    for (auto& d : data) {
        if (!d.is_object()) continue;
        try {
            points.push_back({ d.value("world", ""), d.value("dimension", ""), d.value("name", ""), d.value("x", 0.f),
                               d.value("y", 0.f), d.value("z", 0.f), d.value("death", false) });
        } catch (nlohmann::json::exception const&) {
        }
    }
}

void PlaceWaypoints::save() {
    auto data = nlohmann::json::array();
    for (auto& p : points)
        data.push_back({ { "world", p.world },
                         { "dimension", p.dimension },
                         { "name", p.name },
                         { "x", p.x },
                         { "y", p.y },
                         { "z", p.z },
                         { "death", p.death } });
    std::ofstream file(util::GetLatitePath() / "cherno_waypoints.json", std::ios::trunc);
    file << data.dump(1, ' ', false, nlohmann::json::error_handler_t::replace);
}

std::vector<PlaceWaypoints::Point> PlaceWaypoints::here() {
    std::vector<Point> out;
    auto* p = player();
    auto* l = level();
    if (!p || !l || !p->dimension || !l->levelData) return out;
    std::lock_guard guard(lock);
    if (!loaded) load();
    for (auto& w : points)
        if (w.world == l->getLevelName() && w.dimension == p->dimension->dimensionName &&
            p->getPos().distance({ w.x, w.y, w.z }) <= std::get<FloatValue>(maxDistance).value)
            out.push_back(w);
    return out;
}

void PlaceWaypoints::onKey(Event& evG) {
    auto& ev = reinterpret_cast<KeyUpdateEvent&>(evG);
    if (!ev.isDown() || ev.inUI()) return;
    const bool add = ev.getKey() == std::get<KeyValue>(addKey).value;
    const bool remove = ev.getKey() == std::get<KeyValue>(removeKey).value;
    auto* p = player();
    auto* l = level();
    if ((!add && !remove) || !p || !l || !p->dimension || !l->levelData) return;
    const auto pos = p->getPos();
    const auto& world = l->getLevelName();
    const auto& dimension = p->dimension->dimensionName;
    std::lock_guard guard(lock);
    if (!loaded) load();
    if (add) {
        if (points.size() >= 500) return;
        const auto& typed = std::get<TextValue>(nextName).str;
        const auto count = std::count_if(points.begin(), points.end(), [&](Point const& w) {
            return w.world == world && !w.death;
        });
        points.push_back({ world, dimension, typed.empty() ? "Waypoint " + std::to_string(count + 1) : util::WStrToStr(typed),
                           pos.x, pos.y, pos.z, false });
        Latite::getNotifications().push(L"Waypoint added");
    } else {
        auto best = points.end();
        float nearest = 1e9f;
        for (auto it = points.begin(); it != points.end(); ++it) {
            const float d = pos.distance({ it->x, it->y, it->z });
            if (it->world == world && it->dimension == dimension && d < nearest) {
                nearest = d;
                best = it;
            }
        }
        if (best == points.end()) return;
        Latite::getNotifications().push(L"Removed " + util::StrToWStr(best->name));
        points.erase(best);
    }
    save();
}

void PlaceWaypoints::onTick(Event&) {
    auto* p = player();
    auto* l = level();
    if (!p || !l || !p->dimension || !l->levelData) {
        wasAlive = false;
        return;
    }
    const bool alive = p->getHealth().value_or(20.f) > 0.f;
    if (wasAlive && !alive && std::get<BoolValue>(deaths)) {
        const auto pos = p->getPos();
        std::lock_guard guard(lock);
        if (!loaded) load();
        std::erase_if(points, [&](Point const& w) {
            return w.death && w.world == l->getLevelName();
        });
        points.push_back(
            { l->getLevelName(), p->dimension->dimensionName, "Last death", pos.x, pos.y, pos.z, true });
        save();
    }
    wasAlive = alive;
}

void PlaceWaypoints::onLayer(Event& evG) {
    auto& ev = reinterpret_cast<RenderLayerEvent&>(evG);
    if (ev.getScreenView()->visualTree->rootControl->name != "hud_screen" || !player()) return;
    const auto list = here();
    if (list.empty()) return;
    MCDrawUtil dc { ev.getUIRenderContext(), Latite::get().getFont() };
    const auto me = player()->getPos();
    const float size = std::get<FloatValue>(textSize).value;
    const auto main = std::get<ColorValue>(color).getMainColor();
    for (auto& w : list) {
        const auto at = WorldToScreen::convert({ w.x, w.y + 0.6f, w.z });
        if (!at) continue;
        const auto label =
            util::StrToWStr(w.name) + L"  " + std::to_wstring(static_cast<int>(me.distance({ w.x, w.y, w.z }))) + L"m";
        const auto box = dc.getTextSize(label, Renderer::FontSelection::PrimaryRegular, size, true, false);
        const float x = at->x - box.x / 2.f, y = at->y - box.y / 2.f;
        dc.fillRectangle({ x - 6.f, y - 3.f, x + box.x + 6.f, y + box.y + 3.f }, d2d::Color(0.f, 0.f, 0.f, 0.55f));
        dc.drawText({ x, y, x + box.x + 4.f, y + box.y }, label,
                    w.death ? d2d::Color(1.f, 0.35f, 0.35f, 1.f) : d2d::Color(main.r, main.g, main.b, 1.f),
                    Renderer::FontSelection::PrimaryRegular, size, DWRITE_TEXT_ALIGNMENT_LEADING,
                    DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false);
    }
    dc.flush();
}

void PlaceWaypoints::onLevel(Event& evG) {
    if (!std::get<BoolValue>(beams)) return;
    auto& ev = reinterpret_cast<RenderLevelEvent&>(evG);
    const auto list = here();
    if (list.empty()) return;
    MCDrawUtil3D dc { SDK::ClientInstance::get()->levelRenderer, ev.getScreenContext(),
                      SDK::MaterialPtr::getSelectionBoxMaterial() };
    const auto main = std::get<ColorValue>(color).getMainColor();
    for (auto& w : list) {
        dc.drawLine({ w.x, w.y - 1.6f, w.z }, { w.x, 320.f, w.z },
                    w.death ? d2d::Color(1.f, 0.35f, 0.35f, 1.f) : d2d::Color(main.r, main.g, main.b, 1.f));
    }
    dc.flush();
}

HeldLight::HeldLight()
    : Module("HeldLight", L"Dynamic Lights",
             L"Brightens your view while you hold a torch, lantern or other light. It lights everything, not only what "
             L"is near you.",
             GAME) {
    addSliderSetting("strength", L"Brightness", L"", strength, FloatValue(1.f), FloatValue(15.f), FloatValue(0.5f));
    listen<TickEvent>((EventListenerFunc)&HeldLight::onTick);
    listen<GammaEvent>((EventListenerFunc)&HeldLight::onGamma, false, 1);
}

void HeldLight::onTick(Event&) {
    const auto glow = [](SDK::ItemStack* stack) {
        auto* item = itemOf(stack);
        if (!item) return 0.f;
        const auto id = item->id.getString();
        if (has(id, "redstone_torch")) return 0.4f;
        if (has(id, "soul_") && (has(id, "torch") || has(id, "lantern"))) return 0.7f;
        for (auto* light : { "torch", "lantern", "glowstone", "lava_bucket", "shroomlight", "froglight", "beacon",
                             "end_rod", "campfire", "lit_pumpkin", "blaze_rod", "sea_pickle", "glow_berries",
                             "magma" })
            if (has(id, light)) return 1.f;
        return 0.f;
    };
    target = player() ? std::max(glow(heldStack()), glow(offhandStack())) : 0.f;
}

void HeldLight::onGamma(Event& evG) {
    auto& ev = reinterpret_cast<GammaEvent&>(evG);
    current += (target - current) * 0.15f;
    if (current < 0.01f) return;
    ev.getGamma() = std::max(ev.getGamma(), ev.getGamma() + std::get<FloatValue>(strength).value * current);
}

LightOverlay::LightOverlay()
    : Module("LightOverlay", L"Light Overlay",
             L"Marks blocks where monsters can spawn. Red is always, yellow is only at night.", GAME) {
    addSliderSetting("range", L"Range (blocks)", L"", range, FloatValue(4.f), FloatValue(16.f), FloatValue(1.f));
    listen<TickEvent>((EventListenerFunc)&LightOverlay::onTick);
    listen<RenderLevelEvent>((EventListenerFunc)&LightOverlay::onLevel);
}

void LightOverlay::onTick(Event&) {
    if (failed || ++ticks % 10) return;
    auto* p = player();
    auto* region = SDK::ClientInstance::get()->getRegion();
    std::vector<Spot> found;
    if (p && region) {
        const auto pos = p->getPos();
        const int r = static_cast<int>(std::get<FloatValue>(range).value);
        const int px = floorOf(pos.x), py = floorOf(pos.y - 1.6f), pz = floorOf(pos.z);
        for (int x = px - r; x <= px + r && !failed; x++) {
            for (int z = pz - r; z <= pz + r && !failed; z++) {
                bool below = lookAt(region, x, py - 5, z).full;
                for (int y = py - 4; y <= py + 3; y++) {
                    const auto& look = lookAt(region, x, y, z);
                    if (below && !look.color) {
                        uint8_t sky = 0, block = 0;
                        if (!readLight(region, BlockPos(x, y, z), &sky, &block)) {
                            failed = true;
                            break;
                        }
                        if (block == 0 && found.size() < 1500)
                            found.push_back({ static_cast<float>(x), static_cast<float>(y) + 0.02f,
                                              static_cast<float>(z), sky == 0 });
                    }
                    below = look.full;
                }
            }
        }
    }
    if (failed) {
        found.clear();
        Latite::getNotifications().push(L"Light Overlay does not work on this Minecraft version yet");
    }
    std::lock_guard guard(lock);
    spots = std::move(found);
}

void LightOverlay::onLevel(Event& evG) {
    auto& ev = reinterpret_cast<RenderLevelEvent&>(evG);
    std::lock_guard guard(lock);
    if (spots.empty() || !player()) return;
    MCDrawUtil3D dc { SDK::ClientInstance::get()->levelRenderer, ev.getScreenContext(),
                      SDK::MaterialPtr::getSelectionBoxMaterial() };
    for (auto& s : spots) {
        const auto color = s.always ? d2d::Color(1.f, 0.2f, 0.2f, 1.f) : d2d::Color(1.f, 0.85f, 0.2f, 1.f);
        dc.drawLine({ s.x + 0.15f, s.y, s.z + 0.15f }, { s.x + 0.85f, s.y, s.z + 0.85f }, color);
        dc.drawLine({ s.x + 0.85f, s.y, s.z + 0.15f }, { s.x + 0.15f, s.y, s.z + 0.85f }, color);
    }
    dc.flush();
}

PotionHUD::PotionHUD()
    : TextModule("PotionHUD", L"Potion HUD", L"Lists your potion effects and the time left on each.", HUD) {
    listen<TickEvent>((EventListenerFunc)&PotionHUD::onTick);
}

void PotionHUD::onTick(Event&) {
    std::wstring out;
    if (auto* p = player()) {
        if (auto* component = p->tryGetComponent<EffectsComponent>()) {
            Effect list[40];
            const int n = readEffects(component, list, 40);
            for (int i = 0; i < n; i++) {
                if (!out.empty()) out += L"\n";
                out += effectName(list[i].id);
                if (list[i].level > 0) out += L" " + std::to_wstring(list[i].level + 1);
                // Endless effects have a negative time
                if (list[i].ticks >= 0) out += L"  " + plural(list[i].ticks / 20);
            }
        }
    }
    std::lock_guard guard(lock);
    current = std::move(out);
}

std::wstringstream PotionHUD::text(bool, bool inEditor) {
    std::wstringstream out;
    std::lock_guard guard(lock);
    if (!current.empty())
        out << current;
    else if (inEditor)
        out << L"Speed 2  1:30\nStrength  0:45";
    return out;
}

MovableControl::MovableControl(std::string const& name, std::wstring const& title, std::wstring const& desc,
                               std::vector<std::string> controls)
    : Module(name, title, desc, HUD)
    , controls(std::move(controls)) {
    addSliderSetting("right", L"Move right %", L"Below zero moves it left", right, FloatValue(-100.f),
                     FloatValue(100.f), FloatValue(0.5f));
    addSliderSetting("down", L"Move down %", L"Below zero moves it up", down, FloatValue(-100.f), FloatValue(100.f),
                     FloatValue(0.5f));
    addSetting("hide", L"Hide it", L"", hide);
    listen<RenderLayerEvent>((EventListenerFunc)&MovableControl::onLayer, true, 10);
}

void MovableControl::onLayer(Event& evG) {
    auto& ev = reinterpret_cast<RenderLayerEvent&>(evG);
    if (!isEnabled() && moved.empty()) return;
    auto* root = ev.getScreenView()->visualTree->rootControl;
    if (!root || root->name != "hud_screen") return;
    auto* client = SDK::ClientInstance::get();
    if (!client->getLocalPlayer()) {
        moved.clear();
        return;
    }
    const float scale = client->getGuiData()->guiScale;
    const auto screen = client->getGuiData()->screenSize;
    Vec2 offset { std::get<FloatValue>(right).value / 100.f * screen.x / scale,
                  std::get<FloatValue>(down).value / 100.f * screen.y / scale };
    if (std::get<BoolValue>(hide)) offset = { 9999.f, 9999.f };

    std::vector<Moved> now;
    for (auto& name : controls) {
        auto* control = root->findFirstDescendantWithName(name);
        if (!control) continue;
        Moved m { control, control->position, {} };
        // If the game has not placed it again since last time, start from where it really belongs
        for (auto& old : moved)
            if (old.control == control && old.written == control->position) m.original = old.original;
        const Vec2 want = isEnabled() ? m.original + offset : m.original;
        if (!(want == control->position)) {
            control->position = want;
            control->getDescendants([](std::shared_ptr<SDK::UIControl> child) {
                child->updatePos();
            });
        }
        m.written = want;
        if (isEnabled()) now.push_back(m);
    }
    moved = std::move(now);
}

MovableChat::MovableChat()
    : MovableControl("MovableChat", L"Movable Chat", L"Moves or hides the chat messages on your screen.",
                     { "chat_panel" }) {}

MovableTitle::MovableTitle()
    : MovableControl("MovableTitle", L"Movable Title", L"Moves or hides the big titles servers show.",
                     { "hud_title_text" }) {}

HotbarTweaks::HotbarTweaks()
    : MovableControl("HotbarTweaks", L"Hotbar Tweaks", L"Moves or hides the hotbar, with your hearts and food.",
                     { "centered_gui_elements_at_bottom_middle" }) {}

namespace {
    struct CameraState {
        Vec4 look, writtenLook;
        Vec3 pos, writtenPos, lastPos;
        bool wroteLook = false, wrotePos = false, seen = false;
        Vec3 slide;
        Clock::time_point slideStart {};
    };
    std::map<void*, CameraState> cameras;

    bool same(Vec4 const& a, Vec4 const& b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w; }
    bool same(Vec3 const& a, Vec3 const& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
}

void CameraTweaks::before(SDK::CameraComponent* camera) {
    const auto it = cameras.find(camera);
    if (it == cameras.end()) return;
    auto& s = it->second;
    if (s.wroteLook && same(camera->lookAngles, s.writtenLook)) {
        camera->lookAngles = s.look;
    } else if (s.wroteLook) {
        // The game turned the tilted camera, so work out where it points and take the tilt back out
        const auto& q = camera->lookAngles; // stored as z, w, x, y
        const float x = q.z, y = q.w, z = q.x, w = q.y;
        const float fx = 2.f * (x * z + w * y), fy = 2.f * (y * z - w * x), fz = 1.f - 2.f * (x * x + y * y);
        const float leftover = 2.f * (x * y + w * z);
        if (std::abs(leftover) > 0.001f && std::abs(fy) < 0.999f) {
            const float pitch = std::asin(std::clamp(-fy, -1.f, 1.f)) / 2.f, yaw = std::atan2(fx, fz) / 2.f;
            const float cp = std::cos(pitch), sp = std::sin(pitch), cy = std::cos(yaw), sy = std::sin(yaw);
            camera->lookAngles = Vec4(-sp * sy, cp * cy, sp * cy, cp * sy);
        }
    }
    if (s.wrotePos && same(camera->cameraPos, s.writtenPos)) camera->cameraPos = s.pos;
    s.wroteLook = s.wrotePos = false;
}

void CameraTweaks::after(SDK::CameraComponent* camera) {
    const float degrees = tilt;
    const float glide = pearlSeconds;
    if (degrees == 0.f && glide <= 0.f) {
        if (!cameras.empty()) cameras.clear();
        return;
    }
    if (cameras.size() > 32) cameras.clear();
    auto& s = cameras[camera];

    if (degrees != 0.f) {
        const auto q = camera->lookAngles;
        const float half = degrees * 3.14159265f / 360.f;
        const float sn = std::sin(half), cs = std::cos(half);
        s.look = q;
        s.writtenLook = Vec4(q.x * cs + q.y * sn, q.y * cs - q.x * sn, q.z * cs + q.w * sn, q.w * cs - q.z * sn);
        camera->lookAngles = s.writtenLook;
        s.wroteLook = true;
    }

    const auto pos = camera->cameraPos;
    if (glide > 0.f) {
        const float jump = s.seen ? pos.distance(s.lastPos) : 0.f;
        if (jump > 2.5f && jump < 150.f && pearlArmed.exchange(false)) {
            s.slide = s.lastPos - pos;
            s.slideStart = Clock::now();
        }
        const float t = std::chrono::duration<float>(Clock::now() - s.slideStart).count() / glide;
        if (t >= 0.f && t < 1.f) {
            const float left = (1.f - t) * (1.f - t) * (1.f + 2.f * t);
            s.pos = pos;
            s.writtenPos = pos + s.slide * left;
            camera->cameraPos = s.writtenPos;
            s.wrotePos = true;
        }
        s.lastPos = pos;
        s.seen = true;
    }
}

CameraTilt::CameraTilt()
    : Module("CameraTilt", L"Rotatable Camera", L"Tilts your view to one side. Only changes what you see.", GAME) {
    addSliderSetting("degrees", L"Tilt (degrees)", L"180 is upside down", degrees, FloatValue(-180.f),
                     FloatValue(180.f), FloatValue(1.f));
    listen<TickEvent>((EventListenerFunc)&CameraTilt::onTick);
}

void CameraTilt::onTick(Event&) { CameraTweaks::tilt = std::get<FloatValue>(degrees).value; }

SmoothPearls::SmoothPearls()
    : Module("SmoothPearls", L"Smooth Pearls",
             L"Your view glides to where your ender pearl lands instead of jumping there. Only changes what you see.",
             GAME) {
    addSliderSetting("time", L"Glide time (seconds)", L"", time, FloatValue(0.05f), FloatValue(1.f),
                     FloatValue(0.05f));
    listen<TickEvent>((EventListenerFunc)&SmoothPearls::onTick);
    listen<ClickEvent>((EventListenerFunc)&SmoothPearls::onClick);
}

void SmoothPearls::onTick(Event&) {
    CameraTweaks::pearlSeconds = std::get<FloatValue>(time).value;
    if (CameraTweaks::pearlArmed && Clock::now() - thrown > std::chrono::seconds(15)) CameraTweaks::pearlArmed = false;
}

void SmoothPearls::onClick(Event& evG) {
    auto& ev = reinterpret_cast<ClickEvent&>(evG);
    if (ev.getMouseButton() != 2 || !ev.isDown() || !player()) return;
    if (!SDK::ClientInstance::get()->minecraftGame->isCursorGrabbed()) return;
    auto* item = itemOf(heldStack());
    if (!item || item->id.getString() != "ender_pearl") return;
    thrown = Clock::now();
    CameraTweaks::pearlArmed = true;
}

KeepKeys::KeepKeys()
    : Module("KeepKeys", L"Modern Keybind Handling",
             L"Movement keys you are still holding keep working after you close chat, your inventory or a menu.", GAME) {
    listen<TickEvent>((EventListenerFunc)&KeepKeys::onTick);
    listen<AfterMoveEvent>((EventListenerFunc)&KeepKeys::afterMove, false, 5);
}

void KeepKeys::onTick(Event&) {
    auto* client = SDK::ClientInstance::get();
    if (client && client->minecraftGame && !client->minecraftGame->isCursorGrabbed()) {
        pending = true;
        restore.fill(false);
    }
}

void KeepKeys::afterMove(Event& evG) {
    auto* handler = reinterpret_cast<AfterMoveEvent&>(evG).getMoveInputHandler();
    auto* client = SDK::ClientInstance::get();
    if (!handler || !client->minecraftGame->isCursorGrabbed()) return;
    auto* keys = client->inputHandler && client->inputHandler->mappingFactory
                     ? client->inputHandler->mappingFactory->defaultKeyboardLayout
                     : nullptr;
    if (!keys) return;
    const bool fresh = pending.exchange(false);
    auto& in = handler->rawInputState;
    static constexpr const char* names[] = { "forward", "back", "left", "right" };
    bool now[] = { in.up, in.down, in.left, in.right };
    for (size_t i = 0; i < 4; i++) {
        if (!fresh && !restore[i]) continue;
        const int key = keys->findValue(names[i]);
        const bool held = key > 0 && key < 256 && GetAsyncKeyState(key) & 0x8000;
        restore[i] = held && !now[i];
        if (restore[i]) now[i] = true;
    }
    in.up = now[0];
    in.down = now[1];
    in.left = now[2];
    in.right = now[3];
}
