// The part of the main window that a controller drives: the menu over a game, and the library.
#include "main_window.h"
#include "message_dialog.h"
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Input.h>
#include <RmlUi/Core/StringUtilities.h>
#include <algorithm>
#include <cmath>
#include <nxemu-audio/audio_settings_identifiers.h>
#include <nxemu-core/settings/identifiers.h>
#include <nxemu-core/settings/settings.h>
#include <nxemu-module-spec/input.h>
#include <nxemu-module-spec/operating_system.h>
#include <nxemu-module-spec/video.h>
#include <nxemu/settings/ui_settings.h>
#include <nxemu/ui/i18n/translation.h>
#include <string>
#include <utility>

namespace
{
constexpr uint64_t kHoldHintMs = 2200;
constexpr int kHoldHints = 3; // in one game: after that the player knows, or does not want to
constexpr int kPrepareFrames = 3;
constexpr int kVolumeStep = 5;
constexpr int kVolumeMax = 200;

enum PadItem : int
{
    kPadBack = 1,
    kPadLeave,
    kPadResume,
    kPadSaveState,
    kPadLoadState,
    kPadSpeed,
    kPadVolume,
    kPadPicture,
    kPadConsoleMode,
    kPadFilter,
    kPadFullscreen,
    kPadPerformance,
    kPadCheats,
    kPadAllCheats,
    kPadRestart,
    kPadStop,
    kPadExit,
    kPadConfirm,
    kPadView,
    kPadSort,
    kPadDetails,
    kPadProfile,
    kPadStateFirst = 100,
    kPadCheatFirst = 1000000, // by place in m_padCheats
};

AppletButton MenuButton()
{
    switch (static_cast<ControllerMenuButton>(uiSettings.controllerMenuButton))
    {
    case ControllerMenuButton::Plus: return AppletButton::Plus;
    case ControllerMenuButton::Minus: return AppletButton::Minus;
    case ControllerMenuButton::Home: return AppletButton::Home;
    default: return AppletButton::Count;
    }
}

bool Down(const AppletButtons & buttons, AppletButton button)
{
    return button != AppletButton::Count && buttons[static_cast<size_t>(button)];
}

std::string OnOff(bool on)
{
    return on ? Tr("On") : Tr("Off");
}

PadMenu::Item Line(int id, std::string label, const char * icon, std::string value = {}, bool adjusts = false)
{
    PadMenu::Item item;
    item.id = id;
    item.label = std::move(label);
    item.icon = icon;
    item.value = std::move(value);
    item.adjusts = adjusts;
    return item;
}
} // namespace

std::unique_ptr<PadMenu> MainWindow::CreatePadMenu()
{
    // Only noted here: what a line does can change the document, which must wait until its event is over.
    const auto note = [this](int id, int step) { m_padChoices.emplace_back(id, step); };
    return std::make_unique<PadMenu>(m_document->GetElementById("pad-menu"), PadMenu::Host{
                                                                                 [note](int id) { note(id, 0); },
                                                                                 note,
                                                                                 [note] { note(kPadBack, 0); },
                                                                                 [note] { note(kPadLeave, 0); },
                                                                             });
}

std::vector<AppletButton> MainWindow::ReadPad()
{
    if (m_launchOptions.headless || !m_session.IsValid() || m_session.IsLaunching() || SDL_GetKeyboardFocus() == nullptr)
    {
        m_padPresses.Reset();
        m_padDown = {};
        return {};
    }
    const uint64_t now = SDL_GetTicks();
    m_padDown = m_padReader.Read(m_session.Modules().Input(), now);
    return m_padPresses.Update(m_padDown, now);
}

void MainWindow::PressMessage(MessageDialog & dialog)
{
    for (const AppletButton button : ReadPad())
    {
        dialog.Press(button);
    }
}

bool MainWindow::GamePlays() const
{
    const EmulatorSession::Phase phase = m_session.CurrentPhase();
    return m_session.IsValid() && m_session.IsRunning() && !m_session.IsLaunching() && !m_session.ImportingShaders() &&
           (phase == EmulatorSession::Phase::Running || phase == EmulatorSession::Phase::Paused);
}

