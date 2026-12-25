#include "pch.h"
#include "ChernoModules.h"

#include <algorithm>
#include <cmath>

#include "client/event/events/KeyUpdateEvent.h"
#include "client/event/events/PerspectiveEvent.h"
#include "client/event/events/RenderLevelEvent.h"
#include "client/event/events/SendPacketEvent.h"
#include "client/event/events/SensitivityEvent.h"
#include "client/event/events/TickEvent.h"
#include "mc/common/network/packet/CommandRequestPacket.h"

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

ArrowCounter::ArrowCounter()
    : TextModule("ArrowCounter", L"Arrow Counter", L"Shows how many arrows you have.", HUD) {
    addSetting("onlyWithBow", L"Only when holding a bow", L"", onlyWithBow);
    std::get<TextValue>(suffix).str = L" arrows";
}

std::wstringstream ArrowCounter::text(bool isDefault, bool inEditor) {
    std::wstringstream out;
    if (std::get<BoolValue>(onlyWithBow) && !isDefault && !inEditor) {
        auto* item = itemOf(heldStack());
        if (!item || !isBow(item->id.getString())) return out;
    }
    out << countOf("arrow");
    return out;
}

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

    float y = 0.f;
    for (auto& row : rows) {
        if (!std::get<BoolValue>(row.setting)) continue;
        const int n = countOf(row.id);
        if (!n && std::get<BoolValue>(hideEmpty) && !inEditor) continue;

        SDK::TexturePtr texture {};
        dc.renderCtx->getTexture(&texture, SDK::ResourceLocation(row.texture, 0), false);
        dc.drawImage(texture, { 0.f, y }, { 40.f, 40.f }, d2d::Colors::WHITE);
        dc.drawText({ 46.f, y, 140.f, y + 40.f }, std::to_wstring(n), std::get<ColorValue>(textColor).getMainColor(),
                    Renderer::FontSelection::PrimaryRegular, 28.f, DWRITE_TEXT_ALIGNMENT_LEADING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        y += 42.f;
    }
    rect.right = rect.left + 120.f;
    rect.bottom = rect.top + std::max(y, 40.f);
}

InventoryHUD::InventoryHUD()
    : HUDModule("InventoryHUD", L"Inventory HUD", L"Shows your inventory on screen.", HUD) {
    addSetting("background", L"Background", L"", background);
    addSetting("bgColor", L"Background color", L"", bgColor, "background"_istrue);
}

void InventoryHUD::render(DrawUtil& generic, bool, bool) {
    constexpr float cell = 50.f;
    constexpr float pad = 6.f;
    rect.right = rect.left + cell * 9.f + pad * 2.f;
    rect.bottom = rect.top + cell * 3.f + pad * 2.f;

    auto* inv = inventory();
    if (!generic.isMinecraft() || !inv) return;
    auto& dc = reinterpret_cast<MCDrawUtil&>(generic);

    if (std::get<BoolValue>(background)) {
        dc.fillRectangle({ 0.f, 0.f, cell * 9.f + pad * 2.f, cell * 3.f + pad * 2.f },
                         std::get<ColorValue>(bgColor).getMainColor());
        dc.flush();
    }

    for (int i = 9; i < 36; i++) {
        auto* stack = inv->getItem(i);
        if (!itemOf(stack)) continue;
        const Vec2 pos { pad + static_cast<float>((i - 9) % 9) * cell, pad + static_cast<float>((i - 9) / 9) * cell };
        const auto rc = dc.drawItem(stack, pos, 1.f, 1.f);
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

    auto* level = ev.getLevelRenderer();
    auto* lrp = level ? level->getLevelRendererPlayer() : nullptr;
    if (!lrp) return;
    float& fx = lrp->getFovX();
    float& fy = lrp->getFovY();
    if (!(fy > 0.05f) || !(fx > 0.05f)) return;
    // These hold 1 / tan(fov / 2)
    const float half = std::min(std::atan(1.f / fy) * current, 1.5f);
    const float ratio = (1.f / std::tan(half)) / fy;
    fx *= ratio;
    fy *= ratio;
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
