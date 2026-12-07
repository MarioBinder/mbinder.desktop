#include "backend.h"
#include "monitorlayout.h"
#include "theme.h"

#include <LayerShellQt/Window>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QLocale>
#include <QQmlContext>
#include <QQuickView>
#include <QScreen>
#include <QSet>
#include <QStandardPaths>
#include <QUuid>
#include <algorithm>
#include <limits>
#include <utility>

using MonitorLayout::Mode;

static QString legacyDirectory() {
    return QFileInfo(Profiles::directory()).absolutePath() + "/monitorprofile";
}

static QString setupProgram() {
    return QStandardPaths::locate(QStandardPaths::GenericDataLocation, "mbinder.desktop/integration/setup");
}

static QString profileId() {
    return QUuid::createUuid().toString(QUuid::Id128);
}

static QJsonObject liveMatch(const QJsonObject &saved, const QJsonArray &current, bool *ambiguous = nullptr) {
    QJsonObject match;
    const auto description = saved.value("description");
    const bool identifiable = !saved.value("serial").toString().isEmpty();
    for (const auto &entry : current) {
        const auto output = entry.toObject();
        if (description != output.value("description"))
            continue;
        if (identifiable ? output.value("serial") != saved.value("serial")
                         : output.value("name") != saved.value("name"))
            continue;
        if (!match.isEmpty()) {
            if (ambiguous)
                *ambiguous = true;
            return {};
        }
        match = output;
    }
    return match;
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
    : QObject(parent), m_theme(theme), m_hyprctl(QStandardPaths::findExecutable("hyprctl")) {
    m_probeTimeout.setSingleShot(true);
    m_probeTimeout.setInterval(3000);
    connect(&m_probeTimeout, &QTimer::timeout, &m_probe, &QProcess::kill);
    connect(&m_probe, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            loadFailed(tr("Hyprland konnte nicht abgefragt werden."));
    });
    connect(&m_probe, &QProcess::finished, this, [this](int, QProcess::ExitStatus) { readSnapshot(); });

    m_importTimeout.setSingleShot(true);
    m_importTimeout.setInterval(15000);
    connect(&m_importTimeout, &QTimer::timeout, &m_import, &QProcess::kill);
    connect(&m_import, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finishImport(false, tr("Der Profilimport konnte nicht gestartet werden."));
    });
    connect(&m_import, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        const bool ok = code == 0 && status == QProcess::NormalExit;
        finishImport(ok, QString::fromUtf8(ok ? m_import.readAllStandardOutput()
                                               : m_import.readAllStandardError()).trimmed());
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
    if (QDir().mkpath(Profiles::directory())) {
        m_profileWatcher.addPath(Profiles::directory());
        connect(&m_profileWatcher, &QFileSystemWatcher::directoryChanged, this, &Backend::queueRefresh);
    }
    loadProfiles();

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
    for (auto *process : {&m_probe, &m_import}) {
        process->disconnect(this);
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(500);
        }
    }
}

QString Backend::label(const QString &id) const {
    if (const auto *saved = Profiles::find(m_profiles, id))
        return saved->name;
    return tr("Standard");
}

QVariantList Backend::profiles() const {
    QVariantList list;
    for (const auto &saved : m_profiles.profiles) {
        qsizetype disabled = 0;
        for (const auto &output : saved.outputs)
            disabled += output.toObject().value("disabled").toBool();
        list.append(QVariantMap{{"id", saved.id}, {"name", saved.name},
                                {"monitorCount", saved.outputs.size() - disabled}, {"disabledCount", disabled},
                                {"active", saved.id == profile()}});
    }
    return list;
}

bool Backend::legacyAvailable() const {
    const QDir legacy(legacyDirectory());
    return m_storeReadable && m_profiles.profiles.isEmpty() && !QFileInfo::exists(Profiles::statePath())
        && !setupProgram().isEmpty()
        && (legacy.exists("aktiv") || !legacy.entryList({"mbinder.desktop-*.tsv"}, QDir::Files).isEmpty());
}

bool Backend::loadProfiles() {
    Profiles::State next;
    QString error;
    if (!Profiles::load(next, &error)) {
        m_storeReadable = false;
        setMessage(error, true);
        return false;
    }
    m_storeReadable = true;
    if (Profiles::encode(next) == Profiles::encode(m_profiles))
        return true;
    m_profiles = std::move(next);
    emit profilesChanged();
    emit profileChanged();
    emit editorChanged();
    return true;
}

