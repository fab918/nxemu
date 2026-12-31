#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <nxemu/ui/applets/button_presses.h>

// The button that opens the menu over a game. The game reads it too, so the menu waits until it is held.
class MenuHold final
{
public:
    static constexpr uint64_t kHoldMs = 700;
    static constexpr uint64_t kShowAfterMs = 200; // a shorter press belongs to the game: nothing shows for it

    enum class Event
    {
        None,
        Tapped,
        Held,
    };

    // The button counts again once it is released.
    void Reset() { m_state = State::Ignored; }

    // Another button makes it a combination, which is for the game.
    Event Update(bool down, bool otherDown, uint64_t nowMs)
    {
        if (!down)
        {
            const bool tapped = m_state == State::Down && !otherDown;
            m_state = State::Up;
            return tapped ? Event::Tapped : Event::None;
        }
        if (m_state == State::Up)
        {
            m_state = State::Down;
            m_since = nowMs;
        }
        if (m_state == State::Down && otherDown)
        {
            m_state = State::Ignored;
        }
        if (m_state == State::Down && nowMs - m_since >= kHoldMs)
        {
            m_state = State::Ignored;
            return Event::Held;
        }
        return Event::None;
    }

    // From 0 to 1, how much of the wait is done; 0 while there is nothing to show.
    float Progress(uint64_t nowMs) const
    {
        if (m_state != State::Down || nowMs - m_since < kShowAfterMs)
        {
            return 0.0f;
        }
        return std::min(static_cast<float>(nowMs - m_since) / static_cast<float>(kHoldMs), 1.0f);
    }

private:
    enum class State
    {
        Up,
        Down,
        Ignored,
    };

    State m_state = State::Ignored;
    uint64_t m_since = 0;
};

// Where a button leads in a grid read line by line. pageRows: the lines L and R jump over.
inline size_t MoveInGrid(size_t position, size_t count, size_t columns, size_t pageRows, AppletButton button)
{
    if (count == 0)
    {
        return 0;
    }
    columns = std::max<size_t>(columns, 1);
    position = std::min(position, count - 1);
    const size_t row = position / columns;
    const size_t column = position % columns;
    const size_t lastRow = (count - 1) / columns;
    const auto at = [&](size_t newRow) { return std::min(newRow * columns + column, count - 1); };
    switch (button)
    {
    case AppletButton::Left: return position > 0 ? position - 1 : 0;
    case AppletButton::Right: return std::min(position + 1, count - 1);
    case AppletButton::Up: return row > 0 ? at(row - 1) : position;
    case AppletButton::Down: return row < lastRow ? at(row + 1) : position;
    case AppletButton::L: return at(row > pageRows ? row - pageRows : 0);
    case AppletButton::R: return at(std::min(row + pageRows, lastRow));
    default: return position;
    }
}
