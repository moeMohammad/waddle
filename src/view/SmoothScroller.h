#pragma once

#include <QPointF>

#include <algorithm>
#include <cmath>

// A critically damped spring. Moving the target preserves the velocity, so
// each new notch accelerates the page smoothly even in the middle of a glide.
class SmoothScroller {
public:
    static constexpr double kTimeConstant = 0.027;   // 95% of the way in 128 ms
    static constexpr double kMaxFrame = 0.04;        // cap the effect of a stall
    static constexpr double kSnapDistance = 0.5;     // logical px

    bool active() const { return m_active; }
    QPointF target() const { return m_target; }

    void start(QPointF target)
    {
        m_target = target;
        m_active = true;
    }
    void stop()
    {
        m_active = false;
        m_velocity = {};
    }

    QPointF step(QPointF current, double seconds)
    {
        // Exact solution over one frame, independent of the refresh rate.
        const double dt = std::clamp(seconds, 0.0, kMaxFrame);
        const double decay = std::exp(-dt / kTimeConstant);
        auto advance = [&](double distance, double& velocity) {
            // Cancel motion away from a new target and prevent overshoot
            // when the target moves closer (e.g. at a document edge).
            const double limit = distance / kTimeConstant;
            velocity = std::clamp(velocity, std::min(0.0, limit), std::max(0.0, limit));
            const double slope = limit - velocity;
            velocity = (velocity + slope * dt / kTimeConstant) * decay;
            return (distance + slope * dt) * decay;
        };
        const QPointF remaining(advance(m_target.x() - current.x(), m_velocity.rx()),
                                advance(m_target.y() - current.y(), m_velocity.ry()));
        if (std::abs(remaining.x()) < kSnapDistance && std::abs(remaining.y()) < kSnapDistance) {
            stop();
            return m_target;
        }
        return m_target - remaining;
    }

private:
    QPointF m_target;
    QPointF m_velocity;
    bool m_active = false;
};
