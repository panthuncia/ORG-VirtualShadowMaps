#pragma once

#include <algorithm>
#include <cmath>

#include "ORGVirtualShadowMaps/VsmMath.h"

// The direction a directional light's virtual shadow map is rendered from. Pages are cached across frames, so pages rendered at
// different times agree only if they were rendered from one direction: when it changes, every page is rendered again.
//
// A host with a light that turns slowly (a sun over a day) should not pay for that every frame. It keeps the shadows' direction
// still with HoldShadowDirection and builds the light's clipmap cameras from the result; its shading and ray traced shadows
// keep the light's true direction. A host that does not hold gets correct shadows, rendered again on every frame the light
// turns. Pure functions over state the caller owns; no locking.
namespace org::vsm {

// The largest step HoldShadowDirection takes, in degrees: beyond it the shadows would visibly disagree with the shading.
inline constexpr float kMaxLightStepDegrees = 10.0f;

// A light step as HoldShadowDirection uses it: 0 for a negative step or no number, at most kMaxLightStepDegrees.
inline float SanitizeLightStepDegrees(float degrees) {
    return degrees > 0.0f ? (std::min)(degrees, kMaxLightStepDegrees) : 0.0f; // NaN compares false
}

// The angle between two directions of any length, in radians; accurate for small angles, where a cosine is not. 0 when either
// has no direction.
inline double DirectionAngle(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b) {
    const double ax = a.x, ay = a.y, az = a.z, bx = b.x, by = b.y, bz = b.z;
    const double cx = ay * bz - az * by, cy = az * bx - ax * bz, cz = ax * by - ay * bx;
    return std::atan2(std::sqrt(cx * cx + cy * cy + cz * cz), ax * bx + ay * by + az * bz);
}

// One light's held shadow direction. A default one holds nothing: the next frame takes the true direction. Make it new for
// another light, and when the graph (so the page cache) is made again.
struct ShadowDirectionHold {
    DirectX::XMFLOAT3 direction{};
    bool valid = false;
};

// The direction to render the light's shadows from this frame: the one held, or the light's true direction once it has turned
// stepDegrees or more from it (at once, however far it jumped), which is then held. So the shadows never lag the light by the
// step or more, and the lag does not accumulate. A step of 0 (or less, or no number) follows the light exactly.
inline DirectX::XMFLOAT3 HoldShadowDirection(ShadowDirectionHold& hold, const DirectX::XMFLOAT3& trueDirection, float stepDegrees) {
    const double step = double(SanitizeLightStepDegrees(stepDegrees)) * (3.14159265358979323846 / 180.0);
    if (!hold.valid || step <= 0.0 || !(DirectionAngle(hold.direction, trueDirection) < step)) {
        hold.direction = trueDirection;
        hold.valid = true;
    }
    return hold.direction;
}

// Whether the pages in the cache still show the light, for the setup pass: it remembers the direction they were rendered from,
// not the last frame's, so a light that turns a little every frame is noticed.
class CachedPagesDirection {
public:
    // Float noise in a host's transforms, in radians: well below a texel at the far end of a clipmap level's depth range.
    static constexpr double kNoise = 1.0e-5;

    bool Changed(const DirectX::XMFLOAT3& direction) const { return m_valid && DirectionAngle(m_direction, direction) > kNoise; }

    // A frame was set up from `direction`; reset: it starts the cache over, so every page will be rendered from it.
    void FrameSetUp(const DirectX::XMFLOAT3& direction, bool reset) {
        if (m_valid && !reset) return;
        m_direction = direction;
        m_valid = true;
    }

private:
    DirectX::XMFLOAT3 m_direction{};
    bool m_valid = false;
};

} // namespace org::vsm
