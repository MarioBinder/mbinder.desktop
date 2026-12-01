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
            if (!profile.open(QIODevice::WriteOnly) || profile.write("arbeit\n") != 7) {
                app.exit(3);
                return;
            }
        }
        preview.confirm();
    });
    QObject::connect(&preview, &Preview::finished, &app, [&](bool kept, const QString &detail) {
        std::printf("kept=%d message=%s\n", kept, qPrintable(detail));
        app.exit(kept == (scenario == "keep") ? 0 : 4);
    });
    QTimer::singleShot(20000, &app, [&] { app.exit(5); });
    return preview.start("home", baseline, QJsonArray{change}) ? app.exec() : 6;
}
