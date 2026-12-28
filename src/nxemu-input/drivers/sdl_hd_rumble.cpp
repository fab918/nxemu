// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <optional>
#include <type_traits>
#include <vector>

#include <renhdrum.h>

#include "drivers/sdl_hd_rumble.h"
#include "module_common/log.h"
#include "yuzu_common/fs/fs_util.h"
#include "yuzu_common/fs/path_util.h"

#ifdef NXEMU_SDL_HD_RUMBLE
// Added to the bundled SDL by external/sdl-patches/0001-hd-rumble.patch. Each returns 1 when the
// mode is on, 0 when the controller refused it and -1 when it is not a HIDAPI Switch controller.
extern "C"
{
    SDL_DECLSPEC int SDLCALL SDL_HDRumbleSetNoQueue(SDL_Joystick * joystick, int enable, int gap_ms, int pause_ms);
    SDL_DECLSPEC int SDLCALL SDL_HDRumbleSetNoQueueBluetooth(SDL_Joystick * joystick, int enable, int gap_ms);
    SDL_DECLSPEC int SDLCALL SDL_HDRumbleSetBluetoothAfterInput(SDL_Joystick * joystick, int enable);
}
#endif

namespace
{

struct RenHDrumApi
{
    decltype(&renhdrum_version) version;
    decltype(&renhdrum_store_create) store_create;
    decltype(&renhdrum_store_destroy) store_destroy;
    decltype(&renhdrum_store_to_config) store_to_config;
    decltype(&renhdrum_settings_resolve_pure) settings_resolve_pure;
    decltype(&renhdrum_engine_create) engine_create;
    decltype(&renhdrum_engine_destroy) engine_destroy;
    decltype(&renhdrum_engine_apply_settings) engine_apply_settings;
    decltype(&renhdrum_engine_push_half_sample) engine_push_half_sample;
    decltype(&renhdrum_engine_tick) engine_tick;
    decltype(&renhdrum_dualsense_dsp_create) dsp_create;
    decltype(&renhdrum_dualsense_dsp_destroy) dsp_destroy;
    decltype(&renhdrum_dualsense_dsp_set_half_target) dsp_set_half_target;
    decltype(&renhdrum_dualsense_dsp_fill_f32) dsp_fill_f32;
};

std::vector<std::filesystem::path> LibraryCandidates()
{
    const std::filesystem::path exe_dir = Common::FS::GetExeDirectory();
#if defined(_WIN32)
    return {exe_dir / "renhdrum.dll"};
#elif defined(__APPLE__)
    return {exe_dir / ".." / "Frameworks" / "librenhdrum.dylib", exe_dir / "librenhdrum.dylib"};
#else
    return {exe_dir / "librenhdrum.so"};
#endif
}

std::optional<RenHDrumApi> LoadApi()
{
    // Only full paths: a bare name would let the system search path pick another copy.
    SDL_SharedObject * library = nullptr;
    for (const std::filesystem::path & candidate : LibraryCandidates())
    {
        std::error_code ec;
        if (!std::filesystem::exists(candidate, ec))
        {
            continue;
        }
        library = SDL_LoadObject(Common::FS::PathToUTF8String(candidate).c_str());
        if (library != nullptr)
        {
            break;
        }
        LOG_WARNING(Input, "Could not load {}: {}", Common::FS::PathToUTF8String(candidate), SDL_GetError());
    }
    if (library == nullptr)
    {
        LOG_INFO(Input, "RenHDrum is not installed, controllers use plain rumble");
        return std::nullopt;
    }

    RenHDrumApi api{};
    bool complete = true;
    const auto load = [&](auto & function, const char * name) {
        function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(SDL_LoadFunction(library, name));
        if (function == nullptr)
        {
            LOG_WARNING(Input, "RenHDrum has no {}", name);
            complete = false;
        }
    };
    load(api.version, "renhdrum_version");
    load(api.store_create, "renhdrum_store_create");
    load(api.store_destroy, "renhdrum_store_destroy");
    load(api.store_to_config, "renhdrum_store_to_config");
    load(api.settings_resolve_pure, "renhdrum_settings_resolve_pure");
    load(api.engine_create, "renhdrum_engine_create");
    load(api.engine_destroy, "renhdrum_engine_destroy");
    load(api.engine_apply_settings, "renhdrum_engine_apply_settings");
    load(api.engine_push_half_sample, "renhdrum_engine_push_half_sample");
    load(api.engine_tick, "renhdrum_engine_tick");
    load(api.dsp_create, "renhdrum_dualsense_dsp_create");
    load(api.dsp_destroy, "renhdrum_dualsense_dsp_destroy");
    load(api.dsp_set_half_target, "renhdrum_dualsense_dsp_set_half_target");
    load(api.dsp_fill_f32, "renhdrum_dualsense_dsp_fill_f32");
    if (!complete)
    {
        SDL_UnloadObject(library);
        return std::nullopt;
    }

    const uint32_t version = api.version();
    if (!RENHDRUM_ABI_COMPATIBLE(version))
    {
        LOG_WARNING(Input, "RenHDrum {}.{}.{} does not match this build ({}.{}.{}), controllers use plain rumble",
                    version >> 16, (version >> 8) & 0xFF, version & 0xFF, RENHDRUM_VERSION >> 16,
                    (RENHDRUM_VERSION >> 8) & 0xFF, RENHDRUM_VERSION & 0xFF);
        SDL_UnloadObject(library);
        return std::nullopt;
    }
    // The library stays loaded until the process exits: engines may still be ticking at shutdown.
    LOG_INFO(Input, "RenHDrum {}.{}.{} loaded, HD Rumble is available", version >> 16, (version >> 8) & 0xFF,
             version & 0xFF);
    return api;
}

const RenHDrumApi * Api()
{
    static const std::optional<RenHDrumApi> api = LoadApi();
    return api ? &*api : nullptr;
}

constexpr uint16_t NINTENDO_VENDOR = 0x057E;
constexpr uint16_t JOYCON_LEFT_PRODUCT = 0x2006;
constexpr uint16_t JOYCON_RIGHT_PRODUCT = 0x2007;
constexpr uint16_t PRO_CONTROLLER_PRODUCT = 0x2009;
constexpr uint16_t SONY_VENDOR = 0x054C;
constexpr uint16_t DUALSENSE_PRODUCT = 0x0CE6;
constexpr uint16_t DUALSENSE_EDGE_PRODUCT = 0x0DF2;

// Minimum gap between two writes in the no-queue modes, as the RenHDrum reference bridge uses.
constexpr int NO_QUEUE_GAP_MS = 10;
// Plain queued USB writes: repeat the last vibration this often so the controller keeps it.
constexpr int64_t USB_RESEND_US = 40'000;

constexpr SdlHdRumble::Packet STOP_PACKET{0x10, 0x00, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40};

bool IsSilent(const SdlHdRumble::Packet & packet)
{
    constexpr std::array<uint8_t, 4> NEUTRAL{0x00, 0x01, 0x40, 0x40};
    return std::memcmp(packet.data() + 2, NEUTRAL.data(), NEUTRAL.size()) == 0 &&
           std::memcmp(packet.data() + 6, NEUTRAL.data(), NEUTRAL.size()) == 0;
}

// Asks the bundled SDL for the write modes the settings want; clears the flags of those it refuses.
void NegotiateTransport([[maybe_unused]] SDL_Joystick * joystick, bool bluetooth, RenHdcSettings & settings)
{
#ifdef NXEMU_SDL_HD_RUMBLE
    SDL_HDRumbleSetNoQueue(joystick, 0, 0, 0);
    SDL_HDRumbleSetNoQueueBluetooth(joystick, 0, 0);
    SDL_HDRumbleSetBluetoothAfterInput(joystick, 0);
    if (bluetooth)
    {
        settings.usb_no_queue = false;
        // The two Bluetooth modes exclude each other; the 5 ms one goes first.
        settings.bt_fast = settings.enabled && settings.bt_fast && settings.bt_after_input &&
                           SDL_HDRumbleSetNoQueueBluetooth(joystick, 1, NO_QUEUE_GAP_MS) == 1;
        settings.bt_after_input = settings.enabled && settings.bt_after_input && !settings.bt_fast &&
                                  SDL_HDRumbleSetBluetoothAfterInput(joystick, 1) == 1;
    }
    else
    {
        const int gap_ms = settings.envelope_5ms ? NO_QUEUE_GAP_MS : settings.usb_interval_ms;
        settings.usb_no_queue = settings.enabled && settings.usb_no_queue &&
                                SDL_HDRumbleSetNoQueue(joystick, 1, gap_ms, settings.usb_pause_ms) == 1;
        settings.bt_after_input = false;
        settings.bt_fast = false;
    }
#else
    // Stock SDL queues every write: the engine paces them itself.
    (void)bluetooth;
    settings.usb_no_queue = false;
    settings.bt_after_input = false;
    settings.bt_fast = false;
#endif
}

void ClearTransport([[maybe_unused]] SDL_Joystick * joystick)
{
#ifdef NXEMU_SDL_HD_RUMBLE
    SDL_HDRumbleSetNoQueue(joystick, 0, 0, 0);
    SDL_HDRumbleSetNoQueueBluetooth(joystick, 0, 0);
    SDL_HDRumbleSetBluetoothAfterInput(joystick, 0);
#endif
}

// Audio devices already playing the voice coils of a DualSense.
std::mutex s_audioDevicesMutex;
std::vector<SDL_AudioDeviceID> s_audioDevicesInUse;

// The 4-channel output of a DualSense on USB that no other controller uses yet.
SDL_AudioDeviceID FindDualSenseAudioDevice()
{
    int count = 0;
    SDL_AudioDeviceID * devices = SDL_GetAudioPlaybackDevices(&count);
    if (devices == nullptr)
    {
        return 0;
    }
    SDL_AudioDeviceID found = 0;
    std::scoped_lock lock{s_audioDevicesMutex};
    for (int i = 0; i < count && found == 0; ++i)
    {
        const char * name = SDL_GetAudioDeviceName(devices[i]);
        if (name == nullptr || (std::strstr(name, "DualSense") == nullptr && std::strstr(name, "Wireless Controller") == nullptr))
        {
            continue;
        }
        if (std::ranges::find(s_audioDevicesInUse, devices[i]) != s_audioDevicesInUse.end())
        {
            continue;
        }
        SDL_AudioSpec spec{};
        if (!SDL_GetAudioDeviceFormat(devices[i], &spec, nullptr) || spec.channels < 4)
        {
            // Channels 3 and 4 drive the voice coils; a stereo device would mix them into the speaker.
            LOG_INFO(Input, "Audio device \"{}\" has {} channels, the DualSense keeps plain rumble", name, spec.channels);
            continue;
        }
        found = devices[i];
        s_audioDevicesInUse.push_back(found);
    }
    SDL_free(devices);
    return found;
}

void ReleaseAudioDevice(SDL_AudioDeviceID device)
{
    std::scoped_lock lock{s_audioDevicesMutex};
    std::erase(s_audioDevicesInUse, device);
}

} // namespace

