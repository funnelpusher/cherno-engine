#include "pch.h"
#include "ChernoModules.h"

#include <algorithm>
#include <cmath>

#include <Psapi.h>

#include "client/event/events/AfterMoveEvent.h"
#include "client/event/events/ChatMessageEvent.h"
#include "client/event/events/ClickEvent.h"
#include "client/event/events/GetTimeEvent.h"
#include "client/event/events/KeyUpdateEvent.h"
#include "client/event/events/PerspectiveEvent.h"
#include "client/event/events/RenderLevelEvent.h"
#include "client/event/events/SendPacketEvent.h"
#include "client/event/events/SensitivityEvent.h"
#include "client/event/events/TickEvent.h"
#include "client/event/events/UpdateEvent.h"
#include "client/event/events/WeatherEvent.h"
#include "mc/common/entity/component/ActorEquipmentComponent.h"
#include "mc/common/network/packet/CommandRequestPacket.h"
#include "mc/common/world/level/BlockSource.h"
#include "mc/common/world/level/HitResult.h"
#include "mc/common/world/level/Level.h"
#include "mc/common/world/level/block/Block.h"
#include "mc/common/world/level/block/BlockLegacy.h"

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
