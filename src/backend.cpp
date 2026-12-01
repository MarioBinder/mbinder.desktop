#include "backend.h"
#include "monitorlayout.h"
#include "theme.h"

#include <LayerShellQt/Window>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QLocale>
#include <QQmlContext>
#include <QQuickView>
#include <QScreen>
#include <QSet>
#include <QStandardPaths>
#include <algorithm>
#include <limits>
#include <utility>

using MonitorLayout::Mode;

static QString profileDirectory() {
    const QString state = qEnvironmentVariable("XDG_STATE_HOME");
    return (state.isEmpty() ? QDir::homePath() + "/.local/state" : state) + "/monitorprofile";
}

static bool editable(const QJsonObject &output) {
    return !output.isEmpty() && !output.value("disabled").toBool() && !MonitorLayout::isMirrored(output)
        && !MonitorLayout::logicalSize(output).isEmpty();
}

static bool sameSettings(const QJsonObject &left, const QJsonObject &right) {
    return left.value("x") == right.value("x") && left.value("y") == right.value("y")
        && MonitorLayout::currentMode(left).key() == MonitorLayout::currentMode(right).key();
}

static bool sameLayout(const QJsonArray &left, const QJsonArray &right) {
    if (left.size() != right.size())
        return false;
    const QStringList keys{"description", "serial", "disabled", "scale", "transform", "mirrorOf", "availableModes"};
    for (const auto &value : left) {
        const auto output = value.toObject();
        const auto match = std::find_if(right.cbegin(), right.cend(), [&](const QJsonValue &item) {
            return item.toObject().value("name") == output.value("name");
        });
        if (match == right.end())
            return false;
        const auto other = (*match).toObject();
        if (!sameSettings(output, other) || std::ranges::any_of(keys, [&](const QString &key) {
            return output.value(key) != other.value(key);
        }))
            return false;
    }
    return true;
}

Backend::Backend(Theme &theme, QObject *parent)
    : QObject(parent), m_theme(theme), m_profile(activeProfile()),
      m_hyprctl(QStandardPaths::findExecutable("hyprctl")) {
    m_probeTimeout.setSingleShot(true);
    m_probeTimeout.setInterval(3000);
    connect(&m_probeTimeout, &QTimer::timeout, &m_probe, &QProcess::kill);
    connect(&m_probe, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            loadFailed(tr("Hyprland konnte nicht abgefragt werden."));
    });
    connect(&m_probe, &QProcess::finished, this, [this](int, QProcess::ExitStatus) { readSnapshot(); });

    m_switchTimeout.setSingleShot(true);
    m_switchTimeout.setInterval(8000);
    connect(&m_switchTimeout, &QTimer::timeout, &m_switch, &QProcess::kill);
    connect(&m_switch, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            m_switchTimeout.stop();
            setPhase(QStringLiteral("idle"));
            setMessage(tr("Der Profilwechsel konnte nicht gestartet werden."), true);
        }
    });
    connect(&m_switch, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        m_switchTimeout.stop();
        if (code != 0 || status != QProcess::NormalExit) {
            const auto details = QString::fromUtf8(m_switch.readAllStandardError()).trimmed();
            setMessage(details.isEmpty() ? tr("Der Profilwechsel wurde nicht bestätigt.") : details, true);
        }
        setPhase(QStringLiteral("idle"));
        refresh();
    });

    m_refreshDelay.setSingleShot(true);
    m_refreshDelay.setInterval(160);
    connect(&m_refreshDelay, &QTimer::timeout, this, &Backend::refresh);
    m_reconnectDelay.setSingleShot(true);
    m_reconnectDelay.setInterval(1500);
    connect(&m_reconnectDelay, &QTimer::timeout, this, &Backend::reconnect);
    connect(&m_events, &QLocalSocket::readyRead, this, &Backend::onEvents);
    connect(&m_events, &QLocalSocket::connected, this, &Backend::queueRefresh);
    connect(&m_events, &QLocalSocket::disconnected, this, [this] {
        m_eventBuffer.clear();
        m_reconnectDelay.start();
    });
    connect(&m_events, &QLocalSocket::errorOccurred, this, [this] { m_reconnectDelay.start(); });
    if (QDir(profileDirectory()).exists()) {
        m_profileWatcher.addPath(profileDirectory());
        connect(&m_profileWatcher, &QFileSystemWatcher::directoryChanged, this, [this] {
            if (activeProfile() != m_profile)
                externalChange();
        });
    }

    m_countdown.setInterval(100);
    connect(&m_countdown, &QTimer::timeout, this, [this] {
        const int seconds = qMax(0, 15 - static_cast<int>(m_previewClock.elapsed() / 1000));
        if (seconds != m_secondsRemaining) {
            m_secondsRemaining = seconds;
            emit secondsRemainingChanged();
        }
    });
    connect(&m_preview, &Preview::previewReady, this, [this] {
        if (m_phase != QStringLiteral("applying"))
            return;
        m_secondsRemaining = 15;
        emit secondsRemainingChanged();
        m_previewClock.start();
        m_countdown.start();
        setPhase(QStringLiteral("preview"));
    });
    connect(&m_preview, &Preview::finished, this, &Backend::finishPreview);

    m_identificationTimeout.setSingleShot(true);
    m_identificationTimeout.setInterval(5000);
    connect(&m_identificationTimeout, &QTimer::timeout, this, &Backend::clearIdentification);
    connect(qGuiApp, &QGuiApplication::screenRemoved, this, &Backend::clearIdentification);
    QTimer::singleShot(0, this, [this] {
        reconnect();
        refresh();
    });
}

