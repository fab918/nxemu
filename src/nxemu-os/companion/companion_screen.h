#pragma once
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <stop_token>
#include <thread>
#include <nxemu-module-spec/companion.h>
#include <nxemu-module-spec/operating_system.h>

namespace Core
{
class System;
}

class CompanionRuntime;

// Runs the running game's companion package (the Eden Duo / Peanuts Native .dsmod.zip format) through the
// nxemu-companion library, which holds Peanuts Native's runtime as it ships. The library is only loaded when a
// companion is wanted and the game has a package; otherwise none of this costs anything.
class CompanionScreen final :
    public ICompanionScreen
{
public:
    CompanionScreen(Core::System & system, IOperatingSystem & os);
    ~CompanionScreen();

    // The game's main module, as the loader found it.
    void SetMainModule(const uint8_t buildId[32], uint64_t mainAddress, uint64_t mainSize);
    // The application process runs: start the companion if one is wanted. It stops with the process.
    void Start();

    // ICompanionScreen
    CompanionState State() const override;
    bool Frame(uint32_t & width, uint32_t & height, uint32_t * pixels, uint32_t pixelCapacity) override;
    void Touch(uint32_t finger, float x, float y, bool down) override;
    void SetPanelSize(uint32_t width, uint32_t height) override;
    void SetShown(bool shown) override;

    static std::filesystem::path PackageRoot();

private:
    CompanionScreen(const CompanionScreen &) = delete;
    CompanionScreen & operator=(const CompanionScreen &) = delete;

    void Stop();
    void Run(std::stop_token stop);

    Core::System & m_system;
    IOperatingSystem & m_os;
    std::array<uint8_t, 32> m_buildId{};
    uint64_t m_mainAddress{};
    uint64_t m_mainSize{};

    mutable std::shared_mutex m_mutex; // the frontend's calls share it, Stop takes it alone
    std::unique_ptr<CompanionRuntime> m_runtime;
    std::atomic<CompanionState> m_state{CompanionState::Off};
    std::atomic<uint32_t> m_panelWidth;
    std::atomic<uint32_t> m_panelHeight;
    std::mutex m_wakeMutex;
    std::condition_variable_any m_wake; // the tick thread sleeps on it between ticks, and all along while hidden
    bool m_shown{true};                 // guarded by m_wakeMutex
    std::optional<std::stop_callback<std::function<void()>>> m_onShutdown;
    std::jthread m_thread;
};
