// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstdint>
#include <memory>

#include <SDL3/SDL.h>

#include "device_interface.h"

/**
 * HD Rumble for one SDL controller, computed by the RenHDrum engine. The library is loaded at
 * run time from beside the application; without it every controller keeps the plain rumble path.
 *
 * Switch Pro Controllers and Joy-Cons get HD Rumble packets the caller writes with
 * SDL_SendJoystickEffect. A DualSense on USB plays the vibration on its voice coils through the
 * controller's 4-channel audio device.
 *
 * The object is not thread safe: the caller serializes every call. Create and the destructor
 * talk to SDL, so the caller holds the SDL joystick lock around them and nothing else.
 */
class SdlHdRumble
{
public:
    using Packet = std::array<uint8_t, 10>;

    // True when the RenHDrum library was found and matches the header of this build.
    static bool IsAvailable();

    // Takes over the rumble of `joystick` when RenHDrum drives it; nullptr otherwise.
    static std::unique_ptr<SdlHdRumble> Create(SDL_Joystick * joystick);

    // Stops the vibration and gives the controller back to plain rumble.
    ~SdlHdRumble();

    SdlHdRumble(const SdlHdRumble &) = delete;
    SdlHdRumble & operator=(const SdlHdRumble &) = delete;

    // One side of a guest vibration sample, as the game sent it.
    void Push(bool right_side, const VibrationStatus & vibration, int64_t now_us);

    // Fills `packet` when the controller needs a write now. Call about every millisecond.
    bool Tick(int64_t now_us, Packet & packet);

    // True when Tick produces packets; the voice coils of a DualSense need no ticks.
    bool WritesPackets() const
    {
        return m_engine != nullptr;
    }

private:
    struct Engine;
    struct VoiceCoils;

    explicit SdlHdRumble(SDL_Joystick * joystick);

    static std::unique_ptr<SdlHdRumble> CreateSwitch(SDL_Joystick * joystick, bool is_pro);
    static std::unique_ptr<SdlHdRumble> CreateDualSense(SDL_Joystick * joystick);
    static void SDLCALL FillVoiceCoils(void * userdata, SDL_AudioStream * stream, int additional_amount,
                                       int total_amount);

    SDL_Joystick * m_joystick;
    std::unique_ptr<Engine> m_engine;
    std::unique_ptr<VoiceCoils> m_voiceCoils;
};
