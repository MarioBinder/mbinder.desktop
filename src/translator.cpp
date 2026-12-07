#include "translator.h"

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QLocale>

Translator::Translator(QObject *parent)
    : QTranslator(parent), m_directory(QDir::homePath() + "/.config/omarchy") {
    if (QDir(m_directory).exists())
        m_files.addPath(m_directory);
    connect(&m_files, &QFileSystemWatcher::directoryChanged, this, &Translator::reload);
    connect(&m_files, &QFileSystemWatcher::fileChanged, this, &Translator::reload);
    reload();
}

void Translator::reload() {
    const QString path = m_directory + "/language";
    QFile config(path);
    QString language = QLocale::system().name();
    if (config.open(QIODevice::ReadOnly)) {
        const auto preferred = QString::fromUtf8(config.readLine()).trimmed();
        if (!preferred.isEmpty())
            language = preferred;
        if (!m_files.files().contains(path))
            m_files.addPath(path);
    }
    if (language == m_language)
        return;
    m_language = language;
    const QLocale locale(language);
    QLocale::setDefault(locale);
    if (qobject_cast<QGuiApplication *>(QCoreApplication::instance()))
        QGuiApplication::setLayoutDirection(locale.textDirection());
    QFile catalog(locale.language() == QLocale::German ? ":/i18n/de.json" : ":/i18n/en.json");
    if (catalog.open(QIODevice::ReadOnly))
        m_catalog = QJsonDocument::fromJson(catalog.readAll()).object();
    emit changed();
}

QString Translator::translate(const char *context, const char *source, const char *, int) const {
    if (qstrcmp(context, "Preview") != 0 && qstrcmp(context, "Backend") != 0
        && qstrcmp(context, "Main") != 0 && qstrcmp(context, "Profiles") != 0 && qstrcmp(context, "Identify") != 0)
        return {};
    return m_catalog.value(QString::fromUtf8(source)).toString();
}
