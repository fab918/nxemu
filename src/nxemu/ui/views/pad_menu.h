#pragma once
#include <functional>
#include <nxemu/ui/applets/button_presses.h>
#include <string>
#include <vector>

namespace Rml
{
class Element;
} // namespace Rml

// The menu made for a controller, over the game or the library: a column of large lines, one of them focused. The mouse
// and the keyboard drive it too. It only shows pages: its owner says what they hold and what each line does.
class PadMenu final
{
public:
    struct Item
    {
        int id = 0;
        std::string label;
        const char * icon = nullptr; // a picture of images/
        std::string value;           // on the right: what the line is set to
        bool enabled = true;
        bool danger = false;
        bool adjusts = false; // left and right change the value
    };

    struct Page
    {
        std::string title;
        std::string text;
        std::vector<Item> items;
        int focus = 0; // the line focused when the page comes; 0 for the first
    };

    struct Host
    {
        std::function<void(int id)> chosen;
        std::function<void(int id, int step)> adjusted;
        std::function<void()> back;
        std::function<void()> left; // the mouse pressed beside the menu
    };

    PadMenu(Rml::Element * root, Host host);

    void SetHeader(const std::string & icon, const std::string & title, const std::string & details);
    // Draws a page nobody sees, so that its pictures and letters are loaded before it is shown.
    void Prepare(Page page);
    void EndPrepare();
    void Show(Page page);
    // The same page with other values: the focus stays.
    void Refresh(Page page);
    void Close();
    bool IsOpen() const { return m_open; }
    void Press(AppletButton button);

private:
    PadMenu(const PadMenu &) = delete;
    PadMenu & operator=(const PadMenu &) = delete;

    void Render();
    void Focus(int index);
    void Move(int step);
    void Choose();

    Rml::Element * const m_root;
    const Host m_host;
    Page m_page;
    int m_focus = -1;
    bool m_open = false;
};
