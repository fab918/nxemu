// SPDX-FileCopyrightText: Copyright 2026 NXEmu contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstdio>
#include <initializer_list>
#include <vector>

#include "nxemu/ui/applets/button_presses.h"
#include "nxemu/ui/input/pad_logic.h"

namespace
{

using Buttons = std::vector<AppletButton>;
int failures = 0;

void Check(bool condition, const char * what)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAILED: %s\n", what);
        ++failures;
    }
}

AppletButtons Down(std::initializer_list<AppletButton> buttons)
{
    AppletButtons down{};
    for (const AppletButton button : buttons)
    {
        down[static_cast<size_t>(button)] = true;
    }
    return down;
}

void TestPresses()
{
    ButtonPresses presses(&IsDirection);
    Check(presses.Update(Down({AppletButton::A}), 0).empty(), "a button already down is not a press");
    Check(presses.AnyHeld() && presses.Held(AppletButton::A), "it is held");
    Check(presses.Update({}, 10).empty() && !presses.AnyHeld(), "a release is not a press");
    Check(presses.Update(Down({AppletButton::A, AppletButton::Down}), 20) == Buttons{AppletButton::A, AppletButton::Down}, "two presses");
    Check(presses.Update(Down({AppletButton::A, AppletButton::Down}), 300).empty(), "no repeat before the delay");
    Check(presses.Update(Down({AppletButton::A, AppletButton::Down}), 420) == Buttons{AppletButton::Down}, "only a direction repeats");
    Check(presses.Update(Down({AppletButton::Down}), 480).empty(), "no repeat between two");
    Check(presses.Update(Down({AppletButton::Down}), 490) == Buttons{AppletButton::Down}, "the next repeat");
    presses.Reset();
    Check(!presses.AnyHeld(), "nothing is held after a reset");
    Check(presses.Update(Down({AppletButton::B}), 500).empty(), "a button held through a reset is not a press");
}

void TestHold()
{
    using Event = MenuHold::Event;
    MenuHold hold;
    Check(hold.Update(true, false, 0) == Event::None && hold.Update(true, false, 5000) == Event::None, "a button down from before does not count");
    Check(hold.Update(false, false, 5010) == Event::None, "nor its release");

    Check(hold.Update(true, false, 6000) == Event::None && hold.Progress(6100) == 0.0f, "a short press shows nothing");
    Check(hold.Update(false, false, 6150) == Event::Tapped, "a short press is a tap");

    hold.Update(true, false, 7000);
    Check(hold.Update(true, false, 7350) == Event::None && hold.Progress(7350) == 0.5f, "half of the wait");
    Check(hold.Update(true, false, 7700) == Event::Held && hold.Progress(7700) == 0.0f, "held");
    Check(hold.Update(true, false, 9000) == Event::None, "held only once");
    Check(hold.Update(false, false, 9010) == Event::None, "the release after it is no tap");

    hold.Update(true, false, 10000);
    Check(hold.Update(true, true, 10100) == Event::None && hold.Update(true, false, 11000) == Event::None, "another button cancels the wait");
    Check(hold.Update(false, false, 11010) == Event::None, "and the tap");

    hold.Update(true, false, 12000);
    hold.Reset();
    Check(hold.Update(true, false, 13000) == Event::None && hold.Update(false, false, 13010) == Event::None, "a reset forgets the button");
}

void TestGrid()
{
    // Ten games in lines of four: the last line has two.
    const auto move = [](size_t from, AppletButton button) { return MoveInGrid(from, 10, 4, 2, button); };
    Check(move(0, AppletButton::Left) == 0 && move(9, AppletButton::Right) == 9, "the ends");
    Check(move(3, AppletButton::Right) == 4 && move(4, AppletButton::Left) == 3, "from a line to the next");
    Check(move(1, AppletButton::Down) == 5 && move(5, AppletButton::Up) == 1, "up and down");
    Check(move(7, AppletButton::Down) == 9, "down to a shorter line");
    Check(move(9, AppletButton::Down) == 9 && move(2, AppletButton::Up) == 2, "no line there");
    Check(move(1, AppletButton::R) == 9 && move(9, AppletButton::L) == 1, "a page");
    Check(move(5, AppletButton::R) == 9 && move(5, AppletButton::L) == 1, "less than a page left");
    Check(move(5, AppletButton::A) == 5, "another button moves nothing");
    Check(MoveInGrid(5, 0, 4, 2, AppletButton::Down) == 0, "no game");
    Check(MoveInGrid(50, 3, 0, 1, AppletButton::Up) == 1, "a position that is gone, before the columns are known");
}

} // namespace

int main()
{
    TestPresses();
    TestHold();
    TestGrid();
    if (failures == 0)
    {
        std::puts("pad_menu: OK");
    }
    return failures == 0 ? 0 : 1;
}
