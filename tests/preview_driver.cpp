#include "preview.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

#include <cstdio>
#include <cstdlib>

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const auto arguments = app.arguments();
    if (arguments.value(1) == "--preview-worker")
        return runPreviewWorker(arguments.value(2));

    const auto scenario = arguments.value(1);
    const auto profileName = arguments.value(2, QStringLiteral("home"));
    const bool managed = scenario.startsWith("managed-");
    const auto state = qEnvironmentVariable("XDG_STATE_HOME");
    QFile base(state + (managed ? "/live.json" : "/base.json"));
    if (!base.open(QIODevice::ReadOnly))
        return 2;
    const auto baseline = QJsonDocument::fromJson(base.readAll()).array();
    auto change = baseline.first().toObject();
    change.insert("mode", "1920x1080@74.93");
    change.insert("refreshRate", 74.93);
    change.insert("x", -50);

    Preview preview;
    QObject::connect(&preview, &Preview::previewReady, &app, [&] {
        std::puts("ready");
        std::fflush(stdout);
        if (scenario == "disconnect" || scenario == "managed-disconnect")
            std::_Exit(0);
        if (scenario == "cancel" || scenario == "managed-cancel") {
            preview.cancel();
            return;
        }
        if (scenario == "timeout")
            return;
        if (scenario == "switch") {
            QFile profile(state + "/monitorprofile/aktiv");
            if (!profile.open(QIODevice::WriteOnly) || profile.write("work\n") != 5) {
                app.exit(3);
                return;
            }
        }
        if (scenario == "work-legacy-race") {
            QFile legacy(state + "/monitorprofile/mbinder.desktop-arbeit.tsv");
            const QByteArray added = "DP-9\t\t\t1920x1080@60.00\t6000\t0\n";
            if (!legacy.open(QIODevice::Append) || legacy.write(added) != added.size()) {
                app.exit(3);
                return;
            }
        }
        if (scenario == "work-canonical-race") {
            QFile layout(state + "/monitorprofile/mbinder.desktop-work.tsv");
            const QByteArray emptyLayout = "mbinder.desktop 1\n";
            if (!layout.open(QIODevice::WriteOnly) || layout.write(emptyLayout) != emptyLayout.size()) {
                app.exit(3);
                return;
            }
        }
        if (scenario == "managed-race") {
            QFile store(state + "/mbinder.desktop/profiles.tsv");
            if (!store.open(QIODevice::ReadWrite)) {
                app.exit(3);
                return;
            }
            const auto updated = store.readAll().replace("4465736b", "4e6577");
            if (!store.resize(0) || !store.seek(0) || store.write(updated) != updated.size()) {
                app.exit(3);
                return;
            }
        }
        preview.confirm();
    });
    QObject::connect(&preview, &Preview::finished, &app, [&](bool kept, const QString &detail) {
        std::printf("kept=%d message=%s\n", kept, qPrintable(detail));
        const bool expected = scenario == "keep" || scenario.endsWith("-keep") || scenario == "managed-delete";
        app.exit(kept == expected ? 0 : 4);
    });
    QTimer::singleShot(20000, &app, [&] { app.exit(5); });
    bool started;
    if (scenario == "managed-delete")
        started = preview.switchTo("desk", {}, baseline, true);
    else if (scenario == "managed-update-keep")
        started = preview.start("desk", baseline, QJsonArray{change});
    else if (managed)
        started = preview.switchTo({}, "desk", baseline);
    else
        started = preview.start(profileName, baseline, QJsonArray{change});
    return started ? app.exec() : 6;
}