bool MainWindow::AppletShown() const
{
    return m_softwareKeyboard->Visible() || m_miiEditor->Visible() || m_appletMessage->Visible();
}

void MainWindow::UpdatePad()
{
    const std::vector<AppletButton> presses = ReadPad();
    const bool plays = GamePlays();
    if (m_padMenu->IsOpen() && (m_padOverGame ? !plays || !m_session.IsPaused() : m_session.IsRunning() || m_session.IsLaunching() || !m_pendingGame.empty()))
    {
        ClosePadMenu(false); // the game stopped or went on by other means, or one starts
    }
    if (m_padFocusMenu)
    {
        m_padFocusMenu = false;
        m_gameMenu->FocusFirst();
    }
    for (const AppletButton button : presses)
    {
        PressPad(button, plays);
    }
    std::vector<std::pair<int, int>> choices;
    choices.swap(m_padChoices);
    for (const auto & [id, step] : choices)
    {
        if (m_padMenu->IsOpen())
        {
            RunPadChoice(id, step);
        }
    }
    if (m_padMenu->IsOpen() && m_padFullscreen != m_window.IsFullscreen())
    {
        m_padMenu->Refresh(BuildPadPage(m_padPages.back()));
    }
    // The button that closed the menu would be the first thing the game sees.
    if (m_padResumeDue && !m_padPresses.AnyHeld())
    {
        m_padResumeDue = false;
        if (plays && m_session.IsPaused())
        {
            m_session.TogglePause();
        }
    }
    if (!plays)
    {
        m_padResumeDue = false;
        m_padResumeAfterWork = false;
    }
    PreparePadMenu(plays);
    UpdateMenuHold(plays);
    m_document->SetClass("pad-paused", m_padMenu->IsOpen() || m_padResumeDue || m_padResumeAfterWork);
    m_document->SetClass("pad-mode", m_padMode);
}

void MainWindow::PressPad(AppletButton button, bool plays)
{
    if (DialogOpen())
    {
        // The controller settings and a shortcut being chosen want the button itself.
        if (button == AppletButton::B && !m_controllerDialog->IsVisible() && !m_advancedDialog->AsksShortcut())
        {
            Rml::Context * context = m_window.FrontContext();
            context->ProcessKeyDown(Rml::Input::KI_ESCAPE, 0);
            context->ProcessKeyUp(Rml::Input::KI_ESCAPE, 0);
        }
        return;
    }
    if (AppletShown())
    {
        return;
    }
    if (m_padMenu->IsOpen())
    {
        m_padMode = true;
        if (button == AppletButton::Plus || button == MenuButton())
        {
            ClosePadMenu(true);
        }
        else
        {
            m_padMenu->Press(button);
        }
    }
    else if (m_gameMenu->IsOpen())
    {
        m_padMode = true;
        m_gameMenu->Press(button);
    }
    else if (plays)
    {
        return; // for the game
    }
    else if (m_phase == EmulatorSession::Phase::Loading)
    {
        if (button == AppletButton::A && m_loadingScreen->RequestContinue())
        {
            m_session.Modules().Video().ContinueShadersInBackground();
        }
    }
    else if (m_phase == EmulatorSession::Phase::Idle && m_pendingGame.empty() && !m_shaderImportDialog->Busy())
    {
        m_padMode = true;
        PressLibrary(button);
    }
}