Backend::~Backend() {
    m_events.disconnect(this);
    m_events.abort();
    clearIdentification();
    for (auto *process : {&m_probe, &m_switch}) {
        process->disconnect(this);
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(500);
        }
    }
}

QString Backend::activeProfile() {
    QFile file(profileDirectory() + "/aktiv");
    if (file.open(QIODevice::ReadOnly)) {
        const auto profile = file.readLine().trimmed();
        if (profile == "work" || profile == "arbeit")
            return QStringLiteral("work");
    }
    return QStringLiteral("home");
}

void Backend::refresh() {
    if (m_phase != QStringLiteral("idle")) {
        m_queuedRefresh = true;
        return;
    }
    m_refreshDelay.stop();
    m_queuedRefresh = false;
    if (m_hyprctl.isEmpty()) {
        loadFailed(tr("hyprctl wurde nicht gefunden."));
        return;
    }
    setPhase(QStringLiteral("loading"));
    m_probeTimeout.start();
    m_probe.start(m_hyprctl, {"-j", "monitors", "all"});
}

void Backend::loadFailed(const QString &message) {
    m_probeTimeout.stop();
    if (m_available) {
        m_available = false;
        emit availableChanged();
        emit draftChanged();
    }
    setMessage(message, true);
    setPhase(QStringLiteral("idle"));
}

void Backend::readSnapshot() {
    m_probeTimeout.stop();
    const auto json = QJsonDocument::fromJson(m_probe.readAllStandardOutput());
    if (m_probe.exitStatus() != QProcess::NormalExit || m_probe.exitCode() != 0 || !json.isArray()) {
        loadFailed(tr("Die Monitore konnten nicht aus der Hyprland-Sitzung gelesen werden."));
        return;
    }
    const QString profile = activeProfile();
    const bool profileChangedNow = m_profile != profile;
    const auto next = json.array();
    const bool wasAvailable = m_available;
    const bool discardDraft = dirty() && (profileChangedNow || !sameLayout(m_live, next));
    m_live = next;
    m_available = true;
    if (profileChangedNow) {
        m_profile = profile;
        emit profileChanged();
    }
    if (!wasAvailable)
        emit availableChanged();
    if (discardDraft) {
        resetDraft();
        setMessage(tr("Die Anzeige oder das Profil hat sich geändert. Der Entwurf wurde verworfen."));
    } else if (profileChangedNow) {
        resetDraft();
    }
    emit monitorsChanged();
    emit draftChanged();
    setPhase(QStringLiteral("idle"));
    if (m_queuedRefresh)
        queueRefresh();
}

