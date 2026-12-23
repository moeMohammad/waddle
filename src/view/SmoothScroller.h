#pragma once

#include <QPointF>

#include <algorithm>

// A cubic Hermite curve joins the current position and velocity to the
// destination at rest. A new notch extends the curve without a speed jump.
class SmoothScroller {
public:
    static constexpr double kDuration = 0.125;       // seconds for an isolated step
    static constexpr double kRollDuration = 0.145;   // overlap successive wheel notches
    static constexpr double kMaxFrame = 0.04;        // cap the effect of a stall

    bool active() const { return m_remaining > 0; }
    QPointF target() const { return m_target; }

    void start(QPointF target, bool rolling = false)
    {
        if (active() && target == m_target) return;
        m_target = target;
        m_remaining = rolling ? kRollDuration : kDuration;
    }

    void stop()
    {
        m_remaining = 0;
        m_velocity = {};
    }

    QPointF step(QPointF current, double seconds)
    {
        const double dt = std::clamp(seconds, 0.0, kMaxFrame);
        if (dt >= m_remaining) {
            stop();
            return m_target;
        }

        // The remaining part of a cubic is itself a cubic with the same
        // endpoint. Evaluate its position and derivative at this frame.
        const double t = dt / m_remaining;
        const double u = 1 - t;
        auto advance = [&](double distance, double& velocity) {
            const double mean = distance / m_remaining;
            // Give a fresh start or reversal a little speed right away.
            // Limiting the tangent to 3x the mean prevents overshoot.
            if (velocity * distance <= 0) velocity = 0.65 * mean;
            const double limit = 3 * mean;
            const double initial = std::clamp(velocity, std::min(0.0, limit), std::max(0.0, limit));
            velocity = u * ((1 - 3 * t) * initial + 6 * t * mean);
            return dt * (u * u * initial + t * (3 - 2 * t) * mean);
        };
        const QPointF delta(advance(m_target.x() - current.x(), m_velocity.rx()),
                            advance(m_target.y() - current.y(), m_velocity.ry()));
        m_remaining -= dt;
        return current + delta;
    }

private:
    QPointF m_target;
    QPointF m_velocity;
    double m_remaining = 0;
};
