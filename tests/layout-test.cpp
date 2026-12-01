#include "monitorlayout.h"

#include <QJsonArray>
#include <QtTest>

namespace {

QJsonObject display(const QString &name, int x, int y, int width, int height, double scale = 1, int transform = 0) {
    return {{"name", name}, {"x", x}, {"y", y}, {"width", width}, {"height", height},
            {"scale", scale}, {"transform", transform}, {"refreshRate", 59.951}};
}

class MonitorLayoutTests : public QObject {
    Q_OBJECT

private slots:
    void preservesDistinctFractionalRates() {
        auto output = display("external", 0, 0, 2560, 1440);
        output["availableModes"] = QJsonArray{"2560x1440@59.95Hz", "2560x1440@60.00Hz", "2560x1440@59.94Hz",
                                              "2560x1440@60.00Hz", "1920x1080@60.00Hz"};
        QStringList keys;
        for (const auto &mode : MonitorLayout::availableModes(output))
            keys.append(mode.key());
        QCOMPARE(keys, (QStringList{"2560x1440@60.00", "2560x1440@59.95", "2560x1440@59.94", "1920x1080@60.00"}));
    }

    void usesScaledRotatedGeometry() {
        const auto output = display("internal", -1000, 0, 2560, 1600, 1.6, 1);
        QCOMPARE(MonitorLayout::logicalSize(output), QSize(1000, 1600));
        QVERIFY(MonitorLayout::supportsScale(QSize(2560, 1600), 1.6));
        QVERIFY(!MonitorLayout::supportsScale(QSize(1920, 1081), 1.6));
    }

    void snapsAcrossTheOrigin() {
        const auto moving = display("internal", -2000, 5, 1920, 1080);
        const auto other = display("external", 0, 0, 1920, 1080);
        QCOMPARE(MonitorLayout::snappedPosition(moving, {moving, other}, {-1923, 5}, 12), QPoint(-1920, 0));
        QCOMPARE(MonitorLayout::snappedPosition(moving, {moving, other}, {-5000, 5}, 12), QPoint(-5000, 5));
    }

    void rejectsIntersectingOutputsButAllowsSharedEdges() {
        auto left = display("left", -1920, 0, 1920, 1080);
        const auto right = display("right", 0, 0, 2560, 1440);
        QVERIFY(!MonitorLayout::overlaps({left, right}));
        left["x"] = -1919;
        QVERIFY(MonitorLayout::overlaps({left, right}));
        left["mirrorOf"] = "right";
        QVERIFY(!MonitorLayout::overlaps({left, right}));
    }
};

}

QTEST_GUILESS_MAIN(MonitorLayoutTests)
#include "layout-test.moc"
