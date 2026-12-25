#pragma once
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <mutex>

#include "../../HUDModule.h"
#include "../../TextModule.h"

namespace SDK {
    class CameraComponent;
    class UIControl;
}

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

// Draws the ground around the player. It never shows players or mobs.
class WorldMinimap : public HUDModule {
public:
    WorldMinimap();
    void render(DrawUtil& ctx, bool isDefault, bool inEditor) override;

private:
    static constexpr int size = 64;
    struct Cell {
        int x = INT_MIN, z = INT_MIN, y = 0;
        uint32_t color = 0;
    };
    void onTick(Event& ev);

    ValueType zoom = FloatValue(4.f);
    ValueType showCoords = BoolValue(true);
    std::mutex lock;
    std::array<Cell, size * size> cells {};
    int next = 0;
    void* lastDimension = nullptr;
};

class PlaceWaypoints : public Module {
public:
    PlaceWaypoints();

private:
    struct Point {
        std::string world, dimension, name;
        float x = 0.f, y = 0.f, z = 0.f;
        bool death = false;
    };
    void onKey(Event& ev);
    void onTick(Event& ev);
    void onLayer(Event& ev);
    void onLevel(Event& ev);
    void load();
    void save();
    std::vector<Point> here();

    ValueType addKey = KeyValue('B');
    ValueType removeKey = KeyValue(VK_DELETE);
    ValueType nextName = TextValue(L"");
    ValueType deaths = BoolValue(true);
    ValueType beams = BoolValue(true);
    ValueType maxDistance = FloatValue(2000.f);
    ValueType textSize = FloatValue(22.f);
    ValueType color = ColorValue(0.63f, 0.42f, 1.f, 1.f);
    std::mutex lock;
    std::vector<Point> points;
    bool loaded = false;
    bool wasAlive = false;
};

class HeldLight : public Module {
public:
    HeldLight();

private:
    void onTick(Event& ev);
    void onGamma(Event& ev);
    ValueType strength = FloatValue(5.f);
    std::atomic<float> target = 0.f;
    float current = 0.f;
};

class LightOverlay : public Module {
public:
    LightOverlay();
    void onEnable() override { failed = false; }

private:
    struct Spot {
        float x, y, z;
        bool always;
    };
    void onTick(Event& ev);
    void onLevel(Event& ev);
    ValueType range = FloatValue(8.f);
    std::mutex lock;
    std::vector<Spot> spots;
    int ticks = 0;
    bool failed = false;
};

class PotionHUD : public TextModule {
public:
    PotionHUD();

protected:
    std::wstringstream text(bool isDefault, bool inEditor) override;

private:
    void onTick(Event& ev);
    std::mutex lock;
    std::wstring current;
};

// Moves one of Minecraft's own screen parts by an offset, and puts it back when turned off.
class MovableControl : public Module {
public:
    MovableControl(std::string const& name, std::wstring const& title, std::wstring const& desc,
                   std::vector<std::string> controls);

private:
    struct Moved {
        SDK::UIControl* control = nullptr;
        Vec2 original, written;
    };
    void onLayer(Event& ev);
    std::vector<std::string> controls;
    std::vector<Moved> moved;
    ValueType right = FloatValue(0.f);
    ValueType down = FloatValue(0.f);
    ValueType hide = BoolValue(false);
};

class MovableChat : public MovableControl {
public:
    MovableChat();
};

class MovableTitle : public MovableControl {
public:
    MovableTitle();
};

class HotbarTweaks : public MovableControl {
public:
    HotbarTweaks();
};

// Changes only what is drawn. The real camera is put back before the game uses it to aim.
class CameraTweaks {
public:
    static void before(SDK::CameraComponent* camera);
    static void after(SDK::CameraComponent* camera);
    inline static std::atomic<float> tilt = 0.f;
    inline static std::atomic_bool pearlArmed = false;
    inline static std::atomic<float> pearlSeconds = 0.f;
};

class CameraTilt : public Module {
public:
    CameraTilt();
    void onDisable() override { CameraTweaks::tilt = 0.f; }

private:
    void onTick(Event& ev);
    ValueType degrees = FloatValue(5.f);
};

class SmoothPearls : public Module {
public:
    SmoothPearls();
    void onDisable() override {
        CameraTweaks::pearlSeconds = 0.f;
        CameraTweaks::pearlArmed = false;
    }

private:
    void onTick(Event& ev);
    void onClick(Event& ev);
    ValueType time = FloatValue(0.25f);
    std::chrono::steady_clock::time_point thrown {};
};

// Keys still held down when a menu closes start working again without pressing them twice.
class KeepKeys : public Module {
public:
    KeepKeys();

private:
    void onTick(Event& ev);
    void afterMove(Event& ev);
    std::atomic_bool pending = false;
    std::array<bool, 4> restore {};
};
