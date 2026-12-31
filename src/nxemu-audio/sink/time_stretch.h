// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

#include "nxemu-audio/common/common.h"

namespace AudioCore::Sink
{

// Plays the sound of a game that runs faster without a higher pitch (WSOLA). The sound plays at its
// own rate; when enough of it waits, a part is skipped with a crossfade to the place, among the next
// ones, where the waves look the most like those playing. All the channels skip the same part.
class TimeStretch
{
public:
    // Fills output with num_frames frames, from speed percent of that many. pull(span, frames) gives
    // the next frames of the game.
    template <typename Pull>
    void Play(std::span<int16_t> output, uint64_t num_frames, uint32_t num_channels, uint32_t speed, Pull && pull)
    {
        if (num_channels != channels)
        {
            channels = num_channels;
            Clear();
            samples.reserve((CompactAfter + 4 * FadeFrames + 2 * SearchFrames + SkipAfter) * channels);
            waves.reserve(8 * FadeFrames * channels);
        }
        for (uint64_t done = 0; done < num_frames;)
        {
            const uint64_t frames = std::min<uint64_t>(num_frames - done, TargetSampleCount);
            // A crossfade in progress ends after its part is skipped
            const uint64_t waiting = Waiting() - (fade_left != 0 ? skip : 0);
            const uint64_t wanted = frames * speed + remainder;
            // Back at the normal speed, what waits plays first and no part is skipped any more.
            const uint64_t source = speed > 100 ? wanted / 100 : frames - std::min(frames, waiting);
            remainder = speed > 100 ? wanted % 100 : 0;
            if (source != 0)
            {
                const size_t end = samples.size();
                samples.resize(end + source * channels);
                pull(std::span{samples}.subspan(end), source);
            }
            for (uint64_t i = 0; i < frames; i++)
            {
                if (fade_left == 0 && speed > 100 && Waiting() >= FadeFrames + SkipAfter)
                {
                    StartSkip();
                }
                PlayFrame(&output[(done + i) * channels]);
            }
            done += frames;

            if (position >= CompactAfter || position * channels == samples.size())
            {
                samples.erase(samples.begin(), samples.begin() + position * channels);
                position = 0;
            }
        }
    }

    // Whether frames of a faster play still wait
    bool Active() const
    {
        return Waiting() != 0;
    }

    void Clear()
    {
        samples.clear();
        position = 0;
        fade_left = 0;
        remainder = 0;
    }

private:
    static constexpr uint64_t FadeFrames = 960; // 20 ms
    // The part skipped may end anywhere in 20 ms: enough for two waves of a deep voice
    static constexpr uint64_t SearchFrames = 960;
    static constexpr uint64_t SkipAfter = 1200;
    static constexpr uint64_t CompactAfter = 4800;
    // The search first looks at one frame out of this many
    static constexpr uint64_t CoarseStep = 4;

    uint64_t Waiting() const
    {
        return channels != 0 ? samples.size() / channels - position : 0;
    }

    void PlayFrame(int16_t * output)
    {
        const int16_t * from = &samples[position * channels];
        if (fade_left == 0)
        {
            std::copy_n(from, channels, output);
        }
        else
        {
            const int16_t * to = from + skip * channels;
            const float old_part = static_cast<float>(fade_left) / static_cast<float>(FadeFrames);
            for (uint32_t channel = 0; channel < channels; channel++)
            {
                output[channel] = static_cast<int16_t>(std::lround(from[channel] * old_part + to[channel] * (1.0f - old_part)));
            }
            if (--fade_left == 0)
            {
                position += skip;
            }
        }
        position++;
    }

    void StartSkip()
    {
        const uint64_t longest = Waiting() - FadeFrames;
        const uint64_t shortest = longest - SearchFrames;
        waves.resize(Waiting() * channels);
        for (uint64_t i = 0; i < waves.size(); i++)
        {
            waves[i] = static_cast<float>(samples[position * channels + i]) * (1.0f / 32768.0f);
        }

        skip = Search(shortest, longest, CoarseStep);
        skip = Search(std::max(shortest, skip - std::min(skip, CoarseStep)), std::min(longest, skip + CoarseStep), 1);
        fade_left = FadeFrames;
    }

    // The skip after which the sound looks the most like the one that would have played. Each channel
    // counts by itself: a sum of them is silent when they are opposite.
    uint64_t Search(uint64_t first, uint64_t last, uint64_t step) const
    {
        uint64_t best = last;
        float best_score = -2.0f;
        for (uint64_t candidate = first; candidate <= last; candidate += step)
        {
            float product = 0.0f;
            float energy = 1e-6f;
            for (uint64_t i = 0; i < FadeFrames; i += step)
            {
                const float * current = &waves[i * channels];
                const float * other = &waves[(candidate + i) * channels];
                for (uint32_t channel = 0; channel < channels; channel++)
                {
                    product += current[channel] * other[channel];
                    energy += other[channel] * other[channel];
                }
            }
            const float score = product / std::sqrt(energy);
            if (score > best_score || (score == best_score && candidate > best))
            {
                best_score = score;
                best = candidate;
            }
        }
        return best;
    }

    std::vector<int16_t> samples; // from the game, played from position on
    std::vector<float> waves;     // the same, for the search
    uint32_t channels{};
    uint64_t position{};
    uint64_t fade_left{};
    uint64_t skip{};
    uint64_t remainder{}; // hundredths of a frame
};

} // namespace AudioCore::Sink
