#pragma once

#include <QPointF>

#include <algorithm>
#include <cmath>

// Glides the scroll position towards a target, so a wheel notch or arrow key
// moves the page instead of jumping it. Each frame closes a fixed share of the
// remaining distance per unit of time, so the speed is the same at any refresh
// rate, and new notches just move the target. The same easing as the Windows
// app's SmoothScroller, a little quicker.
class SmoothScroller {
public:
    static constexpr double kTimeConstant = 0.055;   // seconds
    static constexpr double kMaxFrame = 0.05;        // a long stall shouldn't look like a jump
    static constexpr double kSnapDistance = 0.5;     // logical px

    bool active() const { return m_active; }
    QPointF target() const { return m_target; }

    void start(QPointF target)
    {
        m_target = target;
        m_active = true;
    }
    void stop() { m_active = false; }

    // The next position. Stops itself on arrival.
    QPointF step(QPointF current, double seconds)
    {
        const double share = 1 - std::exp(-std::clamp(seconds, 0.0, kMaxFrame) / kTimeConstant);
        const QPointF next = current + (m_target - current) * share;
        if (std::abs(m_target.x() - next.x()) < kSnapDistance && std::abs(m_target.y() - next.y()) < kSnapDistance) {
            m_active = false;
            return m_target;
        }
        return next;
    }

private:
    QPointF m_target;
    bool m_active = false;
};