void Backend::reconnect() {
    const auto runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    const auto instance = qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
    if (!runtime.isEmpty() && !instance.isEmpty() && m_events.state() == QLocalSocket::UnconnectedState)
        m_events.connectToServer(runtime + "/hypr/" + instance + "/.socket2.sock", QIODevice::ReadOnly);
}

void Backend::onEvents() {
    m_eventBuffer += m_events.readAll();
    bool changed = false;
    for (auto newline = m_eventBuffer.indexOf('\n'); newline >= 0; newline = m_eventBuffer.indexOf('\n')) {
        const auto line = m_eventBuffer.first(newline);
        if (line.startsWith("configreloaded>>"))
            m_theme.refreshRounding();
        changed |= line.startsWith("monitoraddedv2>>") || line.startsWith("monitorremovedv2>>")
                || line.startsWith("configreloaded>>");
        m_eventBuffer.remove(0, newline + 1);
    }
    if (m_eventBuffer.size() > 65536)
        m_eventBuffer.clear();
    if (changed)
        externalChange();
}

void Backend::externalChange() {
    if (m_phase == QStringLiteral("preview") || m_phase == QStringLiteral("applying")) {
        m_previewInvalidated = true;
        revert();
    }
    queueRefresh();
}

void Backend::queueRefresh() {
    m_queuedRefresh = true;
    if (m_phase == QStringLiteral("idle"))
        m_refreshDelay.start();
}

QJsonObject Backend::original(const QString &name) const {
    for (const auto &value : m_live) {
        const auto output = value.toObject();
        if (output.value("name").toString() == name)
            return output;
    }
    return {};
}

QJsonObject Backend::staged(const QString &name) const {
    auto found = m_changes.constFind(name);
    return found == m_changes.cend() ? original(name) : found.value();
}

QVector<QJsonObject> Backend::layout() const {
    QVector<QJsonObject> result;
    result.reserve(m_live.size());
    for (const auto &value : m_live) {
        const auto output = value.toObject();
        const auto found = m_changes.constFind(output.value("name").toString());
        result.append(found == m_changes.cend() ? output : found.value());
    }
    return result;
}

QVariantList Backend::monitors() const {
    QVariantList result;
    const QLocale locale;
    const auto outputs = layout();
    for (const auto &output : outputs) {
        const auto name = output.value("name").toString();
        if (name.isEmpty())
            continue;
        const auto current = MonitorLayout::currentMode(output);
        const auto size = MonitorLayout::logicalSize(output);
        QVariantList resolutions, rates;
        QSet<QString> seen;
        for (const Mode &mode : MonitorLayout::availableModes(output)) {
            const auto resolution = mode.resolution();
            if (!seen.contains(resolution)) {
                seen.insert(resolution);
                resolutions.append(QVariantMap{{"text", QStringLiteral("%1 × %2").arg(mode.pixels.width()).arg(mode.pixels.height())},
                                               {"value", resolution}});
            }
            if (mode.pixels == current.pixels) {
                rates.append(QVariantMap{{"text", tr("%1 Hz").arg(locale.toString(mode.centihertz / 100.0, 'f',
                                              mode.centihertz % 100 == 0 ? 0 : 2))},
                                         {"value", mode.key()}});
            }
        }
        const auto description = output.value("description").toString();
        result.append(QVariantMap{
            {"name", name}, {"number", result.size() + 1}, {"model", output.value("model").toString(description)},
            {"description", description}, {"x", output.value("x").toInt()}, {"y", output.value("y").toInt()},
            {"logicalWidth", qMax(0, size.width())}, {"logicalHeight", qMax(0, size.height())},
            {"scale", output.value("scale").toDouble(1)}, {"transform", output.value("transform").toInt()},
            {"disabled", output.value("disabled").toBool()}, {"mirrored", MonitorLayout::isMirrored(output)},
            {"editable", editable(output)}, {"resolution", current.resolution()}, {"mode", current.key()},
            {"resolutions", resolutions}, {"refreshRates", rates},
        });
    }
    return result;
}

bool Backend::canApply() const {
    return m_phase == QStringLiteral("idle") && m_available && dirty() && !MonitorLayout::overlaps(layout());
}

