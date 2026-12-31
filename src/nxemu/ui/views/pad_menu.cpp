#include "pad_menu.h"
#include "rml_events.h"
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ScrollTypes.h>
#include <RmlUi/Core/StringUtilities.h>
#include <algorithm>
#include <nxemu/ui/i18n/translation.h>

namespace
{
std::string Encode(const std::string & text)
{
    std::string rml = Rml::StringUtilities::EncodeRml(text);
    for (size_t at = 0; (at = rml.find('\n', at)) != std::string::npos; at += 5)
    {
        rml.replace(at, 1, "<br/>");
    }
    return rml;
}

void SetPart(Rml::Element * root, const char * id, const std::string & rml)
{
    if (Rml::Element * part = root->GetElementById(id))
    {
        part->SetInnerRML(rml);
        part->SetClass("absent", rml.empty());
    }
}
} // namespace

PadMenu::PadMenu(Rml::Element * root, Host host) :
    m_root(root),
    m_host(std::move(host))
{
    m_root->SetInnerRML("<div class=\"pad-panel\"><div class=\"pad-header\"><img id=\"pad-icon\" /><div class=\"pad-heading\"><div id=\"pad-title\" />"
                        "<div id=\"pad-details\" /></div></div><div id=\"pad-page-title\" /><div id=\"pad-page-text\" /><div id=\"pad-items\" />"
                        "<div id=\"pad-legend\" /></div>");
    Rml::Element * items = m_root->GetElementById("pad-items");
    UiEvents::Listen(items, "mousemove", [this](Rml::Event & event) {
        if (const Rml::Element * line = UiEvents::ClosestWithClass(event.GetTargetElement(), "pad-item"))
        {
            Focus(line->GetAttribute<int>("data-line", -1));
        }
    });
    UiEvents::Listen(m_root, "click", [this](Rml::Event & event) {
        if (event.GetTargetElement() == m_root)
        {
            m_host.left();
        }
        else if (const Rml::Element * line = UiEvents::ClosestWithClass(event.GetTargetElement(), "pad-item"))
        {
            Focus(line->GetAttribute<int>("data-line", -1));
            Choose();
        }
    });
}

void PadMenu::SetHeader(const std::string & icon, const std::string & title, const std::string & details)
{
    if (Rml::Element * image = m_root->GetElementById("pad-icon"))
    {
        image->SetClass("absent", icon.empty());
        if (icon.empty())
        {
            image->RemoveAttribute("src");
        }
        else
        {
            image->SetAttribute("src", icon);
        }
    }
    SetPart(m_root, "pad-title", Encode(title));
    SetPart(m_root, "pad-details", Encode(details));
}

void PadMenu::Prepare(Page page)
{
    if (m_open)
    {
        return;
    }
    m_page = std::move(page);
    m_root->SetClass("prepared", true);
    Render();
}

void PadMenu::EndPrepare()
{
    m_root->SetClass("prepared", false);
}

void PadMenu::Show(Page page)
{
    EndPrepare();
    m_page = std::move(page);
    m_open = true;
    const auto wanted = std::ranges::find_if(m_page.items, [this](const Item & item) { return item.enabled && item.id == m_page.focus; });
    const auto first = std::ranges::find_if(m_page.items, &Item::enabled);
    const auto focused = wanted != m_page.items.end() ? wanted : first;
    m_focus = focused != m_page.items.end() ? static_cast<int>(focused - m_page.items.begin()) : -1;
    m_root->SetClass("shown", true);
    Render();
}

void PadMenu::Refresh(Page page)
{
    if (!m_open)
    {
        return;
    }
    page.focus = m_focus >= 0 ? m_page.items[m_focus].id : 0;
    Show(std::move(page));
}

void PadMenu::Close()
{
    m_open = false;
    m_focus = -1;
    m_root->SetClass("shown", false);
}

void PadMenu::Render()
{
    SetPart(m_root, "pad-page-title", Encode(m_page.title));
    SetPart(m_root, "pad-page-text", Encode(m_page.text));
    std::string rml;
    for (size_t index = 0; index < m_page.items.size(); ++index)
    {
        const Item & item = m_page.items[index];
        rml += std::string("<div class=\"pad-item") + (item.enabled ? "" : " disabled") + (item.danger ? " danger" : "") + (item.adjusts ? " adjusts" : "") +
               "\" data-line=\"" + std::to_string(index) + "\">";
        rml += item.icon != nullptr ? "<img class=\"pad-item-icon\" src=\"images/" + std::string(item.icon) + ".png\" />" : std::string();
        rml += "<div class=\"pad-item-label\">" + Encode(item.label) + "</div>";
        if (!item.value.empty())
        {
            rml += "<img class=\"pad-item-less\" src=\"images/chevron-left.png\" /><div class=\"pad-item-value\">" + Encode(item.value) +
                   "</div><img class=\"pad-item-more\" src=\"images/chevron-right.png\" />";
        }
        rml += "</div>";
    }
    m_root->GetElementById("pad-items")->SetInnerRML(rml);
    SetPart(m_root, "pad-legend", "<img src=\"images/osk/button-a.png\" /><span>" + Encode(Tr("Select")) + "</span><img src=\"images/osk/button-b.png\" /><span>" +
                                      Encode(Tr("Back")) + "</span>");
    const int focus = m_focus;
    m_focus = -1;
    Focus(focus);
}

void PadMenu::Focus(int index)
{
    if (index == m_focus || index < 0 || index >= static_cast<int>(m_page.items.size()) || !m_page.items[index].enabled)
    {
        return;
    }
    Rml::Element * items = m_root->GetElementById("pad-items");
    if (m_focus >= 0)
    {
        items->GetChild(m_focus)->SetClass("focused", false);
    }
    m_focus = index;
    Rml::Element * line = items->GetChild(m_focus);
    line->SetClass("focused", true);
    if (items->GetScrollHeight() > items->GetClientHeight())
    {
        line->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest, Rml::ScrollAlignment::Nearest));
    }
}

void PadMenu::Move(int step)
{
    const int count = static_cast<int>(m_page.items.size());
    for (int tried = 1; tried <= count; ++tried)
    {
        const int index = ((m_focus + step * tried) % count + count) % count;
        if (m_page.items[index].enabled)
        {
            Focus(index);
            return;
        }
    }
}

void PadMenu::Choose()
{
    if (m_focus >= 0)
    {
        m_host.chosen(m_page.items[m_focus].id);
    }
}

void PadMenu::Press(AppletButton button)
{
    if (!m_open)
    {
        return;
    }
    switch (button)
    {
    case AppletButton::Up: Move(-1); break;
    case AppletButton::Down: Move(1); break;
    case AppletButton::Left:
    case AppletButton::Right:
        if (m_focus >= 0 && m_page.items[m_focus].adjusts)
        {
            m_host.adjusted(m_page.items[m_focus].id, button == AppletButton::Right ? 1 : -1);
        }
        break;
    case AppletButton::A: Choose(); break;
    case AppletButton::B: m_host.back(); break;
    default: break;
    }
}
