#pragma once

#include <QFileSystemWatcher>
#include <QJsonObject>
#include <QTranslator>

class Translator : public QTranslator {
    Q_OBJECT

public:
    explicit Translator(QObject *parent = nullptr);
    bool isEmpty() const override { return false; }
    QString translate(const char *context, const char *source, const char *disambiguation = nullptr,
                      int n = -1) const override;

signals:
    void changed();

private:
    void reload();

    QString m_directory, m_language;
    QJsonObject m_catalog;
    QFileSystemWatcher m_files;
};