bool Backend::changeProfiles(const std::function<bool(Profiles::State &, QString &)> &change) {
    Profiles::Lock lock;
    if (!lock.acquire()) {
        setMessage(tr("Die Profile werden gerade geändert."), true);
        return false;
    }
    Profiles::State next;
    QString error;
    if (!Profiles::load(next, &error) || !change(next, error) || !Profiles::save(next, &error)) {
        setMessage(error, true);
        return false;
    }
    loadProfiles();
    setMessage({});
    return true;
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
    const auto beforeProfile = profile();
    loadProfiles();
    const bool profileChangedNow = beforeProfile != profile();
    const auto next = json.array();
    const bool wasAvailable = m_available;
    const bool discardDraft = m_editor.isEmpty() && dirty() && (profileChangedNow || !sameLayout(m_live, next));
    m_live = next;
    m_available = true;
    if (!wasAvailable)
        emit availableChanged();
    if (discardDraft) {
        resetDraft();
        setMessage(tr("Die Anzeige oder das Profil hat sich geändert. Der Entwurf wurde verworfen."));
    } else if (profileChangedNow && m_editor.isEmpty()) {
        resetDraft();
    }
    emit monitorsChanged();
    emit draftChanged();
    setPhase(QStringLiteral("idle"));
    if (m_queuedRefresh)
        queueRefresh();
    if (std::exchange(m_nextRequested, false))
        nextProfile();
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
        queueRefresh();
}

void Backend::queueRefresh() {
    m_queuedRefresh = true;
    if (m_phase == QStringLiteral("idle"))
        m_refreshDelay.start();
}

QJsonArray Backend::sourceOutputs() const {
    if (m_editor.isEmpty())
        return m_live;
    QJsonArray outputs;
    for (const auto &value : m_editorOutputs) {
        auto output = value.toObject();
        const auto match = liveMatch(output, m_live);
        output["savedConnector"] = output.value("name");
        output["connector"] = match.isEmpty() ? output.value("name") : match.value("name");
        output["connected"] = !match.isEmpty();
        if (!match.isEmpty() && !match.value("availableModes").toArray().isEmpty())
            output["availableModes"] = match.value("availableModes");
        output["name"] = QStringLiteral("saved-%1").arg(outputs.size());
        outputs.append(output);
    }
    return outputs;
}

