#pragma once
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <mutex>

#include "../../HUDModule.h"
#include "../../TextModule.h"

// Modules written for Cherno. They only read the local player's own state and never automate play.

// Counts one kind of item, shown as an icon, as text, or both.
class IconCounter : public HUDModule {
public:
    IconCounter(std::string const& name, std::wstring const& title, std::wstring const& desc, std::string itemId,
                std::string texture, std::wstring label);
    void render(DrawUtil& ctx, bool isDefault, bool inEditor) override;
    [[nodiscard]] bool forceMinecraftRenderer() override { return true; }

protected:
    virtual bool wanted() { return true; }

private:
    std::string itemId;
    std::string texture;
    std::wstring label;
    EnumData style;
    ValueType showEmpty = BoolValue(true);
    ValueType textColor = ColorValue(1.f, 1.f, 1.f, 1.f);
};

class ArrowCounter : public IconCounter {
public:
    ArrowCounter();

protected:
    bool wanted() override;

private:
    ValueType onlyWithBow = BoolValue(false);
};

class TotemCounter : public IconCounter {
public:
    TotemCounter();
};

class BetterHunger : public TextModule {
public:
    BetterHunger();

protected:
    std::wstringstream text(bool isDefault, bool inEditor) override;

private:
    ValueType showSaturation = BoolValue(true);
    ValueType showFood = BoolValue(true);
};

class BedwarsResources : public HUDModule {
public:
    BedwarsResources();
    void render(DrawUtil& ctx, bool isDefault, bool inEditor) override;
    [[nodiscard]] bool forceMinecraftRenderer() override { return true; }

private:
    ValueType iron = BoolValue(true), gold = BoolValue(true), diamond = BoolValue(true), emerald = BoolValue(true);
    ValueType hideEmpty = BoolValue(false);
    EnumData direction;
    ValueType textColor = ColorValue(1.f, 1.f, 1.f, 1.f);
};

class InventoryHUD : public HUDModule {
public:
    InventoryHUD();
    void render(DrawUtil& ctx, bool isDefault, bool inEditor) override;
    [[nodiscard]] bool forceMinecraftRenderer() override { return true; }

private:
    EnumData look;
    EnumData direction;
    ValueType opacity = FloatValue(85.f);
    ValueType bgColor = ColorValue(0.f, 0.f, 0.f, 0.5f);
};

class ItemTracker : public TextModule {
public:
    ItemTracker();
    void onEnable() override;

protected:
    std::wstringstream text(bool isDefault, bool inEditor) override;

private:
    struct Entry {
        std::string id;
        int amount;
        std::chrono::steady_clock::time_point time;
    };
    void onTick(Event& ev);

    ValueType seconds = FloatValue(4.f);
    ValueType showLost = BoolValue(true);
    std::mutex lock;
    std::map<std::string, int> last;
    std::deque<Entry> entries;
    bool primed = false;
};

class AudioSubtitles : public TextModule {
public:
    AudioSubtitles();
    static void onSound(std::string const& subtitle);

protected:
    std::wstringstream text(bool isDefault, bool inEditor) override;

private:
    ValueType seconds = FloatValue(3.f);
};

class InventoryLock : public Module {
public:
    InventoryLock();

private:
    void onKey(Event& ev);
    ValueType dropKey = KeyValue('Q');
    std::array<ValueType, 9> slots;
};

class BowSensitivity : public Module {
public:
    BowSensitivity();

private:
    void onSensitivity(Event& ev);
    ValueType amount = FloatValue(60.f);
};

class AutoPerspective : public Module {
public:
    AutoPerspective();
    void onDisable() override { active = false; }

private:
    void onTick(Event& ev);
    void onPerspective(Event& ev);
    ValueType gliding = BoolValue(true), swimming = BoolValue(false), riding = BoolValue(false),
              sneaking = BoolValue(false);
    EnumData view;
    std::atomic_bool active = false;
};

class JavaDynamicFOV : public Module {
public:
    JavaDynamicFOV();

private:
    void onTick(Event& ev);
    void onRenderLevel(Event& ev);
    ValueType strength = FloatValue(100.f);
    ValueType bowZoom = BoolValue(true);
    std::atomic<float> target = 1.f;
    float current = 1.f;
    std::chrono::steady_clock::time_point lastFrame {};
};

