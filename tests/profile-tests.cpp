#include "profiles.h"

#include <QScopeGuard>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

namespace {

QJsonObject display(const QString &connector, const QString &serial, bool disabled = false) {
    return {{"name", connector}, {"model", "Display"}, {"description", "Example Display " + serial},
            {"serial", serial}, {"disabled", disabled}, {"width", 1920}, {"height", 1080},
            {"refreshRate", 59.95}, {"x", -1920}, {"y", 0}, {"scale", 1}, {"transform", 0},
            {"availableModes", QJsonArray{"1920x1080@59.95Hz", "1920x1080@60.00Hz"}}};
}

class ProfileTests : public QObject {
    Q_OBJECT

private slots:
    void roundTripKeepsIdsAndMonitorModes() {
        Profiles::State input;
        input.active = "config-desk";
        input.standard = {display("eDP-1", "Built-in")};
        input.profiles = {{"config-desk", "Büro", {display("DP-1", "LEFT"), display("DP-1", "RIGHT", true)}},
                          {"config-test", "Flexible Anordnung", {}}};
        Profiles::State result;
        QVERIFY(Profiles::decode(Profiles::encode(input), result));
        QCOMPARE(result.active, input.active);
        QCOMPARE(result.standard, input.standard);
        QCOMPARE(result.profiles[0].outputs, input.profiles[0].outputs);
        QCOMPARE(result.profiles[0].name, QString("Büro"));
        Profiles::find(result, "config-desk")->name = "Neuer Name";
        QCOMPARE(result.active, input.active);
    }

    void writesOneValidRevisionUnderLock() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto previous = qgetenv("XDG_STATE_HOME");
        qputenv("XDG_STATE_HOME", directory.path().toUtf8());
        const auto reset = qScopeGuard([&] {
            if (previous.isNull())
                qunsetenv("XDG_STATE_HOME");
            else
                qputenv("XDG_STATE_HOME", previous);
        });
        Profiles::State state;
        QVERIFY(Profiles::load(state));
        QVERIFY(state.profiles.isEmpty());
        Profiles::Lock first, second;
        QVERIFY(first.acquire());
        QVERIFY(!second.acquire(0));
        state.profiles = {{"home", "Home", {display("eDP-1", "Built-in")}}};
        QVERIFY(Profiles::save(state));
        state.profiles.append(Profiles::Profile{"duplicate", "home", {}});
        QString reason;
        QVERIFY(!Profiles::save(state, &reason));
        QVERIFY(!reason.isEmpty());
        QVERIFY(Profiles::load(state));
        QCOMPARE(state.profiles.size(), 1);
        QCOMPARE(state.profiles[0].name, QString("Home"));
    }

    void rejectsDanglingOrMalformedRecords() {
        Profiles::State state;
        QVERIFY(!Profiles::decode("mbinder.desktop profiles 1\nactive\tunknown\n", state));
        QVERIFY(!Profiles::decode("mbinder.desktop profiles 1\nactive\t\nprofile\t../path\t4e616d65\n", state));
        QVERIFY(!Profiles::decode("mbinder.desktop profiles 1\nactive\t\nprofile\tname\t00\n", state));
    }
};

}

QTEST_GUILESS_MAIN(ProfileTests)
#include "profile-tests.moc"
