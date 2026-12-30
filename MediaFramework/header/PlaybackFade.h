#pragma once

#include <algorithm>

namespace PlaybackFade
{
    inline float TimeToBoundary(float duration, float position, double fps, bool reverse)
    {
        const float remaining = reverse
            ? position + (fps > 0.0 ? static_cast<float>(1.0 / fps) : 0.0f)
            : duration - position;
        return (std::max)(0.0f, remaining);
    }

    inline float Alpha(float remaining, float fadeSeconds)
    {
        if (fadeSeconds <= 0.0f) {
            return 1.0f;
        }
        const float progress = std::clamp(1.0f - remaining / fadeSeconds, 0.0f, 1.0f);
        return progress * progress * (3.0f - 2.0f * progress);
    }
}
