#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

// The buttons that drive the applets and the interface, named as on the console's controllers.
enum class AppletButton
{
    A,
    B,
    X,
    Y,
    L,
    R,
    ZL,
    ZR,
    Plus,
    Minus,
    LStick,
    RStick,
    Home,
    Left,
    Up,
    Right,
    Down,
    Count,
};

using AppletButtons = std::array<bool, static_cast<size_t>(AppletButton::Count)>;

inline bool IsDirection(AppletButton button)
{
    return button == AppletButton::Left || button == AppletButton::Up || button == AppletButton::Right || button == AppletButton::Down;
}

// Turns the buttons that are down into presses. A button that repeats is pressed again while it is held.
class ButtonPresses final
{
public:
    using Repeats = bool (*)(AppletButton button);

    explicit ButtonPresses(Repeats repeats) :
        m_repeats(repeats)
    {
    }

    // The first update after a reset ignores the buttons that are already down, such as the one that opened a screen.
    void Reset()
    {
        m_held = {};
        m_primed = false;
    }

    std::vector<AppletButton> Update(const AppletButtons & down, uint64_t nowMs)
    {
        std::vector<AppletButton> pressed;
        for (size_t index = 0; index < down.size(); ++index)
        {
            const AppletButton button = static_cast<AppletButton>(index);
            if (!down[index])
            {
                m_held[index] = false;
                continue;
            }
            if (!m_held[index])
            {
                m_held[index] = true;
                m_repeatAt[index] = nowMs + kRepeatDelayMs;
                if (m_primed)
                {
                    pressed.push_back(button);
                }
            }
            else if (m_primed && m_repeats(button) && nowMs >= m_repeatAt[index])
            {
                m_repeatAt[index] = nowMs + kRepeatIntervalMs;
                pressed.push_back(button);
            }
        }
        m_primed = true;
        return pressed;
    }

    bool Held(AppletButton button) const { return m_held[static_cast<size_t>(button)]; }
    bool AnyHeld() const { return m_held != AppletButtons{}; }

private:
    static constexpr uint64_t kRepeatDelayMs = 400;
    static constexpr uint64_t kRepeatIntervalMs = 70;

    const Repeats m_repeats;
    AppletButtons m_held{};
    std::array<uint64_t, static_cast<size_t>(AppletButton::Count)> m_repeatAt{};
    bool m_primed = false;
};
