#pragma once

#include <QPointF>
#include <QVector>

// The line that a pen stroke becomes: a curve through the input points, without the
// jitter of the hand and of whole-pixel mouse positions. It starts and ends at the first
// and last point, and a new point only changes the last bit of it, so a stroke can be
// shown this way while it is drawn. `pixel` is the size of a screen pixel in the
// points' unit: what counts as jitter depends on the zoom the user draws at.
QVector<QPointF> smoothStroke(const QVector<QPointF>& input, double pixel);

// Drops points that are within `tolerance` of the line without them.
QVector<QPointF> simplifiedStroke(const QVector<QPointF>& points, double tolerance);
