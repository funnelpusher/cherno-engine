#include "pch.h"
#include "ChernoLink.h"

#include <cmath>

#include "client/config/ConfigManager.h"
#include "client/feature/module/Module.h"
#include "client/feature/module/ModuleManager.h"
#include "client/screen/ScreenManager.h"
#include "client/screen/screens/HUDEditor.h"
#include "mc/common/network/Packet.h"
#include "mc/common/world/level/HitResult.h"
#include "mc/common/world/level/Level.h"

using nlohmann::json;

namespace {
    constexpr auto pipeName = L"\\\\.\\pipe\\cherno-engine";
    constexpr std::size_t maxLine = 1 << 20;

    float number(ValueType& v, float fallback) {
        if (auto* f = std::get_if<FloatValue>(&v)) return f->value;
        if (auto* i = std::get_if<IntValue>(&v)) return static_cast<float>(i->value);
        return fallback;
    }

    // Returns false for kinds the menu does not show, such as positions.
    bool describe(Setting& set, json& out) {
        if (set.action) {
            out["type"] = "action";
            return true;
        }
        if (!set.value) return false;

        if (set.enumData) {
            out["type"] = "enum";
            out["v"] = set.enumData->getSelectedKey();
            auto opts = json::array();
            for (auto& entry : *set.enumData->getEntries()) {
                opts.push_back(util::WStrToStr(entry.name()));
            }
            out["opts"] = opts;
            return true;
        }
        if (auto* b = std::get_if<BoolValue>(set.value)) {
            out["type"] = "bool";
            out["v"] = b->value;
            return true;
        }
        if (std::holds_alternative<FloatValue>(*set.value) || std::holds_alternative<IntValue>(*set.value)) {
            out["type"] = "number";
            out["v"] = number(*set.value, 0.f);
            out["min"] = number(set.min, 0.f);
            out["max"] = number(set.max, 1.f);
            out["step"] = number(set.interval, 1.f);
            return true;
        }
        if (auto* k = std::get_if<KeyValue>(set.value)) {
            out["type"] = "key";
            out["v"] = k->value;
            return true;
        }
        if (auto* t = std::get_if<TextValue>(set.value)) {
            out["type"] = "text";
            out["v"] = util::WStrToStr(t->str);
            return true;
        }
        if (auto* c = std::get_if<ColorValue>(set.value)) {
            out["type"] = "color";
            out["v"] = { { "r", c->color1.r }, { "g", c->color1.g }, { "b", c->color1.b }, { "a", c->color1.a },
                         { "rgb", c->isRGB } };
            return true;
        }
        return false;
    }

    bool apply(Setting& set, json const& v) {
        if (set.action) {
            (*set.action)();
            return true;
        }
        if (!set.value) return false;

        if (set.enumData) {
            if (!v.is_number_integer()) return false;
            const int i = v.get<int>();
            if (i < 0 || i >= static_cast<int>(set.enumData->getEntries()->size())) return false;
            std::get<EnumValue>(*set.value).val = i;
        } else if (auto* b = std::get_if<BoolValue>(set.value)) {
            if (!v.is_boolean()) return false;
            b->value = v.get<bool>();
        } else if (std::holds_alternative<FloatValue>(*set.value) || std::holds_alternative<IntValue>(*set.value)) {
            if (!v.is_number()) return false;
            float f = v.get<float>();
            if (!std::isfinite(f)) return false;
            const float lo = number(set.min, f);
            const float hi = number(set.max, f);
            if (lo < hi) f = std::clamp(f, lo, hi);
            if (auto* fl = std::get_if<FloatValue>(set.value)) {
                fl->value = f;
            } else {
                std::get<IntValue>(*set.value).value = static_cast<int>(std::lround(f));
            }
        } else if (auto* k = std::get_if<KeyValue>(set.value)) {
            if (!v.is_number_integer()) return false;
            const int i = v.get<int>();
            if (i < 0 || i > 255) return false;
            k->value = i;
        } else if (auto* t = std::get_if<TextValue>(set.value)) {
            if (!v.is_string()) return false;
            t->str = util::StrToWStr(v.get<std::string>().substr(0, 400));
        } else if (auto* c = std::get_if<ColorValue>(set.value)) {
            if (!v.is_object()) return false;
            c->color1.r = std::clamp(v.value("r", c->color1.r), 0.f, 1.f);
            c->color1.g = std::clamp(v.value("g", c->color1.g), 0.f, 1.f);
            c->color1.b = std::clamp(v.value("b", c->color1.b), 0.f, 1.f);
            c->color1.a = std::clamp(v.value("a", c->color1.a), 0.f, 1.f);
            c->isRGB = v.value("rgb", c->isRGB);
            c->isChroma = false;
        } else {
            return false;
        }

        set.update();
        set.userUpdate();
        return true;
    }
}

