#pragma once

#include <QPointF>

#include <algorithm>
#include <cmath>

// Browser-style cubic Bezier easing. The x coordinates describe time and
// the y coordinates describe distance. Carry the slope across wheel inputs
// so the view doesn't brake and restart at every notch.
class SmoothScroller {
public:
    enum class Input { Wheel, Key };

    bool active() const { return m_elapsed < m_duration; }
    QPointF target() const { return m_target; }

    void start(QPointF from, QPointF to, Input input = Input::Wheel)
    {
        if (active() && to == m_target) return;
        m_start = from;
        m_target = to;
        m_elapsed = 0;
        const QPointF delta = to - from;
        const double distance = std::max(std::abs(delta.x()), std::abs(delta.y()));
        // Small wheel steps ease in gently. Shorten longer glides to keep
        // up with a fast roll without multiplying the distance travelled.
        m_duration = input == Input::Key ? 0.125
            : std::lerp(0.200, 0.150, std::clamp((distance - 120) / 600, 0.0, 1.0));

        // The first control point sets the starting velocity. Keep it
        // between the endpoints to stop reversals and prevent overshoot.
        auto control = [&](double span, double velocity) {
            return std::clamp(velocity * m_duration * kX, std::min(0.0, span), std::max(0.0, span));
        };
        m_control = QPointF(control(delta.x(), m_velocity.x()), control(delta.y(), m_velocity.y()));
    }

    void stop()
    {
        m_duration = m_elapsed = 0;
        m_velocity = {};
    }

    QPointF step(double seconds)
    {
        m_elapsed += std::clamp(seconds, 0.0, 0.040);
        if (!active()) {
            stop();
            return m_target;
        }

        // Invert the time coordinate of cubic-bezier(.42, 0, .58, 1).
        // Its derivative stays well above zero over the whole interval.
        const double time = m_elapsed / m_duration;
        auto slope = [](double t) { return 3 * kX + 6 * (1 - 3 * kX) * t * (1 - t); };
        double t = time;
        for (int i = 0; i < 4; ++i) {
            const double x = t + (3 * kX - 1) * t * (1 - t) * (1 - 2 * t);
            t -= (x - time) / slope(t);
        }
        const double u = 1 - t;
        const QPointF delta = m_target - m_start;
        m_velocity = (3 * u * (1 - 3 * t) * m_control + 6 * t * u * delta) / (slope(t) * m_duration);
        return m_start + 3 * t * u * u * m_control + t * t * (3 - 2 * t) * delta;
    }

private:
    static constexpr double kX = 0.42;
    QPointF m_start, m_target, m_control, m_velocity;
    double m_duration = 0;
    double m_elapsed = 0;
};