void MainWindow::UpdateMenuHold(bool plays)
{
    if (!plays)
    {
        m_padHintsShown = 0;
        m_padHintUntil = 0;
    }
    const AppletButton button = MenuButton();
    const uint64_t now = SDL_GetTicks();
    if (!plays || button == AppletButton::Count || m_padMenu->IsOpen() || m_padResumeDue || DialogOpen() || AppletShown() || m_menuBar->IsOpen() || m_gameMenu->IsOpen() ||
        m_session.CurrentStateWork() != EmulatorSession::StateWork::None)
    {
        m_menuHold.Reset();
        m_padHintUntil = 0;
    }
    else
    {
        bool other = false;
        for (size_t index = 0; index < m_padDown.size(); ++index)
        {
            const AppletButton candidate = static_cast<AppletButton>(index);
            other = other || (m_padDown[index] && candidate != button && !IsDirection(candidate));
        }
        switch (m_menuHold.Update(Down(m_padDown, button), other, now))
        {
        case MenuHold::Event::Tapped:
            if (m_padHintsShown < kHoldHints)
            {
                m_padHintsShown++;
                m_padHintUntil = now + kHoldHintMs;
            }
            break;
        case MenuHold::Event::Held:
            m_padHintsShown = kHoldHints;
            m_padHintUntil = 0;
            m_padMode = true;
            OpenPadMenu();
            break;
        case MenuHold::Event::None: break;
        }
    }

    const float progress = m_menuHold.Progress(now);
    const bool shown = progress > 0.0f || now < m_padHintUntil;
    Rml::Element * hold = m_document->GetElementById("pad-hold");
    if (shown && !hold->IsClassSet("shown"))
    {
        const std::string name = m_padReader.PrintedName(button);
        Rml::Element * sign = m_document->GetElementById("pad-hold-button");
        sign->SetClass("named", !name.empty() || button != AppletButton::Plus);
        sign->SetInnerRML(!name.empty()                      ? Rml::StringUtilities::EncodeRml(name)
                          : button == AppletButton::Plus     ? "<img src=\"images/osk/button-plus.png\" />"
                          : button == AppletButton::Minus    ? "-"
                                                             : "Home");
        SetText("pad-hold-text", Tr("Hold to open the menu"));
    }
    hold->SetClass("shown", shown);
    hold->SetClass("holding", progress > 0.0f);
    if (progress > 0.0f)
    {
        m_document->GetElementById("pad-hold-fill")->SetProperty(Rml::PropertyId::Width, Rml::Property(progress * 100.0f, Rml::Unit::PERCENT));
    }
}

void MainWindow::SetPadHeader()
{
    const Rml::Element * icon = m_document->GetElementById("title-game-icon");
    const std::string played = PlayTime::Duration(m_playTime.Of(m_playingProgram).seconds);
    m_padMenu->SetHeader(icon != nullptr && m_document->IsClassSet("has-game-icon") ? icon->GetAttribute<Rml::String>("src", "") : std::string(),
                         SettingsStore::GetInstance().GetString(NXCoreSetting::GameName), played.empty() ? std::string() : Tr("Play time") + " · " + played);
}

// The first opening would otherwise load the pictures and letters of the menu while it slides in.
void MainWindow::PreparePadMenu(bool plays)
{
    if (!plays)
    {
        m_padPrepared = 0;
        m_padMenu->EndPrepare();
        return;
    }
    if (m_padPrepared >= kPrepareFrames)
    {
        return;
    }
    if (m_padPrepared == 0 && !m_padMenu->IsOpen())
    {
        SetPadHeader();
        m_padMenu->Prepare(BuildPadPage(PadPage::Game));
    }
    if (++m_padPrepared == kPrepareFrames)
    {
        m_padMenu->EndPrepare();
    }
}

void MainWindow::TogglePadMenu()
{
    if (m_padMenu->IsOpen())
    {
        ClosePadMenu(true);
    }
    else if (!DialogOpen() && !AppletShown())
    {
        OpenPadMenu();
    }
}

void MainWindow::OpenPadMenu()
{
    m_padOverGame = GamePlays();
    if (m_padOverGame)
    {
        if (m_session.CurrentStateWork() != EmulatorSession::StateWork::None)
        {
            return;
        }
        m_padPausedGame = !m_session.IsPaused();
        if (m_padPausedGame)
        {
            m_session.TogglePause();
        }
        SetPadHeader();
    }
    else
    {
        if (m_session.IsRunning() || m_session.IsLaunching() || !m_pendingGame.empty())
        {
            return;
        }
        m_padMenu->SetHeader("images/window-icon.png", "NXEmu", TrCount("%n game", "%n games", m_games.size()));
    }
    m_menuBar->Close();
    m_gameMenu->Close();
    m_padPages.clear();
    m_padChoices.clear();
    PushPadPage(m_padOverGame ? PadPage::Game : PadPage::Library);
}

