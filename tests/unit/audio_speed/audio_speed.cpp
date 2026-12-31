// SPDX-License-Identifier: GPL-2.0-or-later
// Fast-forward: the sink plays more of the game's audio in the same time, at the same pitch and
// without clicks, also while the speed changes.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "nxemu-audio/audio_settings.h"
#include "nxemu-audio/sink/sink_stream.h"

AudioSettings audioSettings{};

namespace {

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

struct Host final : IAudioHost {
    uint64_t GlobalTimeNs() const override { return time_ns; }
    uint64_t GlobalTimeUs() const override { return time_ns / 1000; }
    bool IsPaused() const override { return false; }
    bool IsShuttingDown() const override { return false; }
    uint32_t GameSpeed() const override { return speed; }
    bool SurroundAllowed() const override { return false; }
    void GuestChannelsChanged() override {}
    uint64_t time_ns{};
    uint32_t speed{100};
};

constexpr uint64_t kBlock = 240;
constexpr double kRate = 48'000.0;
constexpr double kTwoPi = 6.283185307179586;

// A voice of 130 Hz and its harmonics, or one note
struct Sound {
    double pitch;
    int harmonics;
    int16_t At(uint64_t frame) const {
        double sum = 0.0;
        for (int i = 1; i <= harmonics; ++i) sum += std::sin(kTwoPi * pitch * i * frame / kRate + i) / i;
        return static_cast<int16_t>(std::lround(sum * 6000.0));
    }
};

// The channels are the same sound at different volumes
int16_t Channel(int16_t sample, uint32_t channel) {
    constexpr int parts[] = {4, -4, 2, -2, 1, -1};
    return static_cast<int16_t>(sample * parts[channel] / 4);
}

void Queue(AudioSinkStream& stream, const Sound& sound, uint32_t buffers, uint32_t channels) {
    uint64_t position = 0;
    for (uint32_t i = 0; i < buffers; ++i) {
        std::vector<int16_t> samples;
        for (uint64_t frame = 0; frame < kBlock; ++frame, ++position) {
            for (uint32_t channel = 0; channel < channels; ++channel) samples.push_back(Channel(sound.At(position), channel));
        }
        AudioSinkBuffer buffer{.frames = kBlock, .frames_played = 0, .tag = i, .consumed = false, .channels = channels, .stored_frames = 0};
        stream.AppendBuffer(buffer, samples);
    }
}

struct Stream final : AudioSinkStream {
    Stream(IAudioHost& host, uint32_t channels) : AudioSinkStream{host, AudioStreamType::Render} {
        ResetDeviceChannels(channels);
        SetSystemChannels(channels);
    }
};

double Strength(const std::vector<int16_t>& sound, double pitch) {
    double re = 0.0, im = 0.0;
    for (size_t i = 0; i < sound.size(); ++i) {
        const double window = 0.5 - 0.5 * std::cos(kTwoPi * i / sound.size());
        re += window * sound[i] * std::cos(kTwoPi * pitch * i / kRate);
        im += window * sound[i] * std::sin(kTwoPi * pitch * i / kRate);
    }
    return std::sqrt(re * re + im * im) * 4.0 / sound.size();
}

// No jump that the sound of the game does not have
bool Clicks(const std::vector<int16_t>& played, const Sound& sound) {
    int most = 0;
    for (uint64_t i = 1; i < 48'000; ++i) most = std::max(most, std::abs(sound.At(i) - sound.At(i - 1)));
    for (size_t i = 1; i < played.size(); ++i) {
        if (std::abs(played[i] - played[i - 1]) > most * 5 / 4 + 4) return true;
    }
    return false;
}

std::vector<int16_t> Play(Stream& stream, uint64_t callbacks, uint64_t device_frames, uint32_t channels) {
    std::vector<int16_t> first;
    for (uint64_t i = 0; i < callbacks; ++i) {
        std::vector<int16_t> block(device_frames * channels);
        stream.ProcessAudioOutAndRender(block, device_frames);
        for (uint64_t frame = 0; frame < device_frames; ++frame) {
            const int16_t sample = block[frame * channels];
            first.push_back(sample);
            for (uint32_t channel = 1; channel < channels; ++channel) {
                Require(std::abs(block[frame * channels + channel] - Channel(sample, channel)) <= 2, "The channels must stay together");
            }
        }
    }
    return first;
}

void TestSpeed(uint32_t speed, uint64_t device_frames, uint32_t channels, const Sound& sound) {
    Host host;
    host.speed = speed;
    Stream stream{host, channels};
    constexpr uint32_t buffers = 180;
    Queue(stream, sound, buffers, channels);

    const uint64_t callbacks = (buffers - 4) * kBlock * 100 / speed / device_frames;
    const std::vector<int16_t> played = Play(stream, callbacks, device_frames, channels);
    Require(!Clicks(played, sound), "The skipped parts must not click");
    const double note = Strength(played, sound.pitch);
    Require(note > 6000.0 * 0.9 && note < 6000.0 * 1.1, "The sound must keep its pitch and its volume");
    Require(speed == 100 || Strength(played, sound.pitch * speed / 100.0) < (sound.harmonics == 1 ? 300.0 : 6600.0), "The pitch must not rise with the speed");

    // The game gets its buffers back at its own speed.
    const uint64_t consumed = callbacks * device_frames * speed / 100;
    const uint64_t left = buffers - (consumed + kBlock - 1) / kBlock;
    Require(stream.GetQueueSize() == left, "The queue must empty at the speed of the game");
    host.time_ns += 1'000'000'000;
    Require(stream.GetExpectedPlayedSampleCount() == consumed + kBlock * 3, "The game must be told what was played");
}

void TestChanges() {
    const Sound sound{130.0, 6};
    Host host;
    Stream stream{host, 2};
    Queue(stream, sound, 500, 2);
    std::vector<int16_t> played;
    for (const uint32_t speed : {100u, 200u, 100u, 400u, 150u, 300u, 100u, 150u, 100u}) {
        for (const uint64_t callbacks : {uint64_t{3}, uint64_t{12}}) {
            host.speed = speed;
            const std::vector<int16_t> part = Play(stream, callbacks, 441, 2);
            played.insert(played.end(), part.begin(), part.end());
        }
    }
    Require(!Clicks(played, sound), "A new speed must not click");

    // Back at the normal speed, the sound is the one of the game again, frame by frame.
    const size_t tail = 2000;
    bool found = false;
    for (uint64_t start = 0; start < 500 * kBlock - tail && !found; ++start) {
        found = true;
        for (size_t i = 0; i < tail && found; ++i) found = played[played.size() - tail + i] == sound.At(start + i);
    }
    Require(found, "The normal speed must play the sound of the game unchanged");
}

void TestUnderrun() {
    Host host;
    host.speed = 300;
    Stream stream{host, 2};
    Queue(stream, {440.0, 1}, 1, 2);
    std::vector<int16_t> block(kBlock * 40 * 2, int16_t{0x7FFF});
    stream.ProcessAudioOutAndRender(block, kBlock * 40);
    Require(std::abs(block.back()) < 0x100, "An empty queue must fade to silence");
    host.time_ns += 1'000'000'000;
    Require(stream.GetExpectedPlayedSampleCount() == kBlock + kBlock * 3, "Silence must not count as played");
}

} // namespace

int main() {
    audioSettings.volume = 100;
    for (const uint32_t speed : {100u, 150u, 200u, 300u, 400u}) {
        // Devices ask for blocks of any size.
        for (const uint64_t device_frames : {uint64_t{128}, uint64_t{441}, uint64_t{480}, uint64_t{1024}}) {
            for (const uint32_t channels : {2u, 6u}) {
                TestSpeed(speed, device_frames, channels, {440.0, 1});
                TestSpeed(speed, device_frames, channels, {130.0, 6});
            }
        }
    }
    TestChanges();
    TestUnderrun();
    std::puts("audio speed: OK");
    return 0;
}
