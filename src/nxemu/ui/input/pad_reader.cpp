#include "pad_reader.h"
#include "input_params.h"
#include <algorithm>
#include <cstring>
#include <memory>
#include <nxemu/ui/applets/applet_input.h>

namespace
{
constexpr uint64_t kMappingsMs = 5000; // the settings tell their changes; this is for those made elsewhere
constexpr Sint16 kStickThreshold = 16384;

struct SdlButton
{
    AppletButton button;
    SDL_GamepadButton sdl;
};

// As the input module maps a controller by default: by place, not by letter.
constexpr SdlButton kSdlButtons[] = {
    {AppletButton::A, SDL_GAMEPAD_BUTTON_EAST},
    {AppletButton::B, SDL_GAMEPAD_BUTTON_SOUTH},
    {AppletButton::X, SDL_GAMEPAD_BUTTON_NORTH},
    {AppletButton::Y, SDL_GAMEPAD_BUTTON_WEST},
    {AppletButton::L, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
    {AppletButton::R, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
    {AppletButton::LStick, SDL_GAMEPAD_BUTTON_LEFT_STICK},
    {AppletButton::RStick, SDL_GAMEPAD_BUTTON_RIGHT_STICK},
    {AppletButton::Plus, SDL_GAMEPAD_BUTTON_START},
    {AppletButton::Minus, SDL_GAMEPAD_BUTTON_BACK},
    {AppletButton::Home, SDL_GAMEPAD_BUTTON_GUIDE},
    {AppletButton::Left, SDL_GAMEPAD_BUTTON_DPAD_LEFT},
    {AppletButton::Up, SDL_GAMEPAD_BUTTON_DPAD_UP},
    {AppletButton::Right, SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
    {AppletButton::Down, SDL_GAMEPAD_BUTTON_DPAD_DOWN},
};

bool OnController(const std::string & engine)
{
    return !engine.empty() && engine != "keyboard" && engine != "mouse" && engine != "analog_from_button";
}

// As the input module writes it: without the checksum of the name.
std::string PadGuid(SDL_Joystick * joystick)
{
    SDL_GUID guid = SDL_GetJoystickGUID(joystick);
    std::memset(guid.data + 2, 0, 2);
    char text[33];
    SDL_GUIDToString(guid, text, sizeof(text));
    return text;
}

AppletButtons SdlButtonsDown(SDL_Gamepad * pad)
{
    AppletButtons down{};
    for (const SdlButton & entry : kSdlButtons)
    {
        down[static_cast<size_t>(entry.button)] = SDL_GetGamepadButton(pad, entry.sdl);
    }
    const Sint16 x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX);
    const Sint16 y = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
    down[static_cast<size_t>(AppletButton::Left)] |= x < -kStickThreshold;
    down[static_cast<size_t>(AppletButton::Right)] |= x > kStickThreshold;
    down[static_cast<size_t>(AppletButton::Up)] |= y < -kStickThreshold;
    down[static_cast<size_t>(AppletButton::Down)] |= y > kStickThreshold;
    return down;
}

void Add(AppletButtons & down, const AppletButtons & more)
{
    for (size_t index = 0; index < down.size(); ++index)
    {
        down[index] = down[index] || more[index];
    }
}

bool PressesSign(const AppletButtons & down)
{
    return down[static_cast<size_t>(AppletButton::Plus)] || down[static_cast<size_t>(AppletButton::Minus)] || down[static_cast<size_t>(AppletButton::Home)];
}
} // namespace

void PadReader::ReadMappings(IInputConfig & config)
{
    m_players.clear();
    m_mappedPads.clear();
    const auto read = [this](const InputParams & params) {
        if (params.Get("engine") == "sdl")
        {
            m_mappedPads.push_back(params.Get("guid"));
        }
        return OnController(params.Get("engine"));
    };
    for (uint32_t index = 0; index <= INPUT_PLAYER_HANDHELD; ++index)
    {
        const IInputMapping & mapping = config.Mapping(index);
        Player player{index, 0, 0};
        for (size_t button = 0; button < static_cast<size_t>(AppletButton::Count); ++button)
        {
            const uint32_t native = static_cast<uint32_t>(AppletNativeButton(static_cast<AppletButton>(button)));
            player.buttons |= read(InputParams::Take(mapping.GetButtonParam(native))) ? 1u << button : 0;
        }
        for (uint32_t stick = 0; stick < static_cast<uint32_t>(NativeAnalogValues::NumAnalogs); ++stick)
        {
            player.sticks |= read(InputParams::Take(mapping.GetStickParam(stick))) ? 1u << stick : 0;
        }
        if (player.buttons != 0 || player.sticks != 0)
        {
            m_players.push_back(player);
        }
    }
}

AppletButtons PadReader::Read(IInput & input, uint64_t nowMs)
{
    if (!m_mappingsRead || nowMs - m_mappingsAt >= kMappingsMs)
    {
        m_mappingsRead = true;
        m_mappingsAt = nowMs;
        ReadMappings(input.Config());
    }
    AppletButtons down{};
    for (const Player & player : m_players)
    {
        Add(down, MappedButtons(input.Config().Mapping(player.index), player.buttons, player.sticks));
    }
    bool named = false;
    int count = 0;
    const std::unique_ptr<SDL_JoystickID[], decltype(&SDL_free)> pads(SDL_GetGamepads(&count), &SDL_free);
    for (int i = 0; pads != nullptr && i < count; ++i)
    {
        // Null for one that the input module does not open, such as a Joy-Con it reads by itself.
        SDL_Gamepad * pad = SDL_GetGamepadFromID(pads[i]);
        if (pad == nullptr)
        {
            continue;
        }
        const AppletButtons own = SdlButtonsDown(pad);
        if (std::ranges::find(m_mappedPads, PadGuid(SDL_GetGamepadJoystick(pad))) == m_mappedPads.end())
        {
            Add(down, own);
        }
        if (PressesSign(own))
        {
            named = true;
            m_type = SDL_GetGamepadType(pad);
        }
    }
    if (!named && PressesSign(down))
    {
        m_type = SDL_GAMEPAD_TYPE_UNKNOWN; // mapped to another button: its name would be wrong
    }
    return down;
}

std::string PadReader::PrintedName(AppletButton button) const
{
    const char * plus = nullptr;
    const char * minus = nullptr;
    const char * home = nullptr;
    switch (m_type)
    {
    case SDL_GAMEPAD_TYPE_XBOX360:
        plus = "Start";
        minus = "Back";
        home = "Xbox";
        break;
    case SDL_GAMEPAD_TYPE_XBOXONE:
        plus = "Menu";
        minus = "View";
        home = "Xbox";
        break;
    case SDL_GAMEPAD_TYPE_PS3:
        plus = "Start";
        minus = "Select";
        home = "PS";
        break;
    case SDL_GAMEPAD_TYPE_PS4:
        plus = "Options";
        minus = "Share";
        home = "PS";
        break;
    case SDL_GAMEPAD_TYPE_PS5:
        plus = "Options";
        minus = "Create";
        home = "PS";
        break;
    default: break;
    }
    const char * name = button == AppletButton::Plus ? plus : button == AppletButton::Minus ? minus : button == AppletButton::Home ? home : nullptr;
    return name != nullptr ? name : std::string();
}
