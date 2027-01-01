#include "StrokeSmoother.h"

#include <QLineF>

#include <algorithm>
#include <cmath>
#include <utility>

namespace {
constexpr double kSigma = 3.0;     // of the blur along the line, in screen pixels
constexpr double kMaxStep = 1.0;   // points between samples, so the curve holds up when zoomed in

double distance(QPointF a, QPointF b) { return std::hypot(b.x() - a.x(), b.y() - a.y()); }

// Centripetal Catmull-Rom from b to c: no loops or overshoot where the input points are unevenly spaced.
QPointF onSpline(QPointF a, QPointF b, QPointF c, QPointF d, double f)
{
    const double t1 = std::sqrt(distance(a, b)), t2 = t1 + std::sqrt(distance(b, c)), t3 = t2 + std::sqrt(distance(c, d));
    const double t = t1 + (t2 - t1) * f;
    const auto mix = [t](QPointF p, QPointF q, double from, double to) {
        return to - from < 1e-9 ? p : p + (q - p) * ((t - from) / (to - from));
    };
    const QPointF ab = mix(a, b, 0, t1), bc = mix(b, c, t1, t2), cd = mix(c, d, t2, t3);
    return mix(mix(ab, bc, 0, t2), mix(bc, cd, t1, t3), t1, t2);
}

// Gaussian, over evenly spaced points.
QVector<QPointF> blurred(const QVector<QPointF>& points, double sigma)
{
    const int reach = int(std::ceil(3 * sigma));
    QVector<double> weights(reach + 1);
    for (int k = 0; k <= reach; ++k) weights[k] = std::exp(-k * k / (2 * sigma * sigma));
    const qsizetype last = points.size() - 1;
    // Mirrored through the ends, which keeps them where they are.
    const auto sample = [&points, last](qsizetype i) {
        if (i < 0) return points[0] * 2 - points[std::min(-i, last)];
        if (i > last) return points[last] * 2 - points[std::max<qsizetype>(2 * last - i, 0)];
        return points[i];
    };
    QVector<QPointF> out(points.size());
    for (qsizetype i = 0; i <= last; ++i) {
        QPointF sum = points[i] * weights[0];
        double total = weights[0];
        for (int k = 1; k <= reach; ++k) {
            sum += (sample(i - k) + sample(i + k)) * weights[k];
            total += 2 * weights[k];
        }
        out[i] = sum / total;
    }
    return out;
}
}

QVector<QPointF> smoothStroke(const QVector<QPointF>& input, double pixel)
{
    QVector<QPointF> in;
    for (QPointF p : input)
        if (in.isEmpty() || distance(in.last(), p) > 1e-6) in.append(p);
    if (in.size() < 3) return in;

    // Even spacing first, or the blur would depend on how fast the pen moved.
    const double step = std::min(pixel, kMaxStep);
    QVector<QPointF> even{in.first()};
    double left = step;   // until the next sample
    for (qsizetype i = 0; i + 1 < in.size(); ++i) {
        const QPointF a = i ? in[i - 1] : in[0] * 2 - in[1], b = in[i], c = in[i + 1];
        const QPointF d = i + 2 < in.size() ? in[i + 2] : c * 2 - b;
        const int pieces = std::max(1, int(std::ceil(distance(b, c) / step * 2)));
        QPointF from = b;
        for (int k = 1; k <= pieces; ++k) {
            const QPointF to = k == pieces ? c : onSpline(a, b, c, d, double(k) / pieces);
            const double length = distance(from, to);
            double at = left;
            for (; at <= length; at += step) even.append(from + (to - from) * (at / length));
            left = at - length;
            from = to;
        }
    }
    if (distance(even.last(), in.last()) > step / 2) even.append(in.last());
    else even.last() = in.last();

    // A plain blur shrinks small letters. What a second one takes away is about what the first
    // one took too much, so that goes back in.
    const double sigma = kSigma * pixel / step;
    QVector<QPointF> out = blurred(even, sigma);
    const QVector<QPointF> twice = blurred(out, sigma);
    for (qsizetype i = 0; i < out.size(); ++i) out[i] = out[i] * 2 - twice[i];
    return out;
}

// Douglas-Peucker.
QVector<QPointF> simplifiedStroke(const QVector<QPointF>& points, double tolerance)
{
    if (points.size() < 3) return points;
    QVector<bool> keep(points.size(), false);
    keep.first() = keep.last() = true;
    QVector<std::pair<qsizetype, qsizetype>> todo{{0, points.size() - 1}};
    while (!todo.isEmpty()) {
        const auto [from, to] = todo.takeLast();
        const QPointF a = points[from], ab = points[to] - a;
        const double length2 = QPointF::dotProduct(ab, ab);
        double farthest = 0;
        qsizetype at = -1;
        for (qsizetype i = from + 1; i < to; ++i) {
            const double f = length2 > 0 ? std::clamp(QPointF::dotProduct(points[i] - a, ab) / length2, 0.0, 1.0) : 0;
            const double d = distance(points[i], a + ab * f);
            if (d > farthest) {
                farthest = d;
                at = i;
            }
        }
        if (at < 0 || farthest <= tolerance) continue;
        keep[at] = true;
        todo.append({from, at});
        todo.append({at, to});
    }
    QVector<QPointF> out;
    for (qsizetype i = 0; i < points.size(); ++i)
        if (keep[i]) out.append(points[i]);
    return out;
}
