#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Connects the engine to the Cherno launcher through a local pipe, so the launcher's menu controls every module.
// One JSON message per line. The pipe thread only moves text; everything that touches modules runs in update().
class ChernoLink {
public:
    static ChernoLink& get();

    void start();
    void stop();
    void update();
    void openMenu(std::string const& moduleName = "");
    void setView(int view) { currentView = view; }
    void onChat(std::string const& message);
    void onBoard(std::string const& text);
    void onBoardTitle(void const* packet);

private:
    void run();
    void handle(std::string const& line);
    void send(std::string line);
    std::string buildState();

    std::thread thread;
    std::atomic_bool running = false;
    std::atomic_bool stateWanted = false;
    std::mutex lock;
    std::vector<std::string> inbox;
    std::vector<std::string> outbox;
    unsigned long long lastState = 0;
    unsigned long long saveAt = 0;
    unsigned long long lastWin = 0;
    std::vector<std::pair<std::string, std::string>> modes; // plain name, name in the launcher
    std::string sentMode;
    std::atomic_int currentView = 0;
    std::atomic_int sentView = -1;
};
