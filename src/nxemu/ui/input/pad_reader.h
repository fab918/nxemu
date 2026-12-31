#pragma once
#include <SDL3/SDL.h>
#include <cstdint>
#include <nxemu/ui/applets/button_presses.h>
#include <nxemu-module-spec/input.h>
#include <string>
#include <vector>

// The controllers that drive the interface: those of the players, as they mapped them, and the others with the usual
// layout, so that a new controller works at once. The keyboard is left out: it types and has shortcuts.
class PadReader final
{
public:
    PadReader() = default;

    AppletButtons Read(IInput & input, uint64_t nowMs);
    // What the controller that last pressed Plus, Minus or Home has written on it, or empty when it is the console's sign.
    std::string PrintedName(AppletButton button) const;
    // Reads the mappings again at the next read, as when the player changed them.
    void MappingChanged() { m_mappingsRead = false; }

private:
    PadReader(const PadReader &) = delete;
    PadReader & operator=(const PadReader &) = delete;

    struct Player
    {
        uint32_t index;
        uint32_t buttons; // masks of what is on a controller
        uint32_t sticks;
    };

    void ReadMappings(IInputConfig & config);

    std::vector<Player> m_players;
    std::vector<std::string> m_mappedPads; // the SDL GUIDs in the mappings
    uint64_t m_mappingsAt = 0;
    bool m_mappingsRead = false;
    SDL_GamepadType m_type = SDL_GAMEPAD_TYPE_UNKNOWN;
};