void MainWindow::ClosePadMenu(bool resume)
{
    m_padMenu->Close();
    m_padPages.clear();
    m_padChoices.clear();
    m_padResumeDue = resume && m_padOverGame && m_padPausedGame;
}

void MainWindow::PushPadPage(PadPage page)
{
    m_padPages.push_back(page);
    m_padMenu->Show(BuildPadPage(page));
}

void MainWindow::PopPadPage()
{
    const PadPage left = m_padPages.back();
    m_padPages.pop_back();
    if (m_padPages.empty())
    {
        ClosePadMenu(true);
        return;
    }
    // Back on the line that led there.
    PadMenu::Page page = BuildPadPage(m_padPages.back());
    switch (left)
    {
    case PadPage::States: page.focus = kPadLoadState; break;
    case PadPage::Picture: page.focus = kPadPicture; break;
    case PadPage::Cheats: page.focus = kPadCheats; break;
    case PadPage::ConfirmLoad: page.focus = kPadStateFirst + static_cast<int>(m_padState); break;
    case PadPage::ConfirmRestart: page.focus = kPadRestart; break;
    case PadPage::ConfirmStop: page.focus = kPadStop; break;
    case PadPage::ConfirmExit: page.focus = kPadExit; break;
    default: break;
    }
    m_padMenu->Show(std::move(page));
}

void MainWindow::ReadPadCheats()
{
    m_padCheats.clear();
    if (m_session.IsValid() && m_session.IsRunning())
    {
        m_session.Modules().OperatingSystem().VisitCheats(
            [](uint32_t id, const char *, const char * name, bool enabled, void * context) {
                static_cast<std::vector<PadCheat> *>(context)->push_back({id, name, enabled});
            }, &m_padCheats);
    }
}