ChernoLink& ChernoLink::get() {
    // Never destroyed on purpose: Windows ends the pipe thread before static destructors run when the game closes.
    static auto* link = new ChernoLink();
    return *link;
}

void ChernoLink::start() {
    if (running.exchange(true)) return;
    thread = std::thread([this] {
        run();
    });
}

void ChernoLink::stop() {
    if (!running.exchange(false)) return;
    if (thread.joinable()) thread.join();
}

void ChernoLink::run() {
    while (running) {
        HANDLE pipe = CreateFileW(pipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                  SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (pipe == INVALID_HANDLE_VALUE) {
            for (int i = 0; i < 20 && running; i++)
                Sleep(50);
            continue;
        }

        {
            std::lock_guard guard(lock);
            outbox.clear();
        }
        stateWanted = true;
        sentView = -1;

        std::string pending;
        char buffer[4096];
        bool ok = true;

        while (running && ok) {
            DWORD available = 0;
            if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr)) break;

            if (available) {
                DWORD got = 0;
                const DWORD want = available < sizeof(buffer) ? available : static_cast<DWORD>(sizeof(buffer));
                if (!ReadFile(pipe, buffer, want, &got, nullptr)) break;
                pending.append(buffer, got);
                if (pending.size() > maxLine) break;

                std::size_t end;
                while ((end = pending.find('\n')) != std::string::npos) {
                    std::lock_guard guard(lock);
                    if (inbox.size() < 1000) inbox.push_back(pending.substr(0, end));
                    pending.erase(0, end + 1);
                }
                continue;
            }

            std::vector<std::string> out;
            {
                std::lock_guard guard(lock);
                out.swap(outbox);
            }
            for (auto& line : out) {
                std::size_t sent = 0;
                while (ok && sent < line.size()) {
                    DWORD wrote = 0;
                    ok = WriteFile(pipe, line.data() + sent, static_cast<DWORD>(line.size() - sent), &wrote, nullptr) &&
                         wrote > 0;
                    sent += wrote;
                }
                if (!ok) break;
            }
            Sleep(15);
        }
        CloseHandle(pipe);
        hideCrosshair = false;
    }
}

void ChernoLink::send(std::string line) {
    line.push_back('\n');
    std::lock_guard guard(lock);
    if (outbox.size() < 50) outbox.push_back(std::move(line));
}

void ChernoLink::openMenu(std::string const& moduleName) {
    send(json { { "t", "open" }, { "m", moduleName } }.dump(-1, ' ', false, json::error_handler_t::replace));
}

namespace {
    // Lowercase letters and digits only, without color codes, so "§lEgg Wars" and "eggwars" match
    std::string plainName(std::string const& text) {
        std::string out;
        for (std::size_t i = 0; i < text.size(); i++) {
            const auto c = static_cast<unsigned char>(text[i]);
            if (c == 0xC2 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0xA7) {
                i += 2;
                continue;
            }
            if (c < 128 && std::isalnum(c)) out.push_back(static_cast<char>(std::tolower(c)));
        }
        return out;
    }