struct SdlHdRumble::Engine
{
    const RenHDrumApi * api;
    RenHdcEngine * handle;
    bool bluetooth;
    bool usb_no_queue;
    Packet last_packet{};
    bool repeat_last{false};
    int64_t last_write_us{0};
};

struct SdlHdRumble::VoiceCoils
{
    const RenHDrumApi * api;
    RenHdcDualSenseDsp * dsp;
    SDL_AudioDeviceID device;
    SDL_AudioStream * stream;
};

void SDLCALL SdlHdRumble::FillVoiceCoils(void * userdata, SDL_AudioStream * stream, int additional_amount,
                                         [[maybe_unused]] int total_amount)
{
    constexpr int CHANNELS = 4;
    constexpr int FRAME_BYTES = CHANNELS * static_cast<int>(sizeof(float));
    constexpr int CHUNK_FRAMES = 256;
    // Runs on SDL's audio thread. The DSP locks itself against Push on the input thread.
    const VoiceCoils * coils = static_cast<const VoiceCoils *>(userdata);
    std::array<float, CHUNK_FRAMES * CHANNELS> chunk;
    int frames = additional_amount / FRAME_BYTES;
    while (frames > 0)
    {
        const int count = std::min(frames, CHUNK_FRAMES);
        if (coils->api->dsp_fill_f32(coils->dsp, chunk.data(), static_cast<size_t>(count)) != RENHDRUM_OK)
        {
            chunk.fill(0.0f);
        }
        SDL_PutAudioStreamData(stream, chunk.data(), count * FRAME_BYTES);
        frames -= count;
    }
}