PadMenu::Page MainWindow::BuildPadPage(PadPage kind)
{
    PadMenu::Page page;
    const auto confirm = [&page](std::string title, std::string text, std::string label) {
        page.title = std::move(title);
        page.text = std::move(text);
        PadMenu::Item yes = Line(kPadConfirm, std::move(label), "check");
        yes.danger = true;
        page.items.push_back(Line(kPadBack, Tr("Cancel"), "chevron-left"));
        page.items.push_back(std::move(yes));
    };
    m_padFullscreen = m_window.IsFullscreen();
    switch (kind)
    {
    case PadPage::Game:
    {
        const SettingsStore & store = SettingsStore::GetInstance();
        const bool canUseStates = CanUseStates();
        m_states = canUseStates ? SaveStates::List(m_session.Modules().OperatingSystem().GetProgramId()) : std::vector<SaveStates::Entry>();
        page.items.push_back(Line(kPadResume, Tr("Resume"), "play"));
        page.items.push_back(Line(kPadSaveState, Tr("Save state"), "save"));
        page.items.back().enabled = canUseStates;
        page.items.push_back(Line(kPadLoadState, Tr("Load state"), "history", m_states.empty() ? std::string() : PlayTime::Ago(m_states.front().time)));
        page.items.back().enabled = !m_states.empty();
        page.items.push_back(Line(kPadSpeed, Tr("Speed"), "bolt", SpeedLabel(), true));
        const bool muted = store.GetBool(NXAudioSetting::Muted);
        page.items.push_back(Line(kPadVolume, Tr("Volume"), muted ? "volume-muted" : "volume", muted ? Tr("Muted") : std::to_string(store.GetInt(NXAudioSetting::Volume)) + " %", true));
        page.items.push_back(Line(kPadPicture, Tr("Picture"), "picture"));
        ReadPadCheats();
        if (!m_padCheats.empty())
        {
            page.items.push_back(Line(kPadCheats, Tr("Cheats"), "target", std::to_string(std::ranges::count_if(m_padCheats, &PadCheat::enabled)) + " / " + std::to_string(m_padCheats.size())));
        }
        page.items.push_back(Line(kPadRestart, Tr("Restart the game"), "restart"));
        page.items.push_back(Line(kPadStop, Tr("Quit the game"), "stop"));
        page.items.push_back(Line(kPadExit, Tr("Exit NXEmu"), "power"));
        break;
    }
    case PadPage::States:
        page.title = Tr("Load state");
        for (size_t index = 0; index < m_states.size(); ++index)
        {
            page.items.push_back(Line(kPadStateFirst + static_cast<int>(index), PlayTime::Date(m_states[index].time), "history", PlayTime::Ago(m_states[index].time)));
        }
        break;
    case PadPage::Picture:
        page.title = Tr("Picture");
        page.items.push_back(Line(kPadConsoleMode, Tr("Console mode"), GameDocked() ? "docked" : "handheld", GameDocked() ? Tr("Docked") : Tr("Handheld"), true));
        page.items.push_back(Line(kPadFilter, Tr("Graphics profile"), "sliders", PictureFilterLabel(), true));
        page.items.push_back(Line(kPadFullscreen, Tr("Fullscreen"), "maximize", OnOff(m_padFullscreen), true));
        page.items.push_back(Line(kPadPerformance, Tr("Show performance"), "gauge", OnOff(uiSettings.showPerformance), true));
        break;
    case PadPage::Cheats:
        ReadPadCheats();
        page.title = Tr("Cheats");
        if (m_padCheats.size() > 1)
        {
            page.items.push_back(Line(kPadAllCheats, Tr("Enable / disable all"), nullptr));
        }
        for (size_t index = 0; index < m_padCheats.size(); ++index)
        {
            page.items.push_back(Line(kPadCheatFirst + static_cast<int>(index), m_padCheats[index].name, nullptr, OnOff(m_padCheats[index].enabled), true));
        }
        break;
    case PadPage::ConfirmLoad: confirm(Tr("Load state"), LoadQuestion(m_states[m_padState]), Tr("Load state")); break;
    case PadPage::ConfirmRestart: confirm(Tr("Restart the game"), StopQuestion(), Tr("Restart the game")); break;
    case PadPage::ConfirmStop: confirm(Tr("Quit the game"), StopQuestion(), Tr("Quit the game")); break;
    case PadPage::ConfirmExit:
        confirm(Tr("Exit NXEmu"), m_padOverGame ? StopQuestion() : std::string(), Tr("Exit NXEmu"));
        break;
    case PadPage::Library:
        page.items.push_back(Line(kPadView, Tr("View"), uiSettings.gameListView ? "view-list" : "view-grid", uiSettings.gameListView ? Tr("List") : Tr("Grid"), true));
        page.items.push_back(Line(kPadSort, Tr("Sort games"), "sort", GameSortLabel(), true));
        page.items.push_back(Line(kPadDetails, Tr("Details"), "details", OnOff(uiSettings.showGameDetails), true));
        if (m_profiles.size() > 1)
        {
            page.items.push_back(Line(kPadProfile, Tr("Profile"), "user", m_profiles[UserProfiles::Active(m_profiles.size())].name, true));
        }
        page.items.push_back(Line(kPadExit, Tr("Exit NXEmu"), "power"));
        break;
    }
    return page;
}

