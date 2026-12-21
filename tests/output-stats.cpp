#include "../src/output-stats.h"
#include <cassert>
#include <cmath>

int main()
{
    using namespace std::chrono_literals;
    const auto t = StatsClock::time_point{};
    OutputStatsTracker stats;
    auto first = stats.Update(t, 5000, 100, 5, 0.0);
    assert(first.bitrate_bps == 0 && first.total_loss_percent == 5);

    auto warm = stats.Update(t + 2s, 1505000, 220, 11, 0.51);
    assert(warm.bitrate_bps == 6000000 && warm.fps == 60);
    assert(warm.recent_loss_percent == 5 && warm.congestion_percent == 51);

    // A jittery UI timer: interpolate the left boundary halfway through the first sample.
    auto jitter = stats.Update(t + 11s, 15005000, 760, 14, 1.5);
    assert(jitter.bitrate_bps == 11400000 && jitter.fps == 60);
    assert(std::abs(jitter.recent_loss_percent - 1.0) < 1e-8);
    assert(jitter.congestion_percent == 100);

    auto clear = stats.Update(t + 21s, 30005000, 1360, 14, -0.1);
    assert(clear.bitrate_bps == 12000000 && clear.congestion_percent == 0);
    assert(clear.recent_loss_percent == 0 && clear.total_loss_percent > 0);
    auto reset = stats.Update(t + 22s, 1000, 0, 0, 0);
    assert(reset.counters_reset && reset.bitrate_bps == 0 && reset.fps == 0);
    auto resumed = stats.Update(t + 23s, 626000, 60, 0, 0);
    assert(resumed.bitrate_bps == 5000000 && resumed.fps == 60);
    OutputStatsTracker other;
    assert(other.Update(t, 0, 0, 0, 0).recent_loss_percent == 0);
    assert(other.Update(t + 1s, 0, 0, 0, 0).bitrate_bps == 0);
}