SdlHdRumble::SdlHdRumble(SDL_Joystick * joystick_) :
    m_joystick{joystick_}
{
}

bool SdlHdRumble::IsAvailable()
{
    return Api() != nullptr;
}

std::unique_ptr<SdlHdRumble> SdlHdRumble::Create(SDL_Joystick * joystick)
{
    if (joystick == nullptr || Api() == nullptr)
    {
        return nullptr;
    }
    const uint16_t vendor = SDL_GetJoystickVendor(joystick);
    const uint16_t product = SDL_GetJoystickProduct(joystick);
    if (vendor == NINTENDO_VENDOR &&
        (product == PRO_CONTROLLER_PRODUCT || product == JOYCON_LEFT_PRODUCT || product == JOYCON_RIGHT_PRODUCT))
    {
        return CreateSwitch(joystick, product == PRO_CONTROLLER_PRODUCT);
    }
    if (vendor == SONY_VENDOR && (product == DUALSENSE_PRODUCT || product == DUALSENSE_EDGE_PRODUCT))
    {
        return CreateDualSense(joystick);
    }
    return nullptr;
}

std::unique_ptr<SdlHdRumble> SdlHdRumble::CreateSwitch(SDL_Joystick * joystick, bool is_pro)
{
    const RenHDrumApi * api = Api();
    // The recommended settings of RenHDrum's own settings table.
    RenHdcStore * store = api->store_create();
    if (store == nullptr)
    {
        return nullptr;
    }
    RenHdcConfig config{};
    const bool have_config = api->store_to_config(store, &config) == RENHDRUM_OK;
    api->store_destroy(store);
    RenHdcSettings settings{};
    if (!have_config || api->settings_resolve_pure(&config, &settings) != RENHDRUM_OK || !settings.enabled)
    {
        return nullptr;
    }

    const bool bluetooth = SDL_GetJoystickConnectionState(joystick) == SDL_JOYSTICK_CONNECTION_WIRELESS;
    NegotiateTransport(joystick, bluetooth, settings);
    RenHdcEngine * handle = api->engine_create(bluetooth, is_pro);
    if (handle == nullptr)
    {
        ClearTransport(joystick);
        return nullptr;
    }
    api->engine_apply_settings(handle, &settings);

    std::unique_ptr<SdlHdRumble> rumble{new SdlHdRumble(joystick)};
    rumble->m_engine = std::make_unique<Engine>(Engine{
        .api = api,
        .handle = handle,
        .bluetooth = bluetooth,
        .usb_no_queue = settings.usb_no_queue,
    });
    const char * mode = "queued writes";
    if (settings.bt_fast)
    {
        mode = "Bluetooth 5 ms";
    }
    else if (settings.bt_after_input)
    {
        mode = "Bluetooth after input";
    }
    else if (settings.usb_no_queue)
    {
        mode = settings.envelope_5ms ? "USB 5 ms" : "USB no queue";
    }
    LOG_INFO(Input, "HD Rumble on for {} ({})", SDL_GetJoystickName(joystick) ? SDL_GetJoystickName(joystick) : "Switch controller", mode);
    return rumble;
}

