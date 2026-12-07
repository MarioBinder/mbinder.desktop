#include "backend.h"
#include "preview.h"
#include "theme.h"
#include "translator.h"

#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <cstring>

int main(int argc, char *argv[]) {
    if (argc == 3 && std::strcmp(argv[1], "--preview-worker") == 0) {
        QCoreApplication app(argc, argv);
        Translator translator;
        app.installTranslator(&translator);
        return runPreviewWorker(app.arguments().at(2));
    }

    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("mbinder.desktop"));
    app.setApplicationVersion(QStringLiteral("0.2.0"));
    app.setDesktopFileName(QStringLiteral("mbinder.desktop"));
    app.setWindowIcon(QIcon(QStringLiteral(":/icon.png")));
    QQuickStyle::setStyle(QStringLiteral("Material"));

    Translator translator;
    app.installTranslator(&translator);
    Theme theme;
    Backend backend(theme);
    if (app.arguments().contains(QStringLiteral("--next-profile")))
        backend.requestNextProfile();
    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlApplicationEngine::retranslate);
    QObject::connect(&translator, &Translator::changed, &backend, &Backend::monitorsChanged);
    QObject::connect(&translator, &Translator::changed, &backend, &Backend::profileChanged);
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("backend"), &backend);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    if (engine.rootObjects().isEmpty())
        return 1;
    return app.exec();
}
