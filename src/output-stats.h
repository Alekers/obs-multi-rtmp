#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <deque>

using StatsClock = std::chrono::steady_clock;

struct OutputSample
{
    StatsClock::time_point time;
    uint64_t bytes = 0;
    uint64_t frames = 0;
    uint64_t dropped = 0;
};

struct OutputStatsSnapshot
{
    double bitrate_bps = 0;
    double fps = 0;
    double recent_loss_percent = 0;
    double total_loss_percent = 0;
    double congestion_percent = 0;
    uint64_t total_frames = 0;
    uint64_t dropped_frames = 0;
    bool counters_reset = false;
};

class OutputStatsTracker
{
public:
    void Reset(StatsClock::time_point now, uint64_t bytes = 0, uint64_t frames = 0, uint64_t dropped = 0)
    {
        samples_.clear();
        samples_.push_back({now, bytes, frames, dropped});
        last_time_ = now;
        last_frames_ = frames;
        initialized_ = true;
    }

    OutputStatsSnapshot Update(StatsClock::time_point now, uint64_t bytes, uint64_t frames, uint64_t dropped,
        double congestion)
    {
        OutputStatsSnapshot result;
        result.total_frames = frames;
        result.dropped_frames = dropped;
        result.total_loss_percent = frames ? static_cast<double>(dropped) / static_cast<double>(frames) * 100.0 : 0.0;
        result.congestion_percent = (std::max)(0.0, (std::min)(100.0, congestion * 100.0));

        if (!initialized_) {
            Reset(now, bytes, frames, dropped);
            return result;
        }

        const auto& previous = samples_.back();
        if (bytes < previous.bytes || frames < previous.frames || dropped < previous.dropped) {
            Reset(now, bytes, frames, dropped);
            result.counters_reset = true;
            return result;
        }

        const auto update_interval =
            std::chrono::duration_cast<std::chrono::duration<double>>(now - last_time_).count();
        if (update_interval > 0)
            result.fps = static_cast<double>(frames - last_frames_) / update_interval;

        samples_.push_back({now, bytes, frames, dropped});

        const auto window_start = now - std::chrono::seconds(10);
        while (samples_.size() > 1 && samples_[1].time <= window_start)
            samples_.pop_front();

        auto oldest_time = samples_.front().time;
        auto oldest_bytes = static_cast<double>(samples_.front().bytes);
        auto oldest_frames = static_cast<double>(samples_.front().frames);
        auto oldest_dropped = static_cast<double>(samples_.front().dropped);

        if (samples_.size() > 1 && oldest_time < window_start) {
            const auto& next = samples_[1];
            const auto sample_span =
                std::chrono::duration_cast<std::chrono::duration<double>>(next.time - oldest_time).count();

            if (sample_span > 0) {
                const auto interpolation_span =
                    std::chrono::duration_cast<std::chrono::duration<double>>(window_start - oldest_time).count();
                const auto ratio = interpolation_span / sample_span;
                oldest_bytes += (static_cast<double>(next.bytes) - oldest_bytes) * ratio;
                oldest_frames += (static_cast<double>(next.frames) - oldest_frames) * ratio;
                oldest_dropped += (static_cast<double>(next.dropped) - oldest_dropped) * ratio;
                oldest_time = window_start;
            }
        }

        const auto window_interval =
            std::chrono::duration_cast<std::chrono::duration<double>>(now - oldest_time).count();
        if (window_interval > 0 && static_cast<double>(bytes) >= oldest_bytes)
            result.bitrate_bps = (static_cast<double>(bytes) - oldest_bytes) * 8.0 / window_interval;

        const auto window_frames = static_cast<double>(frames) - oldest_frames;
        const auto window_dropped = static_cast<double>(dropped) - oldest_dropped;
        if (window_frames > 0 && window_dropped >= 0)
            result.recent_loss_percent = window_dropped / window_frames * 100.0;

        last_time_ = now;
        last_frames_ = frames;
        return result;
    }

private:
    std::deque<OutputSample> samples_;
    StatsClock::time_point last_time_;
    uint64_t last_frames_ = 0;
    bool initialized_ = false;
};