std::unique_ptr<SdlHdRumble> SdlHdRumble::CreateDualSense(SDL_Joystick * joystick)
{
    if (SDL_GetJoystickConnectionState(joystick) != SDL_JOYSTICK_CONNECTION_WIRED)
    {
        // Bluetooth voice coils need a second HID handle; plain rumble for now.
        return nullptr;
    }
    // Once for the process: quitting it while the game plays sound through SDL would cut that sound.
    static const bool audio_ready = SDL_InitSubSystem(SDL_INIT_AUDIO);
    if (!audio_ready)
    {
        return nullptr;
    }
    const SDL_AudioDeviceID device = FindDualSenseAudioDevice();
    if (device == 0)
    {
        return nullptr;
    }

    const RenHDrumApi * api = Api();
    RenHdcDualSenseDsp * dsp = api->dsp_create(100, true);
    if (dsp == nullptr)
    {
        ReleaseAudioDevice(device);
        return nullptr;
    }
    std::unique_ptr<SdlHdRumble> rumble{new SdlHdRumble(joystick)};
    rumble->m_voiceCoils = std::make_unique<VoiceCoils>(VoiceCoils{
        .api = api,
        .dsp = dsp,
        .device = device,
        .stream = nullptr,
    });
    const SDL_AudioSpec spec{
        .format = SDL_AUDIO_F32,
        .channels = 4,
        .freq = 48000,
    };
    SDL_AudioStream * stream = SDL_OpenAudioDeviceStream(device, &spec, &FillVoiceCoils, rumble->m_voiceCoils.get());
    if (stream == nullptr)
    {
        LOG_WARNING(Input, "Could not open the DualSense audio device: {}", SDL_GetError());
        return nullptr;
    }
    rumble->m_voiceCoils->stream = stream;
    SDL_ResumeAudioStreamDevice(stream);
    LOG_INFO(Input, "HD Rumble on for {} (voice coils)", SDL_GetJoystickName(joystick) ? SDL_GetJoystickName(joystick) : "DualSense");
    return rumble;
}