void MainWindow::RunPadChoice(int id, int step)
{
    if (id >= kPadCheatFirst)
    {
        const size_t cheat = static_cast<size_t>(id - kPadCheatFirst);
        if (cheat < m_padCheats.size())
        {
            Run(static_cast<Action>(static_cast<int>(Action::CheatFirst) + static_cast<int>(m_padCheats[cheat].id)));
        }
        m_padMenu->Refresh(BuildPadPage(m_padPages.back()));
        return;
    }
    if (id >= kPadStateFirst)
    {
        m_padState = static_cast<size_t>(id - kPadStateFirst);
        PushPadPage(PadPage::ConfirmLoad);
        return;
    }
    const int forward = step != 0 ? step : 1; // choosing a line steps through its values
    switch (id)
    {
    case kPadBack: PopPadPage(); return;
    case kPadLeave: ClosePadMenu(true); return;
    case kPadResume:
        m_padPausedGame = true; // also when the game was paused before the menu
        ClosePadMenu(true);
        return;
    case kPadSaveState:
        ClosePadMenu(false);
        QuickSave();
        ResumeAfterWork();
        return;
    case kPadLoadState: PushPadPage(PadPage::States); return;
    case kPadPicture: PushPadPage(PadPage::Picture); return;
    case kPadCheats: PushPadPage(PadPage::Cheats); return;
    case kPadAllCheats: Run(Action::ToggleAllCheats); break;
    case kPadFilter: StepPictureFilter(forward); break;
    case kPadRestart:
    case kPadStop:
    case kPadExit:
    {
        const PadPage question = id == kPadRestart ? PadPage::ConfirmRestart : id == kPadStop ? PadPage::ConfirmStop : PadPage::ConfirmExit;
        if (m_padOverGame && !AsksBeforeStopping())
        {
            LeaveFromPad(question);
        }
        else
        {
            PushPadPage(question);
        }
        return;
    }
    case kPadConfirm: LeaveFromPad(m_padPages.back()); return;
    case kPadSpeed: StepSpeed(forward); break;
    case kPadConsoleMode: Run(Action::ToggleDockedMode); break;
    case kPadVolume:
    {
        SettingsStore & store = SettingsStore::GetInstance();
        if (step == 0 || store.GetBool(NXAudioSetting::Muted))
        {
            store.SetBool(NXAudioSetting::Muted, !store.GetBool(NXAudioSetting::Muted));
        }
        else
        {
            store.SetInt(NXAudioSetting::Volume, std::clamp(store.GetInt(NXAudioSetting::Volume) + step * kVolumeStep, 0, kVolumeMax));
        }
        m_session.FlushSettings();
        UpdateStatusWidgets();
        break;
    }
    case kPadFullscreen: Run(Action::ToggleFullscreen); break;
    case kPadPerformance: Run(Action::TogglePerformance); break;
    case kPadView: Run(uiSettings.gameListView ? Action::ShowGridView : Action::ShowListView); break;
    case kPadSort: StepGameSort(forward); break;
    case kPadDetails: Run(Action::ToggleGameDetails); break;
    case kPadProfile:
    {
        const int count = static_cast<int>(m_profiles.size());
        const int next = (UserProfiles::Active(m_profiles.size()) + forward + count) % count;
        Run(static_cast<Action>(static_cast<int>(Action::ProfileFirst) + next));
        break;
    }
    default: return;
    }
    m_padMenu->Refresh(BuildPadPage(m_padPages.back()));
}

void MainWindow::ResumeAfterWork()
{
    const bool works = m_session.CurrentStateWork() != EmulatorSession::StateWork::None;
    m_padResumeAfterWork = m_padPausedGame && works;
    m_padResumeDue = m_padPausedGame && !works; // it could not start
}

// What the question of a page was about, once answered.
void MainWindow::LeaveFromPad(PadPage question)
{
    const bool overGame = m_padOverGame;
    ClosePadMenu(false);
    switch (question)
    {
    case PadPage::ConfirmLoad:
        StartLoadingState(m_padState);
        ResumeAfterWork();
        break;
    case PadPage::ConfirmRestart: RestartGame(); break;
    case PadPage::ConfirmStop: m_session.StopAfterStateWork(); break;
    case PadPage::ConfirmExit:
        if (overGame)
        {
            m_quit = true;
        }
        else
        {
            RequestQuit();
        }
        break;
    default: break;
    }
}