QVariantMap Backend::snapPosition(const QString &name, int x, int y, int distance) const {
    const QPoint requested(qBound(-65535, x, 65535), qBound(-65535, y, 65535));
    const auto position = MonitorLayout::snappedPosition(staged(name), layout(), requested, qBound(0, distance, 512));
    return {{"x", qBound(-65535, position.x(), 65535)}, {"y", qBound(-65535, position.y(), 65535)}};
}

void Backend::moveMonitor(const QString &name, int x, int y, int distance) {
    auto output = staged(name);
    if (!editable(output) || m_phase != QStringLiteral("idle") || !m_available)
        return;
    const auto next = snapPosition(name, x, y, distance);
    output["x"] = next.value("x").toInt();
    output["y"] = next.value("y").toInt();
    updateDraft(output);
}

void Backend::setResolution(const QString &name, const QString &resolution) {
    const auto output = staged(name);
    const int rate = MonitorLayout::currentMode(output).centihertz;
    QString closest;
    int distance = std::numeric_limits<int>::max();
    for (const auto &mode : MonitorLayout::availableModes(original(name))) {
        if (mode.resolution() != resolution || qAbs(mode.centihertz - rate) >= distance)
            continue;
        closest = mode.key();
        distance = qAbs(mode.centihertz - rate);
    }
    if (!closest.isEmpty())
        setMode(name, closest);
}

void Backend::setMode(const QString &name, const QString &key) {
    auto output = staged(name);
    if (!editable(output) || m_phase != QStringLiteral("idle") || !m_available)
        return;
    const auto modes = MonitorLayout::availableModes(original(name));
    const auto mode = std::ranges::find_if(modes, [&](const Mode &candidate) { return candidate.key() == key; });
    if (mode == modes.end() || MonitorLayout::currentMode(output).key() == key)
        return;
    const double scale = output.value("scale").toDouble(1);
    if (!MonitorLayout::supportsScale(mode->pixels, scale)) {
        setMessage(tr("%1 passt nicht zur Skalierung %2 dieses Monitors.")
                   .arg(mode->resolution(), QLocale().toString(scale)), true);
        emit monitorsChanged();
        return;
    }
    output["width"] = mode->pixels.width();
    output["height"] = mode->pixels.height();
    output["refreshRate"] = mode->centihertz / 100.0;
    updateDraft(output);
}

void Backend::updateDraft(const QJsonObject &output) {
    const auto name = output.value("name").toString();
    if (sameSettings(output, staged(name)))
        return;
    m_undo.append(m_changes);
    if (m_undo.size() > 128)
        m_undo.removeFirst();
    m_redo.clear();
    if (sameSettings(output, original(name)))
        m_changes.remove(name);
    else
        m_changes.insert(name, output);
    publishDraft();
}

void Backend::publishDraft() {
    const bool overlap = dirty() && MonitorLayout::overlaps(layout());
    setMessage(overlap ? tr("Die Monitore überlappen sich. Verschiebe sie, bis ihre Kanten frei sind.") : QString(), overlap);
    emit monitorsChanged();
    emit draftChanged();
}

void Backend::undo() {
    if (m_phase != QStringLiteral("idle") || m_undo.isEmpty())
        return;
    m_redo.append(m_changes);
    m_changes = m_undo.takeLast();
    publishDraft();
}

void Backend::redo() {
    if (m_phase != QStringLiteral("idle") || m_redo.isEmpty())
        return;
    m_undo.append(m_changes);
    m_changes = m_redo.takeLast();
    publishDraft();
}

void Backend::resetDraft() {
    m_changes.clear();
    m_undo.clear();
    m_redo.clear();
}

void Backend::discard() {
    if (m_phase != QStringLiteral("idle"))
        return;
    resetDraft();
    publishDraft();
}

void Backend::switchProfile(const QString &profile) {
    if (m_phase != QStringLiteral("idle") || dirty() || profile == m_profile || (profile != "home" && profile != "work"))
        return;
    const auto helper = QDir::homePath() + "/.local/bin/monitorprofil";
    setMessage({});
    setPhase(QStringLiteral("switching"));
    m_switchTimeout.start();
    m_switch.start(helper, {profile});
}