QJsonObject Backend::original(const QString &name) const {
    const auto source = sourceOutputs();
    for (const auto &value : source) {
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
    const auto source = sourceOutputs();
    result.reserve(source.size());
    for (const auto &value : source) {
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
            {"name", name}, {"connector", output.value("connector").toString(name)},
            {"connected", output.value("connected").toBool(true)}, {"number", result.size() + 1},
            {"model", output.value("model").toString().isEmpty() ? description : output.value("model").toString()},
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
    return m_phase == QStringLiteral("idle") && m_storeReadable && (m_available || !m_editor.isEmpty())
        && dirty() && !MonitorLayout::overlaps(layout());
}

QVariantMap Backend::snapPosition(const QString &name, int x, int y, int distance) const {
    const QPoint requested(qBound(-65535, x, 65535), qBound(-65535, y, 65535));
    const auto position = MonitorLayout::snappedPosition(staged(name), layout(), requested, qBound(0, distance, 512));
    return {{"x", qBound(-65535, position.x(), 65535)}, {"y", qBound(-65535, position.y(), 65535)}};
}

void Backend::moveMonitor(const QString &name, int x, int y, int distance) {
    auto output = staged(name);
    if (!editable(output) || m_phase != QStringLiteral("idle") || (!m_available && m_editor.isEmpty()))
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
    if (!editable(output) || m_phase != QStringLiteral("idle") || (!m_available && m_editor.isEmpty()))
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

bool Backend::createProfile(const QString &name) {
    if (m_phase != "idle" || !m_available || !m_editor.isEmpty())
        return false;
    if (legacyAvailable()) {
        setMessage(tr("Übernimm zuerst die vorhandenen Profile."), true);
        return false;
    }
    const auto current = layout();
    if (MonitorLayout::overlaps(current)) {
        setMessage(tr("Die Monitore überlappen sich. Verschiebe sie, bis ihre Kanten frei sind."), true);
        return false;
    }
    QJsonArray outputs;
    bool active = false;
    for (const auto &output : current) {
        if (output.value("name").toString().isEmpty() || MonitorLayout::isMirrored(output))
            continue;
        active |= editable(output) && output.value("dpmsStatus").toBool(true);
        outputs.append(output);
    }
    if (!active) {
        setMessage(tr("Für ein Profil muss mindestens ein Monitor aktiv sein."), true);
        return false;
    }
    return changeProfiles([&](Profiles::State &state, QString &) {
        state.profiles.append(Profiles::Profile{profileId(), name.trimmed(), outputs});
        return true;
    });
}

bool Backend::renameProfile(const QString &id, const QString &name) {
    if (m_phase != "idle")
        return false;
    return changeProfiles([&](Profiles::State &state, QString &error) {
        auto *saved = Profiles::find(state, id);
        if (!saved) {
            error = tr("Das Profil ist nicht mehr vorhanden.");
            return false;
        }
        saved->name = name.trimmed();
        return true;
    });
}

bool Backend::duplicateProfile(const QString &id, const QString &name) {
    if (m_phase != "idle")
        return false;
    return changeProfiles([&](Profiles::State &state, QString &error) {
        const auto *saved = Profiles::find(state, id);
        if (!saved) {
            error = tr("Das Profil ist nicht mehr vorhanden.");
            return false;
        }
        state.profiles.append(Profiles::Profile{profileId(), name.trimmed(), saved->outputs});
        return true;
    });
}

bool Backend::deleteProfile(const QString &id) {
    if (id.isEmpty() || m_phase != "idle" || !m_editor.isEmpty())
        return false;
    if (id == profile())
        return beginSwitch({}, id);
    return changeProfiles([&](Profiles::State &state, QString &error) {
        if (state.active == id) {
            error = tr("Das Profil ist inzwischen aktiv. Wähle zuerst ein anderes Profil.");
            return false;
        }
        if (state.profiles.removeIf([&](const Profiles::Profile &saved) { return saved.id == id; }) != 1) {
            error = tr("Das Profil ist nicht mehr vorhanden.");
            return false;
        }
        return true;
    });
}

bool Backend::editProfile(const QString &id) {
    if (m_phase != "idle" || dirty() || !loadProfiles())
        return false;
    const auto *saved = Profiles::find(m_profiles, id);
    if (!saved) {
        setMessage(tr("Das Profil ist nicht mehr vorhanden."), true);
        return false;
    }
    m_editor = id;
    m_editorOutputs = saved->outputs;
    resetDraft();
    emit editorChanged();
    publishDraft();
    return true;
}

bool Backend::closeEditor() {
    if (m_phase != "idle" || dirty())
        return false;
    m_editor.clear();
    m_editorOutputs = {};
    resetDraft();
    emit editorChanged();
    publishDraft();
    return true;
}

bool Backend::saveProfile() {
    if (m_editor.isEmpty() || !canApply()) {
        if (!m_editor.isEmpty() && dirty() && MonitorLayout::overlaps(layout()))
            setMessage(tr("Die Monitore überlappen sich. Verschiebe sie, bis ihre Kanten frei sind."), true);
        return false;
    }
    QJsonArray outputs;
    for (auto output : layout()) {
        output["name"] = output.take("savedConnector");
        output.remove("connected");
        output.remove("connector");
        outputs.append(output);
    }
    if (!changeProfiles([&](Profiles::State &state, QString &error) {
        auto *saved = Profiles::find(state, m_editor);
        if (!saved || saved->outputs != m_editorOutputs) {
            error = tr("Das Profil wurde inzwischen geändert. Öffne es erneut.");
            return false;
        }
        saved->outputs = outputs;
        return true;
    }))
        return false;
    const auto *updated = Profiles::find(m_profiles, m_editor);
    if (updated)
        m_editorOutputs = updated->outputs;
    resetDraft();
    publishDraft();
    setMessage(tr("Profil gespeichert."));
    return true;
}

bool Backend::switchProfile(const QString &id) {
    return beginSwitch(id);
}

bool Backend::beginSwitch(const QString &id, const QString &removeId) {
    if (m_phase != "idle" || !m_available || dirty() || !loadProfiles())
        return false;
    if (!removeId.isEmpty() && profile() != removeId) {
        setMessage(tr("Das aktive Profil hat sich geändert. Prüfe die Auswahl erneut."), true);
        return false;
    }
    if (legacyAvailable()) {
        setMessage(tr("Übernimm zuerst die vorhandenen Profile."), true);
        return false;
    }
    const auto *saved = Profiles::find(m_profiles, id);
    if (!id.isEmpty() && !saved) {
        setMessage(tr("Das Profil ist nicht mehr vorhanden."), true);
        return false;
    }
    m_missingMonitors.clear();
    m_ambiguousMonitors.clear();
    if (saved) {
        for (const auto &entry : saved->outputs) {
            const auto output = entry.toObject();
            bool ambiguous = false;
            if (liveMatch(output, m_live, &ambiguous).isEmpty()) {
                const auto model = output.value("model").toString();
                auto &list = ambiguous ? m_ambiguousMonitors : m_missingMonitors;
                list.append(model.isEmpty() ? output.value("name").toString() : model);
            }
        }
    }
    if (!m_editor.isEmpty())
        closeEditor();
    clearIdentification();
    setMessage({});
    m_target = id;
    m_switching = true;
    emit targetChanged();
    setPhase(QStringLiteral("applying"));
    if (!m_preview.switchTo(profile(), id, m_live, !removeId.isEmpty())) {
        m_switching = false;
        emit targetChanged();
        setPhase(QStringLiteral("idle"));
        setMessage(tr("Die Anzeigevorschau konnte nicht gestartet werden."), true);
        return false;
    }
    return true;
}

void Backend::nextProfile() {
    if (m_profiles.profiles.isEmpty())
        return;
    auto selected = std::ranges::find_if(m_profiles.profiles, [&](const Profiles::Profile &saved) {
        return saved.id == profile();
    });
    if (selected == m_profiles.profiles.end() || ++selected == m_profiles.profiles.end())
        selected = m_profiles.profiles.begin();
    if (selected->id != profile())
        switchProfile(selected->id);
}

void Backend::inspectLegacy() {
    startImport(true);
}

bool Backend::importLegacy() {
    return m_legacyReady && startImport(false);
}

bool Backend::startImport(bool dryRun) {
    if (!legacyAvailable() || m_phase != "idle" || dirty() || m_import.state() != QProcess::NotRunning)
        return false;
    m_legacyDryRun = dryRun;
    m_legacyReady = false;
    m_legacySummary.clear();
    emit legacySummaryChanged();
    QStringList args{"import-legacy"};
    if (dryRun)
        args.append("--dry-run");
    else
        setPhase(QStringLiteral("switching"));
    m_importTimeout.start();
    m_import.start(setupProgram(), args);
    return true;
}

void Backend::finishImport(bool success, const QString &output) {
    m_importTimeout.stop();
    const auto status = output.isEmpty() ? tr("Der Profilimport konnte nicht abgeschlossen werden.") : output;
    if (m_legacyDryRun) {
        m_legacySummary = status;
        m_legacyReady = success;
        emit legacySummaryChanged();
        return;
    }
    setMessage(success ? tr("Vorhandene Profile übernommen.") : status, !success);
    setPhase(QStringLiteral("idle"));
    refresh();
}

void Backend::apply() {
    if (!m_editor.isEmpty()) {
        saveProfile();
        return;
    }
    if (!canApply())
        return;
    if (legacyAvailable()) {
        setMessage(tr("Übernimm zuerst die vorhandenen Profile."), true);
        return;
    }
    QJsonArray changes;
    for (auto output : std::as_const(m_changes)) {
        output["mode"] = MonitorLayout::currentMode(output).key();
        changes.append(output);
    }
    clearIdentification();
    setMessage({});
    setPhase(QStringLiteral("applying"));
    if (!m_preview.start(profile(), m_live, changes)) {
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
    else if (kept && m_switching)
        setMessage(tr("Profil %1 aktiviert.").arg(label(m_target)));
    else
        setMessage(kept ? tr("Anzeigeeinstellungen gespeichert.") : tr("Vorherige Anzeigeeinstellungen geladen."));
    m_switching = false;
    m_target.clear();
    m_missingMonitors.clear();
    m_ambiguousMonitors.clear();
    emit targetChanged();
    emit monitorsChanged();
    emit draftChanged();
    setPhase(QStringLiteral("idle"));
    refresh();
}

void Backend::identify() {
    if (!m_available || m_phase != QStringLiteral("idle") || !m_editor.isEmpty())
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