    // Copies a string out of a packet. Returns 0 instead of crashing if the packet is not laid out as expected.
    std::size_t copyString(uint8_t const* at, char* out, std::size_t most) {
        __try {
            const auto size = *reinterpret_cast<std::size_t const*>(at + 16);
            const auto room = *reinterpret_cast<std::size_t const*>(at + 24);
            if (size == 0 || size > most || room < size || room < 15) return 0;
            auto const* from = room > 15 ? *reinterpret_cast<char const* const*>(at) : reinterpret_cast<char const*>(at);
            std::memcpy(out, from, size);
            return size;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return 0;
        }
    }
}

// Tells the launcher about a win. Only the win itself is sent, never what people write in chat.
void ChernoLink::onChat(std::string const& message) {
    std::size_t from = 0;
    while (from <= message.size()) {
        auto end = message.find('\n', from);
        if (end == std::string::npos) end = message.size();
        // Nothing but symbols may come before it, so a player typing it after their name does not count.
        if (plainName(message.substr(from, end - from)) == "congratulationsyouwonthegame") {
            const auto now = GetTickCount64();
            if (lastWin && now - lastWin < 15000) return;
            lastWin = now;
            send(R"({"t":"win"})");
            return;
        }
        from = end + 1;
    }
}

// Looks for one of the player's game modes in the server's scoreboard or titles, and tells the launcher which it is.
void ChernoLink::onBoard(std::string const& text) {
    const auto plain = plainName(text);
    std::string found;
    for (auto& [key, name] : modes) {
        if (plain.find(key) == std::string::npos) continue;
        if (!found.empty() && found != name) return; // a list of games, such as in the lobby
        found = name;
    }
    if (found.empty() || found == sentMode) return;
    sentMode = found;
    send(json { { "t", "mode" }, { "n", found } }.dump(-1, ' ', false, json::error_handler_t::replace));
}

void ChernoLink::onBoardTitle(void const* packet) {
    char text[512];
    const auto* fields = static_cast<uint8_t const*>(packet) + sizeof(SDK::Packet);
    // slot name, objective name, then the title players see
    if (const auto n = copyString(fields + 64, text, sizeof(text))) onBoard(std::string(text, n));
}

std::string ChernoLink::buildState() {
    auto mods = json::array();
    Latite::getModuleManager().forEach([&](std::shared_ptr<Module> mod) {
        if (!mod->isVisible()) return;

        auto settings = json::array();
        mod->settings->forEach([&](std::shared_ptr<Setting> set) {
            if (!set->visible || set->name() == "enabled") return;
            json s;
            if (!describe(*set, s)) return;
            s["k"] = set->name();
            s["name"] = util::WStrToStr(set->getDisplayName());
            s["desc"] = util::WStrToStr(set->desc());
            s["show"] = set->shouldRender(*mod->settings);
            settings.push_back(std::move(s));
        });

        mods.push_back({ { "m", mod->name() },
                         { "name", util::WStrToStr(mod->getDisplayName()) },
                         { "desc", util::WStrToStr(mod->desc()) },
                         { "on", mod->isEnabled() },
                         { "blocked", mod->isBlocked() },
                         { "settings", std::move(settings) } });
    });
    return json { { "t", "state" }, { "game", Latite::get().gameVersion }, { "mods", std::move(mods) } }.dump(
        -1, ' ', false, json::error_handler_t::replace);
}