void Backend::apply() {
    if (!canApply())
        return;
    QJsonArray changes;
    for (auto output : std::as_const(m_changes)) {
        output["mode"] = MonitorLayout::currentMode(output).key();
        changes.append(output);
    }
    clearIdentification();
    setMessage({});
    m_previewInvalidated = false;
    setPhase(QStringLiteral("applying"));
    if (!m_preview.start(m_profile, m_live, changes)) {
        setPhase(QStringLiteral("idle"));
        setMessage(tr("Die Anzeigevorschau konnte nicht gestartet werden."), true);
    }
}

void Backend::confirm() {
    if (m_phase != QStringLiteral("preview") || m_secondsRemaining <= 0)
        return;
    m_countdown.stop();
    setPhase(QStringLiteral("saving"));
    m_preview.confirm();
}

void Backend::revert() {
    if (m_phase != QStringLiteral("preview") && m_phase != QStringLiteral("applying"))
        return;
    m_countdown.stop();
    setPhase(QStringLiteral("reverting"));
    m_preview.cancel();
}

void Backend::finishPreview(bool kept, const QString &message) {
    m_countdown.stop();
    resetDraft();
    if (!message.isEmpty())
        setMessage(message, !kept);
    else if (m_previewInvalidated)
        setMessage(tr("Die Vorschau wurde wegen eines Profil- oder Anschlusswechsels beendet."));
    else
        setMessage(kept ? tr("Anzeigeeinstellungen gespeichert.") : tr("Vorherige Anzeigeeinstellungen geladen."));
    emit monitorsChanged();
    emit draftChanged();
    setPhase(QStringLiteral("idle"));
    refresh();
}

void Backend::identify() {
    if (!m_available || m_phase != QStringLiteral("idle"))
        return;
    clearIdentification();
    if (!QGuiApplication::platformName().startsWith("wayland")) {
        setMessage(tr("Die Monitornummern können nur in einer Wayland-Sitzung eingeblendet werden."), true);
        return;
    }
    const auto screens = QGuiApplication::screens();
    int number = 0;
    for (const auto &value : m_live) {
        const auto output = value.toObject();
        const auto name = output.value("name").toString();
        if (name.isEmpty())
            continue;
        ++number;
        if (!editable(output) || !output.value("dpmsStatus").toBool(true))
            continue;
        const auto screen = std::ranges::find_if(screens, [&](const QScreen *screen) { return screen->name() == name; });
        if (screen == screens.end())
            continue;
        auto *view = new QQuickView;
        view->setScreen(*screen);
        view->setFlags(Qt::FramelessWindowHint | Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus);
        view->setColor(Qt::transparent);
        auto *window = LayerShellQt::Window::get(view);
        window->setScreen(*screen);
        window->setScope(QStringLiteral("mbinder.desktop-identify"));
        window->setAnchors(LayerShellQt::Window::AnchorNone);
        window->setLayer(LayerShellQt::Window::LayerOverlay);
        window->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
        window->setExclusiveZone(-1);
        window->setCloseOnDismissed(true);
        view->rootContext()->setContextProperty("identifierNumber", number);
        view->rootContext()->setContextProperty("identifierName", name);
        view->rootContext()->setContextProperty("theme", &m_theme);
        view->setSource(QUrl(QStringLiteral("qrc:/Identify.qml")));
        if (view->status() == QQuickView::Error) {
            delete view;
            continue;
        }
        m_identifiers.append(view);
        view->show();
    }
    if (m_identifiers.isEmpty())
        setMessage(tr("Kein aktiver Bildschirm konnte identifiziert werden."), true);
    else
        m_identificationTimeout.start();
}

void Backend::clearIdentification() {
    m_identificationTimeout.stop();
    for (auto view : std::as_const(m_identifiers)) {
        if (view) {
            view->hide();
            delete view;
        }
    }
    m_identifiers.clear();
}

void Backend::setPhase(const QString &phase) {
    if (phase != m_phase) {
        m_phase = phase;
        emit phaseChanged();
        emit draftChanged();
    }
}

void Backend::setMessage(const QString &message, bool error) {
    if (message != m_message || error != m_messageError) {
        m_message = message;
        m_messageError = error;
        emit messageChanged();
    }
}
