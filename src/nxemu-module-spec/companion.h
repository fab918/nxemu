#pragma once
#include "base.h"
#include <stdint.h>

// The companion of the running game: a second-screen page (a map, the party, items...) read live from the game,
// from a .dsmod.zip package in the format of Eden Duo and Peanuts Native. The frontend shows it on a second
// screen and passes its touches back.

enum class CompanionState : uint32_t
{
    Off = 0,     // not wanted for this launch (setting, or no second screen in Auto)
    Running,     // a package runs: Frame has pages to show
    NoPackage,   // no companion package installed for this game
    Refused,     // a package was found but the runtime refused it (the log says why)
    Unavailable, // the companion runtime library is missing
};

nxinterface ICompanionScreen
{
    virtual CompanionState State() const = 0;
    // Copies the newest page into pixels (0xAARRGGBB, width * height, rows top down). With pixels null or too
    // small only width and height are given. True when a page newer than the last one copied was copied.
    virtual bool Frame(uint32_t & width, uint32_t & height, uint32_t * pixels, uint32_t pixelCapacity) = 0;
    // A finger on the page, x and y from 0 to 1 over the page as shown; down false lifts it.
    virtual void Touch(uint32_t finger, float x, float y, bool down) = 0;
    // The second screen's size in pixels, when known: packages may pick a layout for it.
    virtual void SetPanelSize(uint32_t width, uint32_t height) = 0;
    // Whether the page is on screen now; hidden, the companion stops until shown again and costs nothing.
    virtual void SetShown(bool shown) = 0;
};
