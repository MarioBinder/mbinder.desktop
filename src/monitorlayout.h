#pragma once

#include <QJsonObject>
#include <QPoint>
#include <QSize>
#include <QString>
#include <QVector>

namespace MonitorLayout {

struct Mode {
    QSize pixels;
    int centihertz = 0;

    QString resolution() const;
    QString key() const;
};

Mode currentMode(const QJsonObject &output);
QVector<Mode> availableModes(const QJsonObject &output);
bool supportsScale(const QSize &pixels, double scale);
QSize logicalSize(const QJsonObject &output);
bool overlaps(const QVector<QJsonObject> &outputs);
QPoint snappedPosition(const QJsonObject &moving, const QVector<QJsonObject> &outputs,
                       const QPoint &requested, int distance);
bool isMirrored(const QJsonObject &output);

}