void ChernoLink::handle(std::string const& line) {
    const auto msg = json::parse(line, nullptr, false);
    if (!msg.is_object()) return;
    const auto type = msg.value("t", std::string());

    if (type == "state") {
        stateWanted = true;
        return;
    }
    if (type == "reload") {
        Latite::getRenderer().requestReset();
        return;
    }
    if (type == "cross") {
        hideCrosshair = msg.value("hide", false);
        hitHelper = std::clamp(msg.value("hit", 0), 0, 2);
        return;
    }
    if (type == "modes") {
        modes.clear();
        sentMode.clear();
        if (msg.contains("names") && msg["names"].is_array())
            for (auto& n : msg["names"]) {
                if (!n.is_string() || modes.size() >= 30) continue;
                const auto name = n.get<std::string>();
                const auto key = plainName(name);
                if (key.size() >= 4) modes.emplace_back(key, name);
            }
        return;
    }
    if (type == "edit") {
        Latite::getScreenManager().showScreen<HUDEditor>();
        return;
    }
    if (type != "set" && type != "enable") return;

    auto mod = Latite::getModuleManager().find(msg.value("m", std::string()));
    if (!mod || !msg.contains("v")) return;

    bool changed = false;
    if (type == "enable") {
        if (msg["v"].is_boolean() && msg["v"].get<bool>() != mod->isEnabled()) {
            mod->setEnabled(msg["v"].get<bool>());
            changed = true;
        }
    } else {
        const auto key = msg.value("s", std::string());
        mod->settings->forEach([&](std::shared_ptr<Setting> set) {
            if (!changed && set->visible && set->name() == key && key != "enabled") changed = apply(*set, msg["v"]);
        });
    }

    stateWanted = true;
    if (changed) saveAt = GetTickCount64() + 1500;
}

// True only when the crosshair is already on someone close enough to hit, with nothing in between.
// It never points toward anyone, and it ignores invisible players.
bool ChernoLink::aimingAtTarget() {
    constexpr float reach = 3.f;
    auto* client = SDK::ClientInstance::get();
    auto* me = client->getLocalPlayer();
    auto* level = client->minecraft ? client->minecraft->getLevel() : nullptr;
    auto* hit = level && me ? level->getHitResult() : nullptr;
    if (!hit) return false;

    const Vec3 toHit = hit->hitPos - hit->start;
    const float length = toHit.magnitude();
    Vec3 aim = hit->hitType != SDK::HitType::AIR && length > 0.001f ? toHit : hit->end;
    if (aim.magnitude() < 0.0001f) return false;
    aim = aim.normalized();
    const float range = hit->hitType == SDK::HitType::BLOCK && length > 0.001f ? std::min(reach, length) : reach;

    for (auto* actor : level->getRuntimeActorList()) {
        if (!actor || actor == me || !actor->aabbShape || actor->isInvisible()) continue;
        if (!actor->isPlayer() && (hitHelper < 2 || actor->getHealth().value_or(0.f) <= 0.f)) continue;
        if (actor->getBoundingBox().intersectsRay(hit->start, aim, range)) return true;
    }
    return false;
}

void ChernoLink::update() {
    std::vector<std::string> lines;
    {
        std::lock_guard guard(lock);
        lines.swap(inbox);
    }
    for (auto& line : lines) {
        try {
            handle(line);
        } catch (std::exception const& e) {
            Logger::Warn("Cherno menu message failed: {}", e.what());
        }
    }

    // 0 first person, 1 behind, 2 in front, plus 10 while a menu is open
    auto* client = SDK::ClientInstance::get();
    const bool inMenu = !client || !client->minecraftGame || !client->minecraftGame->isCursorGrabbed();
    const auto tickNow = GetTickCount64();
    if (tickNow - lastAim >= 15) {
        lastAim = tickNow;
        aiming = hitHelper && !inMenu && aimingAtTarget();
    }
    const int view = currentView + (inMenu ? 10 : 0) + (aiming ? 20 : 0);
    if (view != sentView.exchange(view)) {
        send(json { { "t", "view" }, { "v", view % 10 }, { "menu", inMenu }, { "hit", aiming } }.dump());
    }

    const auto now = GetTickCount64();
    if (stateWanted && now - lastState > 120) {
        stateWanted = false;
        lastState = now;
        try {
            send(buildState());
        } catch (std::exception const& e) {
            Logger::Warn("Cherno menu state failed: {}", e.what());
        }
    }
    if (saveAt && now > saveAt) {
        saveAt = 0;
        Latite::getConfigManager().saveCurrentConfig();
    }
}