class ActionConfirmation : public Module {
public:
    ActionConfirmation();

private:
    void onPacket(Event& ev);
    ValueType commands = TextValue(L"/hub, /lobby, /leave, /l");
    ValueType seconds = FloatValue(5.f);
    std::string pending;
    std::chrono::steady_clock::time_point pendingAt {};
};

class ChatTweaks : public Module {
public:
    ChatTweaks();

private:
    void onMessage(Event& ev);
    ValueType hideRepeats = BoolValue(true);
    ValueType repeatSeconds = FloatValue(5.f);
    ValueType hideWords = TextValue(L"");
    ValueType mentionSound = BoolValue(true);
    std::map<std::string, std::chrono::steady_clock::time_point> seen;
};

class BetterTooltips : public TextModule {
public:
    BetterTooltips();

protected:
    std::wstringstream text(bool isDefault, bool inEditor) override;

private:
    void onTick(Event& ev);
    ValueType showDurability = BoolValue(true);
    ValueType showId = BoolValue(true);
    std::mutex lock;
    std::wstring current;
};

class BetterThirdPerson : public Module {
public:
    BetterThirdPerson();
    void onDisable() override { thirdPerson = false; }

private:
    void onPerspective(Event& ev);
    void onRenderLevel(Event& ev);
    ValueType amount = FloatValue(125.f);
    std::atomic_bool thirdPerson = false;
};

class TimeChanger : public Module {
public:
    TimeChanger();

private:
    void onTime(Event& ev);
    EnumData preset;
    ValueType hour = FloatValue(12.f);
};

class WeatherChanger : public Module {
public:
    WeatherChanger();

private:
    void onWeather(Event& ev);
    EnumData kind;
    ValueType intensity = FloatValue(100.f);
};

class DoubleClickPrevent : public Module {
public:
    DoubleClickPrevent();

private:
    void onClick(Event& ev);
    ValueType gap = FloatValue(50.f);
    ValueType left = BoolValue(true), right = BoolValue(false);
    std::array<std::chrono::steady_clock::time_point, 3> last {};
    std::array<bool, 3> dropped {};
};

class SwordBlock : public Module {
public:
    SwordBlock();
    void onDisable() override;

private:
    void onUpdate(Event& ev);
    float amount = 0.f;
};

class ShulkerPreview : public TextModule {
public:
    ShulkerPreview();

protected:
    std::wstringstream text(bool isDefault, bool inEditor) override;

private:
    void onTick(Event& ev);
    ValueType maxLines = FloatValue(12.f);
    std::mutex lock;
    std::wstring current;
    void* lastTag = nullptr;
    int lastSlot = -1;
    int ticks = 0;
};

class SoupCounter : public IconCounter {
public:
    SoupCounter();
};

class PotionCounter : public IconCounter {
public:
    PotionCounter();
};

class HandItemCounter : public TextModule {
public:
    HandItemCounter();

protected:
    std::wstringstream text(bool isDefault, bool inEditor) override;
};

class DayCounter : public TextModule {
public:
    DayCounter();
    inline static std::atomic_int worldTime = 0;

protected:
    std::wstringstream text(bool isDefault, bool inEditor) override;
};

class MemoryUsage : public TextModule {
public:
    MemoryUsage();

protected:
    std::wstringstream text(bool isDefault, bool inEditor) override;

private:
    ValueType showGame = BoolValue(true);
    std::wstring current;
    std::chrono::steady_clock::time_point checked {};
};

class TNTTimer : public TextModule {
public:
    TNTTimer();

protected:
    std::wstringstream text(bool isDefault, bool inEditor) override;

private:
    void onTick(Event& ev);
    ValueType fuse = FloatValue(4.f);
    std::mutex lock;
    std::map<uint64_t, std::chrono::steady_clock::time_point> seen;
    std::vector<std::pair<float, float>> nearby; // distance, seconds left
};

class NullMovement : public Module {
public:
    NullMovement();

private:
    void afterMove(Event& ev);
    bool left = false, right = false, up = false, down = false;
    bool lastLeft = false, lastUp = false;
};

class CropProtector : public Module {
public:
    CropProtector();

private:
    void onClick(Event& ev);
};