SdlHdRumble::~SdlHdRumble()
{
    if (m_engine)
    {
        ClearTransport(m_joystick);
        Packet stop = STOP_PACKET;
        SDL_SendJoystickEffect(m_joystick, stop.data(), static_cast<int>(stop.size()));
        m_engine->api->engine_destroy(m_engine->handle);
    }
    if (m_voiceCoils)
    {
        // Destroying the stream waits for a fill in progress, so the DSP is free after it.
        if (m_voiceCoils->stream != nullptr)
        {
            SDL_DestroyAudioStream(m_voiceCoils->stream);
        }
        m_voiceCoils->api->dsp_destroy(m_voiceCoils->dsp);
        ReleaseAudioDevice(m_voiceCoils->device);
    }
}

void SdlHdRumble::Push(bool right_side, const VibrationStatus & vibration, int64_t now_us)
{
    if (m_engine)
    {
        m_engine->api->engine_push_half_sample(m_engine->handle, now_us, right_side, vibration.low_amplitude,
                                               vibration.low_frequency, vibration.high_amplitude,
                                               vibration.high_frequency);
    }
    if (m_voiceCoils)
    {
        m_voiceCoils->api->dsp_set_half_target(m_voiceCoils->dsp, right_side, vibration.low_amplitude,
                                               vibration.low_frequency, vibration.high_amplitude,
                                               vibration.high_frequency);
    }
}

bool SdlHdRumble::Tick(int64_t now_us, Packet & packet)
{
    if (!m_engine)
    {
        return false;
    }
    Packet next{};
    if (m_engine->api->engine_tick(m_engine->handle, now_us, next.data()) == 1)
    {
        m_engine->last_packet = next;
        m_engine->repeat_last = !IsSilent(next);
        m_engine->last_write_us = now_us;
        packet = next;
        return true;
    }
    if (!m_engine->bluetooth && !m_engine->usb_no_queue && m_engine->repeat_last &&
        now_us - m_engine->last_write_us >= USB_RESEND_US)
    {
        m_engine->last_write_us = now_us;
        packet = m_engine->last_packet;
        return true;
    }
    return false;
}
