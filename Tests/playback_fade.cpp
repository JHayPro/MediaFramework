#include "..\MediaFramework\header\PlaybackFade.h"

#include <cassert>
#include <cmath>

int main()
{
    const auto near = [](float actual, float expected) {
        assert(std::abs(actual - expected) < 0.0001f);
    };

    near(PlaybackFade::Alpha(PlaybackFade::TimeToBoundary(4.0f, 2.9f, 10.0, false), 1.0f), 0.0f);
    near(PlaybackFade::Alpha(PlaybackFade::TimeToBoundary(4.0f, 3.0f, 10.0, false), 1.0f), 0.0f);
    near(PlaybackFade::Alpha(PlaybackFade::TimeToBoundary(4.0f, 3.5f, 10.0, false), 1.0f), 0.5f);
    near(PlaybackFade::Alpha(PlaybackFade::TimeToBoundary(4.0f, 4.0f, 10.0, false), 1.0f), 1.0f);

    near(PlaybackFade::Alpha(PlaybackFade::TimeToBoundary(4.0f, 0.9f, 10.0, true), 1.0f), 0.0f);
    near(PlaybackFade::Alpha(PlaybackFade::TimeToBoundary(4.0f, 0.4f, 10.0, true), 1.0f), 0.5f);
    near(PlaybackFade::TimeToBoundary(4.0f, 0.0f, 10.0, true), 0.1f);
    near(PlaybackFade::Alpha(0.0f, 0.0f), 1.0f);
}
