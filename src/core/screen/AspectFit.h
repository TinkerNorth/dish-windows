// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure aspect-fit letterbox rectangle calculation for centering a video frame
// inside a viewport onto DishTokens::pictureGround (#000000).

#pragma once

namespace dish::screen {

struct RectF {
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
};

inline constexpr RectF computeAspectFit(double boundsWidth, double boundsHeight, int videoWidth,
                                        int videoHeight) noexcept {
    if (boundsWidth <= 0.0 || boundsHeight <= 0.0 || videoWidth <= 0 || videoHeight <= 0) {
        return {};
    }
    const double boundsAspect = boundsWidth / boundsHeight;
    const double videoAspect = static_cast<double>(videoWidth) / static_cast<double>(videoHeight);
    double fitW = boundsWidth;
    double fitH = boundsHeight;
    if (videoAspect > boundsAspect) {
        fitH = boundsWidth / videoAspect;
    } else {
        fitW = boundsHeight * videoAspect;
    }
    return RectF{(boundsWidth - fitW) * 0.5, (boundsHeight - fitH) * 0.5, fitW, fitH};
}

} // namespace dish::screen
