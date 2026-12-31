#include "companion_window.h"
#include <algorithm>
#include <iterator>
#include <nxemu-core/i18n/translation.h>
#include <module_common/log.h>

namespace
{
// Half the size of the AYN Thor's bottom screen, the page size packages are made for
constexpr int kWindowWidth = 620;
constexpr int kWindowHeight = 540;
} // namespace

CompanionWindow::~CompanionWindow()
{
    Close();
}

void CompanionWindow::Update(ICompanionScreen * companion)
{
    if (companion == nullptr || companion->State() != CompanionState::Running)
    {
        Close();
        m_dismissed = false;
        return;
    }
    if (m_dismissed)
    {
        return;
    }
    if (m_window == nullptr)
    {
        if (!Open())
        {
            return;
        }
        companion->SetShown(true); // hidden since the player closed it, if they did
    }

    uint32_t width = 0;
    uint32_t height = 0;
    bool fresh = companion->Frame(width, height, m_pixels.data(), static_cast<uint32_t>(m_pixels.size()));
    if (!fresh && static_cast<uint64_t>(width) * height > m_pixels.size())
    {
        m_pixels.resize(static_cast<size_t>(width) * height);
        fresh = companion->Frame(width, height, m_pixels.data(), static_cast<uint32_t>(m_pixels.size()));
    }
    if (fresh)
    {
        if (width != m_width || height != m_height)
        {
            SDL_DestroyTexture(m_texture);
            m_texture = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, static_cast<int>(width), static_cast<int>(height));
            if (m_texture == nullptr)
            {
                LOG_WARNING(Frontend, "Companion window: no {}x{} texture: {}", width, height, SDL_GetError());
                return;
            }
            SDL_SetTextureScaleMode(m_texture, SDL_SCALEMODE_LINEAR);
            // The page keeps its shape in any window, and input events come in page pixels
            SDL_SetRenderLogicalPresentation(m_renderer, static_cast<int>(width), static_cast<int>(height), SDL_LOGICAL_PRESENTATION_LETTERBOX);
            m_width = width;
            m_height = height;
        }
        SDL_UpdateTexture(m_texture, nullptr, m_pixels.data(), static_cast<int>(width * sizeof(uint32_t)));
        m_redraw = true;
    }
    if (m_redraw && m_texture != nullptr)
    {
        SDL_SetRenderDrawColor(m_renderer, 0, 0, 0, 255);
        SDL_RenderClear(m_renderer);
        SDL_RenderTexture(m_renderer, m_texture, nullptr, nullptr);
        SDL_RenderPresent(m_renderer);
        m_redraw = false;
    }
}

bool CompanionWindow::HandleEvent(const SDL_Event & event, ICompanionScreen * companion)
{
    if (m_window == nullptr || SDL_GetWindowFromEvent(&event) != m_window)
    {
        return false;
    }
    SDL_Event local = event;
    SDL_ConvertEventToRenderCoordinates(m_renderer, &local);
    switch (local.type)
    {
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        if (companion != nullptr)
        {
            companion->SetShown(false);
        }
        Close();
        m_dismissed = true;
        break;
    case SDL_EVENT_WINDOW_EXPOSED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        m_redraw = true;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        // A touch comes as the finger events below; the mouse SDL makes of it is left out
        if (local.button.which != SDL_TOUCH_MOUSEID && local.button.button == SDL_BUTTON_LEFT)
        {
            m_mouseDown = local.button.down;
            Touch(companion, 0, local.button.x, local.button.y, m_mouseDown);
        }
        break;
    case SDL_EVENT_MOUSE_MOTION:
        if (m_mouseDown && local.motion.which != SDL_TOUCH_MOUSEID)
        {
            Touch(companion, 0, local.motion.x, local.motion.y, true);
        }
        break;
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
    {
        const bool down = local.type == SDL_EVENT_FINGER_DOWN || local.type == SDL_EVENT_FINGER_MOTION;
        const SDL_FingerID id = local.tfinger.fingerID;
        Finger * const end = std::end(m_fingers);
        Finger * slot = std::find_if(std::begin(m_fingers), end, [id](const Finger & finger) { return finger.down && finger.id == id; });
        if (slot == end && local.type == SDL_EVENT_FINGER_DOWN)
        {
            slot = std::find_if(std::begin(m_fingers), end, [](const Finger & finger) { return !finger.down; });
        }
        if (slot != end)
        {
            *slot = {id, down};
            Touch(companion, static_cast<uint32_t>(slot - m_fingers) + 1, local.tfinger.x, local.tfinger.y, down);
        }
        break;
    }
    default:
        return local.type != SDL_EVENT_KEY_DOWN && local.type != SDL_EVENT_KEY_UP; // keys still go to the game
    }
    return true;
}

void CompanionWindow::Show()
{
    m_dismissed = false;
    if (m_window != nullptr)
    {
        SDL_RaiseWindow(m_window);
    }
}

bool CompanionWindow::Open()
{
    m_window = SDL_CreateWindow(Tr("Companion screen").c_str(), kWindowWidth, kWindowHeight, SDL_WINDOW_RESIZABLE);
    m_renderer = m_window != nullptr ? SDL_CreateRenderer(m_window, nullptr) : nullptr;
    if (m_renderer == nullptr)
    {
        LOG_WARNING(Frontend, "Companion window: {}", SDL_GetError());
        Close();
        m_dismissed = true;
        return false;
    }
    return true;
}

void CompanionWindow::Close()
{
    SDL_DestroyTexture(m_texture);
    SDL_DestroyRenderer(m_renderer);
    SDL_DestroyWindow(m_window);
    m_texture = nullptr;
    m_renderer = nullptr;
    m_window = nullptr;
    m_width = m_height = 0;
    m_mouseDown = false;
    std::fill(std::begin(m_fingers), std::end(m_fingers), Finger{});
}

void CompanionWindow::Touch(ICompanionScreen * companion, uint32_t finger, float x, float y, bool down)
{
    if (companion != nullptr && m_width != 0)
    {
        companion->Touch(finger, x / static_cast<float>(m_width), y / static_cast<float>(m_height), down);
    }
}
