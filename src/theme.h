#pragma once

#include <QColor>
#include <QFileSystemWatcher>
#include <QObject>
#include <QProcess>
#include <QTimer>

class Theme : public QObject {
    Q_OBJECT
    Q_PROPERTY(QColor accent READ accent NOTIFY changed)
    Q_PROPERTY(QColor accentForeground READ accentForeground NOTIFY changed)
    Q_PROPERTY(int radius READ radius NOTIFY changed)

public:
    explicit Theme(QObject *parent = nullptr);
    ~Theme() override;
    QColor accent() const { return m_accent; }
    QColor accentForeground() const;
    int radius() const { return m_radius; }
    void refreshRounding();

signals:
    void changed();

private:
    void reload();

    QString m_directory;
    QColor m_accent = QColor("#ffd60a");
    int m_radius = 0;
    QFileSystemWatcher m_files;
    QTimer m_debounce, m_timeout;
    QProcess m_rounding;
};
