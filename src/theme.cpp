#include "theme.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>
#include <cmath>

Theme::Theme(QObject *parent)
    : QObject(parent), m_directory(QDir::homePath() + "/.local/state/omarchy/current") {
    m_debounce.setInterval(80);
    m_debounce.setSingleShot(true);
    connect(&m_files, &QFileSystemWatcher::fileChanged, this, [this] { m_debounce.start(); });
    connect(&m_files, &QFileSystemWatcher::directoryChanged, this, [this] { m_debounce.start(); });
    connect(&m_debounce, &QTimer::timeout, this, &Theme::reload);
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(1000);
    connect(&m_timeout, &QTimer::timeout, &m_rounding, &QProcess::kill);
    connect(&m_rounding, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        m_timeout.stop();
        const auto value = QJsonDocument::fromJson(m_rounding.readAllStandardOutput()).object().value("int");
        if (code == 0 && status == QProcess::NormalExit && value.isDouble() && m_radius != value.toInt()) {
            m_radius = qMax(0, value.toInt());
            emit changed();
        }
    });
    connect(&m_rounding, &QProcess::errorOccurred, this, [this] { m_timeout.stop(); });
    reload();
}

Theme::~Theme() {
    if (m_rounding.state() != QProcess::NotRunning) {
        m_rounding.kill();
        m_rounding.waitForFinished(500);
    }
}

QColor Theme::accentForeground() const {
    const auto linear = [](double value) { return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4); };
    const double luminance = 0.2126 * linear(m_accent.redF()) + 0.7152 * linear(m_accent.greenF())
                           + 0.0722 * linear(m_accent.blueF());
    return luminance > 0.179 ? Qt::black : Qt::white;
}

void Theme::refreshRounding() {
    if (qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE") || m_rounding.state() != QProcess::NotRunning)
        return;
    const auto hyprctl = QStandardPaths::findExecutable("hyprctl");
    if (!hyprctl.isEmpty()) {
        m_timeout.start();
        m_rounding.start(hyprctl, {"-j", "getoption", "decoration:rounding"});
    }
}

void Theme::reload() {
    const auto watched = m_files.files() + m_files.directories();
    if (!watched.isEmpty())
        m_files.removePaths(watched);
    const QString colors = m_directory + "/theme/colors.toml";
    const QStringList paths{QFileInfo(m_directory).absolutePath(), m_directory, m_directory + "/theme", colors};
    for (const auto &path : paths) {
        if (QFileInfo::exists(path))
            m_files.addPath(path);
    }

    QFile file(colors);
    QColor accent("#ffd60a");
    if (file.open(QIODevice::ReadOnly)) {
        static const QRegularExpression pattern(R"re(^\s*accent\s*=\s*["'](#[0-9a-fA-F]{6})["'])re",
                                                QRegularExpression::MultilineOption);
        const auto match = pattern.match(QString::fromUtf8(file.readAll()));
        if (match.hasMatch())
            accent = QColor(match.captured(1));
    }
    if (accent != m_accent) {
        m_accent = accent;
        emit changed();
    }
    refreshRounding();
}