bool MainWindow::HandlePadMenuKey(const SDL_KeyboardEvent & event)
{
    // A key let go is for the game too, which may have seen it go down.
    if (!m_padMenu->IsOpen() || event.type != SDL_EVENT_KEY_DOWN)
    {
        return false;
    }
    // Escape goes back one page, and closes the menu from the first one.
    if (event.key != SDLK_ESCAPE && Hotkeys::Get(HotkeyId::GameMenu).Matches(event))
    {
        if (!event.repeat)
        {
            Post(Action::GameMenu);
        }
        return true;
    }
    switch (event.key)
    {
    case SDLK_UP: m_padMenu->Press(AppletButton::Up); break;
    case SDLK_DOWN: m_padMenu->Press(AppletButton::Down); break;
    case SDLK_LEFT: m_padMenu->Press(AppletButton::Left); break;
    case SDLK_RIGHT: m_padMenu->Press(AppletButton::Right); break;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
        if (!event.repeat)
        {
            m_padMenu->Press(AppletButton::A);
        }
        break;
    case SDLK_ESCAPE:
    case SDLK_BACKSPACE:
        if (!event.repeat)
        {
            m_padMenu->Press(AppletButton::B);
        }
        break;
    default: break;
    }
    return true;
}

void MainWindow::PressLibrary(AppletButton button)
{
    if (button == AppletButton::Plus || button == MenuButton())
    {
        OpenPadMenu();
        return;
    }
    if (m_shownGames.empty())
    {
        return;
    }
    const auto selected = std::ranges::find_if(m_shownGames, [this](size_t game) {
        return m_games[game].path == m_selectedPath && m_games[game].programId == m_selectedProgramId;
    });
    if (selected == m_shownGames.end())
    {
        // The first press only shows where it starts: at the first game in sight.
        Rml::Element * grid = m_document->GetElementById("games-grid");
        const size_t row = m_gameRowHeight > 0.0f ? static_cast<size_t>(std::ceil(grid->GetScrollTop() / m_gameRowHeight)) : 0;
        ShowGame(std::min(row * m_gameColumns, m_shownGames.size() - 1));
        return;
    }
    const size_t position = static_cast<size_t>(selected - m_shownGames.begin());
    if (button == AppletButton::A)
    {
        Post(Action::PlaySelectedGame);
        return;
    }
    if (button == AppletButton::X)
    {
        ShowGame(position);
        if (m_selectedGame != nullptr)
        {
            m_pendingGameMenu = m_selectedGame;
            m_gameMenuPoint = m_selectedGame->GetAbsoluteOffset(Rml::BoxArea::Border) +
                              Rml::Vector2f(uiSettings.gameListView ? m_selectedGame->GetOffsetWidth() * 0.3f : m_selectedGame->GetOffsetWidth() * 0.6f,
                                            m_selectedGame->GetOffsetHeight() * 0.5f);
            m_padFocusMenu = true;
        }
        return;
    }
    Rml::Element * grid = m_document->GetElementById("games-grid");
    const size_t pageRows = m_gameRowHeight > 0.0f ? std::max<size_t>(static_cast<size_t>(grid->GetClientHeight() / m_gameRowHeight), 1) : 1;
    if (const size_t next = MoveInGrid(position, m_shownGames.size(), m_gameColumns, pageRows, button); next != position)
    {
        ShowGame(next);
    }
}

// Selects a game of the list and brings it in sight. Only the rows near the view exist, so it scrolls first.
void MainWindow::ShowGame(size_t position)
{
    Rml::Element * grid = m_document->GetElementById("games-grid");
    if (m_gameRowHeight > 0.0f && m_gameColumns > 0)
    {
        const float padding = grid->GetBox().GetEdge(Rml::BoxArea::Padding, Rml::BoxEdge::Top);
        const float top = static_cast<float>(position / m_gameColumns) * m_gameRowHeight;
        const float bottom = top + m_gameRowHeight + padding;
        const float scroll = grid->GetScrollTop();
        if (top < scroll)
        {
            grid->SetScrollTop(top);
        }
        else if (bottom > scroll + grid->GetClientHeight())
        {
            grid->SetScrollTop(bottom - grid->GetClientHeight());
        }
        RenderVisibleGames();
    }
    const int game = static_cast<int>(m_shownGames[position]);
    for (int index = 0; index < grid->GetNumChildren(); ++index)
    {
        if (grid->GetChild(index)->GetAttribute<int>("data-game", -1) == game)
        {
            SelectGame(grid->GetChild(index));
            return;
        }
    }
}
