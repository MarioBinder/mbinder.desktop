#include "monitorlayout.h"

#include <QRect>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <limits>

namespace MonitorLayout {

QString Mode::resolution() const {
    return QStringLiteral("%1x%2").arg(pixels.width()).arg(pixels.height());
}

QString Mode::key() const {
    return resolution() + QLatin1Char('@') + QString::number(centihertz / 100.0, 'f', 2);
}

Mode currentMode(const QJsonObject &output) {
    return {{output.value("width").toInt(), output.value("height").toInt()},
            qRound(output.value("refreshRate").toDouble() * 100)};
}

QVector<Mode> availableModes(const QJsonObject &output) {
    QVector<Mode> result;
    QSet<QString> keys;
    const auto add = [&](const Mode &mode) {
        if (mode.pixels.isEmpty() || mode.centihertz <= 0 || keys.contains(mode.key()))
            return;
        keys.insert(mode.key());
        result.append(mode);
    };
    static const QRegularExpression pattern(QStringLiteral(R"(^(\d+)x(\d+)@(\d+(?:\.\d+)?)Hz$)"));
    const auto modes = output.value("availableModes").toVariant().toList();
    for (const auto &value : modes) {
        const auto match = pattern.match(value.toString());
        if (match.hasMatch()) {
            add({{match.captured(1).toInt(), match.captured(2).toInt()},
                 qRound(match.captured(3).toDouble() * 100)});
        }
    }
    add(currentMode(output));
    std::ranges::sort(result, [](const Mode &left, const Mode &right) {
        return std::tuple(left.pixels.width(), left.pixels.height(), left.centihertz)
             > std::tuple(right.pixels.width(), right.pixels.height(), right.centihertz);
    });
    return result;
}

bool supportsScale(const QSize &pixels, double scale) {
    if (pixels.isEmpty() || !std::isfinite(scale) || scale <= 0)
        return false;
    const auto integral = [scale](int value) {
        const double logical = value / scale;
        return qAbs(logical - qRound(logical)) < 0.001;
    };
    return integral(pixels.width()) && integral(pixels.height());
}

QSize logicalSize(const QJsonObject &output) {
    const auto mode = currentMode(output);
    const double scale = output.value("scale").toDouble(1);
    if (mode.pixels.isEmpty() || scale <= 0)
        return {};
    QSize size(qRound(mode.pixels.width() / scale), qRound(mode.pixels.height() / scale));
    if (output.value("transform").toInt() % 2 != 0)
        size.transpose();
    return size;
}

bool isMirrored(const QJsonObject &output) {
    const auto mirrorOf = output.value("mirrorOf").toString();
    return !mirrorOf.isEmpty() && mirrorOf != QStringLiteral("none");
}

static bool hasLayout(const QJsonObject &output) {
    return !output.value("disabled").toBool() && !isMirrored(output) && !logicalSize(output).isEmpty();
}

static QRect geometry(const QJsonObject &output) {
    return {{output.value("x").toInt(), output.value("y").toInt()}, logicalSize(output)};
}

bool overlaps(const QVector<QJsonObject> &outputs) {
    QVector<QRect> occupied;
    for (const auto &output : outputs) {
        if (!hasLayout(output))
            continue;
        const auto rectangle = geometry(output);
        if (std::ranges::any_of(occupied, [&](const QRect &other) { return rectangle.intersects(other); }))
            return true;
        occupied.append(rectangle);
    }
    return false;
}

QPoint snappedPosition(const QJsonObject &moving, const QVector<QJsonObject> &outputs,
                       const QPoint &requested, int distance) {
    const auto size = logicalSize(moving);
    if (distance <= 0 || size.isEmpty())
        return requested;
    struct Snap {
        int offset = 0;
        int score = std::numeric_limits<int>::max();

        void consider(int delta, int priority, int limit) {
            if (qAbs(delta) > limit)
                return;
            const int candidate = qAbs(delta) * 2 + priority;
            if (candidate < score) {
                offset = delta;
                score = candidate;
            }
        }
    } x, y;
    const int left = requested.x(), right = left + size.width();
    const int top = requested.y(), bottom = top + size.height();
    for (const auto &output : outputs) {
        if (output.value("name") == moving.value("name") || !hasLayout(output))
            continue;
        const QRect other = geometry(output);
        const int otherRight = other.x() + other.width();
        const int otherBottom = other.y() + other.height();
        if (top <= otherBottom + distance && bottom >= other.y() - distance) {
            x.consider(otherRight - left, 0, distance);
            x.consider(other.x() - right, 0, distance);
            x.consider(other.x() - left, 1, distance);
            x.consider(otherRight - right, 1, distance);
        }
        if (left <= otherRight + distance && right >= other.x() - distance) {
            y.consider(otherBottom - top, 0, distance);
            y.consider(other.y() - bottom, 0, distance);
            y.consider(other.y() - top, 1, distance);
            y.consider(otherBottom - bottom, 1, distance);
        }
    }
    return requested + QPoint(x.offset, y.offset);
}

}
