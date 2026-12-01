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
    const auto state = qEnvironmentVariable("XDG_STATE_HOME");
    QFile base(state + "/base.json");
    if (!base.open(QIODevice::ReadOnly))
        return 2;
    const auto baseline = QJsonDocument::fromJson(base.readAll()).array();
    auto change = baseline.first().toObject();
    change.insert("mode", "1920x1080@74.93");
    change.insert("x", -50);

    Preview preview;
    QObject::connect(&preview, &Preview::previewReady, &app, [&] {
        std::puts("ready");
        std::fflush(stdout);
        if (scenario == "disconnect")
            std::_Exit(0);
        if (scenario == "cancel") {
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
        preview.confirm();
    });
    QObject::connect(&preview, &Preview::finished, &app, [&](bool kept, const QString &detail) {
        std::printf("kept=%d message=%s\n", kept, qPrintable(detail));
        app.exit(kept == (scenario == "keep" || scenario.endsWith("-keep")) ? 0 : 4);
    });
    QTimer::singleShot(20000, &app, [&] { app.exit(5); });
    return preview.start(profileName, baseline, QJsonArray{change}) ? app.exec() : 6;
}
