#pragma once
#include <SDL3/SDL.h>
#include <cstdint>
#include <nxemu-module-spec/companion.h>
#include <vector>

// The companion screen of the running game in a window of its own: on desktop, where there is no second screen,
// it is how a package can be tried ("Companion screen" set to Always). The mouse and touches act on the page.
class CompanionWindow final
{
public:
    CompanionWindow() = default;
    ~CompanionWindow();

    // Once per pass of the interface loop: `companion` is the running game's, or null when no game runs
    void Update(ICompanionScreen * companion);
    // True when the event was the window's; its key presses are left to the game (false)
    bool HandleEvent(const SDL_Event & event, ICompanionScreen * companion);
    // The player asked for it (Emulation menu): opens again after being closed, or comes to the front
    void Show();

private:
    CompanionWindow(const CompanionWindow &) = delete;
    CompanionWindow & operator=(const CompanionWindow &) = delete;

    bool Open();
    void Close();
    void Touch(ICompanionScreen * companion, uint32_t finger, float x, float y, bool down);

    SDL_Window * m_window = nullptr;
    SDL_Renderer * m_renderer = nullptr;
    SDL_Texture * m_texture = nullptr;
    std::vector<uint32_t> m_pixels;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    bool m_redraw = false;
    bool m_mouseDown = false;
    bool m_dismissed = false; // closed by the player: not shown again until the next game
    struct Finger
    {
        SDL_FingerID id;
        bool down;
    };
    Finger m_fingers[8]{}; // the touches down, numbered from 1 for the page (0 is the mouse)
};
