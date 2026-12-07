#include "preview.h"
#include "monitorlayout.h"
#include "profiles.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QThread>
#include <QUuid>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <functional>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace {

constexpr int ConfirmationMs = 15000;
constexpr qint64 RequestLimit = 256 * 1024;
constexpr qint64 ProfileStateLimit = 4 * 1024 * 1024;
constexpr qint64 LayoutLimit = 128 * 1024;
constexpr int LayoutRows = 256;
constexpr int CoordinateLimit = 10000000;
const QByteArray LayoutHeader = "mbinder.desktop 1\n";

using Outputs = QHash<QString, QJsonObject>;

QString message(const char* source) {
    return QCoreApplication::translate("Preview", source);
}

struct FileState {
    bool exists = false;
    QByteArray bytes;

    bool operator==(const FileState&) const = default;
};

struct LayoutState {
    FileState canonical;
    FileState legacy;

    const FileState& loaded() const { return canonical.exists ? canonical : legacy; }
    bool operator==(const LayoutState&) const = default;
};

class ProfileLock {
public:
    explicit ProfileLock(const QString& path)
        : m_fd(::open(QFile::encodeName(path).constData(), O_CREAT | O_RDONLY | O_CLOEXEC, 0600)) {}

    ~ProfileLock() {
        if (m_fd >= 0)
            ::close(m_fd);
    }

    ProfileLock(const ProfileLock&) = delete;
    ProfileLock& operator=(const ProfileLock&) = delete;

    bool lock(int timeoutMs = 0) const {
        if (m_fd < 0)
            return false;
        QDeadlineTimer deadline(timeoutMs);
        while (::flock(m_fd, LOCK_EX | LOCK_NB) != 0) {
            if ((errno != EWOULDBLOCK && errno != EINTR) || deadline.hasExpired())
                return false;
            QThread::msleep(25);
        }
        return true;
    }

private:
    int m_fd;
};

QString stateDirectory() {
    const QString state = qEnvironmentVariable("XDG_STATE_HOME");
    return QDir(state.isEmpty() ? QDir::homePath() + "/.local/state" : state).filePath("monitorprofile");
}

bool readFile(const QString& path, FileState& result, qint64 limit = RequestLimit) {
    result = {};
    if (!QFileInfo::exists(path))
        return true;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    result.exists = true;
    result.bytes = file.read(limit + 1);
    return file.error() == QFile::NoError && result.bytes.size() <= limit;
}

QString activeProfile(const FileState& state) {
    auto content = state.bytes;
    while (content.endsWith('\n'))
        content.chop(1);
    if (content.isEmpty() || content == "home")
        return QStringLiteral("home");
    return content == "work" || content == "arbeit" ? QStringLiteral("work") : QString{};
}

bool saveLayout(const QString& path, const QByteArray& data, bool privateFile = false) {
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly)
        && (!privateFile || file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner))
        && file.write(data) == data.size() && file.commit();
}

QByteArray hyprctl(const QStringList& arguments, QDeadlineTimer deadline = QDeadlineTimer(2500)) {
    if (deadline.hasExpired())
        return {};
    QProcess process;
    process.start("hyprctl", arguments, QIODevice::ReadOnly);
    if (!process.waitForStarted(deadline.remainingTime()) || !process.waitForFinished(deadline.remainingTime())) {
        process.kill();
        process.waitForFinished(250);
        return {};
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return {};
    return process.readAllStandardOutput().trimmed();
}

bool indexOutputs(const QJsonArray& items, Outputs& result) {
    for (const QJsonValue& item : items) {
        const auto output = item.toObject();
        const auto name = output.value("name").toString();
        if (name.isEmpty() || result.contains(name))
            return false;
        result.insert(name, output);
    }
    return !result.isEmpty();
}

Outputs readOutputs(QDeadlineTimer deadline = QDeadlineTimer(2500)) {
    Outputs result;
    const auto json = QJsonDocument::fromJson(hyprctl({"-j", "monitors", "all"}, deadline));
    if (!json.isArray() || !indexOutputs(json.array(), result))
        return {};
    return result;
}

bool sameIdentity(const QJsonObject& a, const QJsonObject& b) {
    return a.value("description") == b.value("description") && a.value("serial") == b.value("serial");
}

bool sameConnected(const Outputs& expected, const Outputs& actual) {
    if (expected.size() != actual.size())
        return false;
    for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
        const auto other = actual.value(it.key());
        if (other.isEmpty() || !sameIdentity(it.value(), other))
            return false;
    }
    return true;
}

bool sameTopology(const Outputs& expected, const Outputs& actual) {
    if (!sameConnected(expected, actual))
        return false;
    for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
        if (it->value("disabled") != actual.value(it.key()).value("disabled"))
            return false;
    }
    return true;
}

bool matchingGeometry(const QJsonObject& expected, const QJsonObject& actual) {
    // Hyprland advertises refresh rates with two decimals, but reports the current rate more precisely.
    return expected.value("width") == actual.value("width") && expected.value("height") == actual.value("height")
        && expected.value("x") == actual.value("x") && expected.value("y") == actual.value("y")
        && expected.value("transform") == actual.value("transform") && expected.value("mirrorOf") == actual.value("mirrorOf")
        && std::abs(expected.value("refreshRate").toDouble() - actual.value("refreshRate").toDouble()) <= 0.006
        && std::abs(expected.value("scale").toDouble() - actual.value("scale").toDouble()) <= 0.001;
}

bool matchesLayout(const Outputs& expected, const Outputs& actual) {
    if (!sameTopology(expected, actual))
        return false;
    for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
        if (it->value("disabled").toBool())
            continue;
        if (!matchingGeometry(it.value(), actual.value(it.key())))
            return false;
    }
    return true;
}

bool waitForLayout(const Outputs& expected, QDeadlineTimer deadline = QDeadlineTimer(1500)) {
    do {
        const auto actual = readOutputs(deadline);
        if (matchesLayout(expected, actual))
            return true;
        if (actual.isEmpty() || !sameTopology(expected, actual))
            return false;
        QThread::msleep(40);
    } while (!deadline.hasExpired());
    return false;
}

bool reload(QDeadlineTimer deadline = QDeadlineTimer(5000)) {
    if (hyprctl({"reload"}, deadline) != "ok")
        return false;
    const auto errors = QJsonDocument::fromJson(hyprctl({"-j", "configerrors"}, deadline));
    if (!errors.isArray())
        return false;
    for (const auto& error : errors.array()) {
        if (!error.isString() || !error.toString().trimmed().isEmpty())
            return false;
    }
    return true;
}

QByteArray layoutRow(const QJsonObject& output, const QString& mode) {
    static const QRegularExpression nameFormat("^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$");
    const auto name = output.value("name").toString();
    const auto description = output.value("description").toString().toUtf8();
    const auto serial = output.value("serial").toString().toUtf8();
    const auto x = output.value("x");
    const auto y = output.value("y");
    const auto validIdentity = [](const QByteArray& value) {
        return value.size() <= 512 && std::ranges::none_of(value, [](unsigned char ch) { return ch < 32 || ch == 127; });
    };
    const auto validPosition = [](const QJsonValue& position) {
        return position.isDouble() && position.toInt() == position.toDouble()
            && std::abs(position.toDouble()) <= CoordinateLimit;
    };
    if (!nameFormat.match(name).hasMatch() || !validIdentity(description) || !validIdentity(serial)
        || !validPosition(x) || !validPosition(y))
        return {};

    const QList<QByteArray> fields{name.toUtf8(), description.toHex(), serial.toHex(), mode.toUtf8(),
                                   QByteArray::number(x.toInt()), QByteArray::number(y.toInt())};
    return fields.join('\t');
}

bool prepareChanges(const QJsonArray& changes, const Outputs& baseline, Outputs& expected,
                    QList<QByteArray>& rows) {
    static const QRegularExpression modeFormat("^([1-9][0-9]{0,4})x([1-9][0-9]{0,4})@([0-9]{1,4}(?:\\.[0-9]{1,3})?)$");

    expected = baseline;
    Outputs changed;
    if (changes.size() > LayoutRows || !indexOutputs(changes, changed))
        return false;
    for (auto it = changed.cbegin(); it != changed.cend(); ++it) {
        const auto before = baseline.value(it.key());
        auto mode = it->value("mode").toString();
        if (mode.endsWith("Hz"))
            mode.chop(2);
        const auto parts = modeFormat.match(mode);
        const double refresh = parts.captured(3).toDouble();
        if (before.isEmpty() || before.value("disabled").toBool() || !sameIdentity(before, it.value())
            || !parts.hasMatch() || refresh <= 0)
            return false;

        const QSize pixels(parts.captured(1).toInt(), parts.captured(2).toInt());
        const auto available = MonitorLayout::availableModes(before);
        if (pixels.width() > 65535 || pixels.height() > 65535 || MonitorLayout::isMirrored(before)
            || !MonitorLayout::supportsScale(pixels, before.value("scale").toDouble())
            || std::ranges::none_of(available, [&](const MonitorLayout::Mode& supported) {
                return supported.pixels == pixels && supported.centihertz == qRound(refresh * 100);
            }))
            return false;

        auto target = before;
        target.insert("width", pixels.width());
        target.insert("height", pixels.height());
        target.insert("refreshRate", refresh);
        target.insert("x", it->value("x"));
        target.insert("y", it->value("y"));
        const auto row = layoutRow(target, mode);
        if (row.isEmpty())
            return false;
        expected.insert(it.key(), target);
        rows.append(row);
    }
    return !MonitorLayout::overlaps(expected.values());
}

QList<QByteArray> snapshotRows(const Outputs& expected, const QList<QByteArray>& changedRows) {
    // Saving only the edited display can overlap an unchanged display after the two swap connectors.
    auto rows = changedRows;
    QSet<QString> changedNames;
    for (const auto& row : changedRows)
        changedNames.insert(QString::fromUtf8(row.first(row.indexOf('\t'))));

    for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
        const auto& output = it.value();
        if (changedNames.contains(it.key()) || output.value("disabled").toBool() || MonitorLayout::isMirrored(output))
            continue;
        const auto mode = MonitorLayout::currentMode(output);
        const auto key = mode.key();
        // A custom current mode might depend on a modeline from the original configuration.
        if (mode.centihertz <= 0 || mode.centihertz >= 1000000 || mode.pixels.width() > 65535 || mode.pixels.height() > 65535
            || !MonitorLayout::supportsScale(mode.pixels, output.value("scale").toDouble())
            || !output.value("availableModes").toArray().contains(key + "Hz"))
            continue;
        const auto row = layoutRow(output, key);
        if (!row.isEmpty())
            rows.append(row);
    }
    return rows;
}

bool sameRowIdentity(const QList<QByteArray>& a, const QList<QByteArray>& b) {
    return a.at(1) == b.at(1) && a.at(2) == b.at(2);
}

bool mergeLayout(const FileState& previous, const QList<QByteArray>& changes, const Outputs& baseline,
                 QByteArray& merged) {
    QList<QByteArray> rows;
    if (previous.exists) {
        if (!previous.bytes.startsWith(LayoutHeader) || !previous.bytes.endsWith('\n'))
            return false;
        auto existing = previous.bytes.mid(LayoutHeader.size());
        existing.chop(1);
        if (!existing.isEmpty())
            rows = existing.split('\n');
    }
    for (const auto& row : rows) {
        if (row.count('\t') != 5)
            return false;
    }

    for (const auto& change : changes) {
        const auto fields = change.split('\t');
        const auto target = baseline.value(QString::fromUtf8(fields.first()));
        int identityCount = 0;
        for (const auto& output : baseline) {
            if (sameIdentity(output, target))
                ++identityCount;
        }
        const bool strongIdentity = !fields.at(1).isEmpty() && !fields.at(2).isEmpty() && identityCount == 1;
        const auto end = std::remove_if(rows.begin(), rows.end(), [&](const QByteArray& row) {
            const auto prior = row.split('\t');
            return sameRowIdentity(prior, fields) && (prior.first() == fields.first() || strongIdentity);
        });
        rows.erase(end, rows.end());
        rows.append(change);
    }
    merged = LayoutHeader + rows.join('\n') + '\n';
    return rows.size() <= LayoutRows && merged.size() <= LayoutLimit;
}

bool previewLayout(const QList<QByteArray>& rows, QDeadlineTimer deadline) {
    const auto payload = LayoutHeader + rows.join('\n') + '\n';
    // The fields are ASCII names, hexadecimal identities, numeric geometry and literal separators.
    const auto script = QString::fromLatin1("mbinder_desktop.preview([=[\n" + payload + "]=])");
    return hyprctl({"eval", script}, deadline) == "ok";
}

QByteArray readLine(QLocalSocket& socket, QDeadlineTimer deadline) {
    while (!deadline.hasExpired()) {
        if (socket.canReadLine()) {
            const auto line = socket.readLine(RequestLimit + 1);
            return line.endsWith('\n') ? line.trimmed() : QByteArray{};
        }
        if (socket.bytesAvailable() >= RequestLimit || socket.state() != QLocalSocket::ConnectedState)
            break;
        if (!socket.waitForReadyRead(deadline.remainingTime()) && !socket.canReadLine())
            break;
    }
    return {};
}

bool sendEvent(QLocalSocket& socket, const QString& event, bool kept = false, const QString& detail = {}) {
    if (socket.state() != QLocalSocket::ConnectedState)
        return false;
    const QJsonObject payload{{"event", event}, {"kept", kept}, {"message", detail}};
    const auto line = QJsonDocument(payload).toJson(QJsonDocument::Compact) + '\n';
    if (socket.write(line) != line.size())
        return false;
    QDeadlineTimer deadline(500);
    while (socket.bytesToWrite() > 0 && !deadline.hasExpired()) {
        if (!socket.waitForBytesWritten(deadline.remainingTime()))
            break;
    }
    return socket.bytesToWrite() == 0;
}

struct Transaction {
    QString directory = stateDirectory();
    QString profile;
    FileState initialProfile;
    LayoutState initialLayout;
    QByteArray savedLayout;
    Outputs baseline;
    Outputs expected;
    QList<QByteArray> changes;
    bool touchedSession = false;

    QString profilePath() const { return directory + "/aktiv"; }
    QString lockPath() const { return directory + "/lock"; }
    QString layoutPath() const { return directory + "/mbinder.desktop-" + profile + ".tsv"; }

    bool readLayouts(LayoutState& state, bool trackLegacy = false) const {
        state.legacy = {};
        return readFile(layoutPath(), state.canonical)
            && (profile != "work" || (state.canonical.exists && !trackLegacy)
                || readFile(directory + "/mbinder.desktop-arbeit.tsv", state.legacy));
    }

    QString stage() {
        const ProfileLock lock(lockPath());
        if (!lock.lock(150))
            return message("The monitor profile is currently being changed.");
        if (!readFile(profilePath(), initialProfile) || activeProfile(initialProfile) != profile
            || !matchesLayout(baseline, readOutputs()))
            return message("The displays or the active profile changed. Review the current layout and try again.");
        if (!readLayouts(initialLayout) || !mergeLayout(initialLayout.loaded(), snapshotRows(expected, changes), baseline, savedLayout))
            return message("The saved display layout could not be read.");
        const QDeadlineTimer deadline(4000);
        touchedSession = true;
        if (!previewLayout(changes, deadline) || !waitForLayout(expected, deadline))
            return message("Hyprland did not apply the requested display settings.");
        return {};
    }

    QString commit() {
        const ProfileLock lock(lockPath());
        if (!lock.lock(150))
            return message("The monitor profile is currently being changed.");

        FileState currentProfile;
        LayoutState currentLayout;
        if (!readFile(profilePath(), currentProfile) || currentProfile != initialProfile
            || !readLayouts(currentLayout) || currentLayout != initialLayout
            || !matchesLayout(expected, readOutputs()))
            return message("The displays or the active profile changed. The new settings were discarded.");

        const auto path = layoutPath();
        if (!saveLayout(path, savedLayout))
            return message("The display layout could not be saved.");
        const FileState committedFile{true, savedLayout};
        const LayoutState committedLayout{committedFile, initialLayout.legacy};
        if (reload() && waitForLayout(expected)
            && readFile(profilePath(), currentProfile) && currentProfile == initialProfile
            && readLayouts(currentLayout, !initialLayout.canonical.exists) && currentLayout == committedLayout) {
            touchedSession = false;
            return {};
        }

        FileState currentFile;
        if (!readFile(path, currentFile))
            return message("Hyprland rejected the saved settings and the previous layout file could not be restored.");
        if (currentFile != committedFile)
            return message("The displays or the active profile changed. The new settings were discarded.");
        const bool restored = initialLayout.canonical.exists ? saveLayout(path, initialLayout.canonical.bytes) : QFile::remove(path);
        if (!restored)
            return message("Hyprland rejected the saved settings and the previous layout file could not be restored.");
        return message("Hyprland did not apply the saved display settings. The previous layout was restored.");
    }

    bool rollback() {
        if (!touchedSession)
            return true;
        const ProfileLock lock(lockPath());
        if (!lock.lock(3000) || !reload())
            return false;
        FileState currentProfile;
        if (!readFile(profilePath(), currentProfile))
            return false;
        const auto actual = readOutputs();
        if (actual.isEmpty())
            return false;
        if (currentProfile != initialProfile || !sameTopology(baseline, actual))
            return true;
        return matchesLayout(baseline, actual) || waitForLayout(baseline);
    }
};

bool usableDisplay(const QJsonObject& display) {
    const auto name = display.value("name").toString();
    return !name.isEmpty() && name != "FALLBACK" && !name.startsWith("HEADLESS-")
        && !MonitorLayout::isMirrored(display);
}

bool visibleDisplay(const QJsonObject& display) {
    return usableDisplay(display) && !display.value("disabled").toBool()
        && display.value("dpmsStatus").toBool(true) && !MonitorLayout::currentMode(display).pixels.isEmpty();
}

bool hasVisibleDisplay(const Outputs& outputs) {
    return std::ranges::any_of(outputs, visibleDisplay);
}

QString matchedConnector(const QJsonObject& stored, const QJsonArray& rows, const Outputs& live) {
    const auto originalName = stored.value("name").toString();
    if (stored.value("serial").toString().isEmpty() || stored.value("description").toString().isEmpty()) {
        const auto output = live.value(originalName);
        return usableDisplay(output) && sameIdentity(output, stored) ? originalName : QString{};
    }
    const auto copies = std::ranges::count_if(rows, [&](const QJsonValue& value) {
        return sameIdentity(value.toObject(), stored);
    });
    QString match;
    for (auto it = live.cbegin(); it != live.cend(); ++it) {
        if (usableDisplay(it.value()) && sameIdentity(it.value(), stored)) {
            if (!match.isEmpty() || copies != 1)
                return {};
            match = it.key();
        }
    }
    return match;
}

Outputs matchedRows(const QJsonArray& rows, const Outputs& live) {
    Outputs result;
    QSet<QString> duplicates;
    for (const auto& value : rows) {
        auto row = value.toObject();
        const auto name = matchedConnector(row, rows, live);
        if (name.isEmpty() || duplicates.contains(name))
            continue;
        if (result.contains(name)) {
            duplicates.insert(name);
            result.remove(name);
            continue;
        }
        row.insert("mirrorOf", live.value(name).value("mirrorOf"));
        result.insert(name, row);
    }
    return result;
}

bool supportedMode(const QJsonObject& requested, const QJsonObject& live) {
    const auto mode = MonitorLayout::currentMode(requested);
    const double scale = requested.value("scale").toDouble();
    const auto transform = requested.value("transform").toInt(-1);
    return mode.centihertz > 0 && transform >= 0 && transform <= 7 && MonitorLayout::supportsScale(mode.pixels, scale)
        && std::ranges::any_of(MonitorLayout::availableModes(live), [&](const MonitorLayout::Mode& supported) {
            return supported.pixels == mode.pixels && supported.centihertz == mode.centihertz;
        });
}

bool updateProfileLayout(QJsonArray& rows, const Outputs& baseline, const QJsonArray& requested) {
    Outputs updated = baseline;
    Outputs changes;
    if (!indexOutputs(requested, changes))
        return false;
    for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
        const auto current = baseline.value(it.key());
        if (!usableDisplay(current) || !sameIdentity(current, it.value()))
            return false;
        auto output = current;
        for (const auto key : {"width", "height", "refreshRate", "x", "y", "scale", "transform", "disabled"}) {
            if (const auto value = it->value(key); !value.isUndefined())
                output.insert(key, value);
        }
        if (!output.value("disabled").toBool() && !supportedMode(output, current))
            return false;
        updated.insert(it.key(), output);
    }
    if (MonitorLayout::overlaps(updated.values()))
        return false;

    Outputs captured;
    for (auto it = updated.cbegin(); it != updated.cend(); ++it) {
        const auto& output = it.value();
        if (usableDisplay(output) && (output.value("disabled").toBool() || supportedMode(output, baseline.value(it.key()))))
            captured.insert(it.key(), output);
    }
    // Keep settings for displays that were absent or could not be identified unambiguously.
    QJsonArray merged;
    for (const auto& value : rows) {
        if (!captured.contains(matchedConnector(value.toObject(), rows, baseline)))
            merged.append(value);
    }
    for (const auto& output : std::as_const(captured)) {
        const bool duplicate = std::ranges::any_of(merged, [&](const QJsonValue& value) {
            const auto prior = value.toObject();
            return prior.value("name") == output.value("name") && sameIdentity(prior, output);
        });
        if (!duplicate)
            merged.append(output);
    }
    rows = merged;
    return true;
}

bool matchesProjection(const Outputs& baseline, const Outputs& expected, const Outputs& actual) {
    if (!sameConnected(baseline, actual) || !hasVisibleDisplay(actual) || MonitorLayout::overlaps(actual.values()))
        return false;
    for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
        const auto output = actual.value(it.key());
        if (it->value("disabled").toBool() != output.value("disabled").toBool()
            || (!it->value("disabled").toBool() && !matchingGeometry(it.value(), output)))
            return false;
    }
    return true;
}

Outputs waitForProjection(const Outputs& baseline, const Outputs& expected, QDeadlineTimer deadline) {
    do {
        const auto actual = readOutputs(deadline);
        if (matchesProjection(baseline, expected, actual))
            return actual;
        QThread::msleep(40);
    } while (!deadline.hasExpired());
    return {};
}

struct ManagedTransaction {
    QString active;
    QString target;
    QJsonArray changes;
    bool switching = false;
    bool deletePrevious = false;
    Outputs baseline;
    Outputs staged;
    FileState initialFile;
    Profiles::State candidate;
    QByteArray marker;
    QByteArray token;
    bool touchedSession = false;

    bool unchangedStore() const {
        FileState current;
        return readFile(Profiles::statePath(), current, ProfileStateLimit) && current == initialFile;
    }

    bool markerIsCurrent() const {
        FileState current;
        return readFile(Profiles::previewPath(), current, ProfileStateLimit + 256) && current.exists && current.bytes == marker;
    }

    QString stage() {
        Profiles::Lock lock;
        if (!lock.acquire())
            return message("The monitor profile is currently being changed.");
        if (!readFile(Profiles::statePath(), initialFile, ProfileStateLimit) || !Profiles::load(candidate))
            return message("The saved display layout could not be read.");
        if (active != candidate.active || !matchesLayout(baseline, readOutputs()))
            return message("The displays or the active profile changed. Review the current layout and try again.");

        auto selected = target.isEmpty() ? nullptr : Profiles::find(candidate, target);
        if ((!target.isEmpty() && !selected) || (deletePrevious && (active.isEmpty() || active == target)))
            return message("The proposed display settings are invalid.");
        auto& rows = selected ? selected->outputs : candidate.standard;
        if (!switching && !updateProfileLayout(rows, baseline, changes))
            return message("The proposed display settings are invalid.");
        const auto expected = matchedRows(rows, baseline);
        if (!target.isEmpty() && expected.isEmpty())
            return message("No usable displays match this profile.");
        auto projected = baseline;
        for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
            if (!it->value("disabled").toBool() && !supportedMode(it.value(), baseline.value(it.key())))
                return message("No usable displays match this profile.");
            projected[it.key()] = it.value();
        }
        const bool retainedDisplay = std::ranges::any_of(projected, [](const QJsonObject& output) {
            return usableDisplay(output) && !output.value("disabled").toBool();
        });
        if (!retainedDisplay)
            return message("At least one display must remain on.");

        candidate.active = target;
        if (deletePrevious)
            candidate.profiles.removeIf([&](const Profiles::Profile& profile) { return profile.id == active; });
        const auto instance = qgetenv("HYPRLAND_INSTANCE_SIGNATURE");
        const auto instanceFormat = QRegularExpression("^[A-Za-z0-9_-]{1,160}$");
        if (!instanceFormat.match(QString::fromLatin1(instance)).hasMatch())
            return message("The display preview could not be started.");
        token = QUuid::createUuid().toByteArray(QUuid::Id128);
        const auto expires = QByteArray::number(QDateTime::currentSecsSinceEpoch() + 30);
        const auto encoded = Profiles::encode(candidate);
        Profiles::State validated;
        if (encoded.isEmpty() || encoded.size() > ProfileStateLimit || !Profiles::decode(encoded, validated))
            return message("The proposed display settings are invalid.");
        marker = "mbinder.desktop preview 1\n" + instance + '\t' + expires + '\t' + token + '\n' + encoded;
        if (!saveLayout(Profiles::previewPath(), marker, true))
            return message("The display preview could not be started.");

        touchedSession = true;
        const QDeadlineTimer deadline(5700);
        if (!reload(deadline) || hyprctl({"repl", "mbinder_desktop.preview_token()"}, deadline) != token)
            return message("Hyprland did not apply the requested display settings.");
        staged = waitForProjection(baseline, expected, deadline);
        return staged.isEmpty() ? message("Hyprland did not apply the requested display settings.") : QString{};
    }

    bool stillStaged() const {
        return unchangedStore() && markerIsCurrent() && matchesProjection(staged, staged, readOutputs(QDeadlineTimer(700)));
    }

    QString commit() {
        Profiles::Lock lock;
        if (!lock.acquire())
            return message("The monitor profile is currently being changed.");
        if (!stillStaged())
            return message("The displays or the active profile changed. The new settings were discarded.");
        if (!Profiles::save(candidate))
            return message("The display layout could not be saved.");

        const FileState committed{true, Profiles::encode(candidate)};
        const auto path = Profiles::statePath();
        FileState current;
        if (QFile::remove(Profiles::previewPath()) && reload()
            && !waitForProjection(staged, staged, QDeadlineTimer(1500)).isEmpty()
            && readFile(path, current, ProfileStateLimit) && current == committed) {
            touchedSession = false;
            return {};
        }
        if (!readFile(path, current, ProfileStateLimit))
            return message("Hyprland rejected the saved settings and the previous layout file could not be restored.");
        if (current != committed)
            return message("The displays or the active profile changed. The new settings were discarded.");
        const bool restored = initialFile.exists ? saveLayout(path, initialFile.bytes, true) : QFile::remove(path);
        if (!restored)
            return message("Hyprland rejected the saved settings and the previous layout file could not be restored.");
        return message("Hyprland did not apply the saved display settings. The previous layout was restored.");
    }

    bool rollback() {
        if (!touchedSession)
            return true;
        Profiles::Lock lock;
        if (!lock.acquire(3000) || (markerIsCurrent() && !QFile::remove(Profiles::previewPath())) || !reload())
            return false;
        const auto actual = readOutputs();
        if (!hasVisibleDisplay(actual))
            return false;
        if (!unchangedStore() || !sameConnected(baseline, actual))
            return true;
        return matchesLayout(baseline, actual) || waitForLayout(baseline);
    }
};

template <typename Change>
int runTransaction(QLocalSocket& socket, Change& transaction, const std::function<bool()>& stillStaged = {}) {
    QString detail = transaction.stage();
    bool kept = false;
    if (detail.isEmpty() && sendEvent(socket, "ready")) {
        QDeadlineTimer deadline(ConfirmationMs);
        while (!deadline.hasExpired() && socket.state() == QLocalSocket::ConnectedState) {
            const auto interval = stillStaged ? qMin<qint64>(500, deadline.remainingTime()) : deadline.remainingTime();
            const auto command = readLine(socket, QDeadlineTimer(interval));
            if (!deadline.hasExpired() && command == "confirm") {
                detail = transaction.commit();
                kept = detail.isEmpty();
                break;
            }
            if (!command.isEmpty() || !stillStaged || socket.state() != QLocalSocket::ConnectedState)
                break;
            if (!deadline.hasExpired() && !stillStaged()) {
                detail = message("The displays or the active profile changed. The new settings were discarded.");
                break;
            }
        }
    }
    if (!kept && !transaction.rollback()) {
        if (!detail.isEmpty())
            detail += '\n';
        detail += message("The previous display settings could not be verified after reloading Hyprland.");
    }
    sendEvent(socket, "finished", kept, detail);
    return detail.isEmpty() ? 0 : 1;
}

} // namespace

Preview::Preview(QObject* parent) : QObject(parent) {
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    m_startTimer.setSingleShot(true);
    connect(&m_server, &QLocalServer::newConnection, this, &Preview::acceptWorker);
    connect(&m_startTimer, &QTimer::timeout, this, [this] {
        finish(false, message("The display preview could not be started."));
    });
}

bool Preview::start(const QString& profile, const QJsonArray& baseline, const QJsonArray& changes) {
    return startRequest({{"profile", profile}, {"baseline", baseline}, {"changes", changes}});
}

bool Preview::switchTo(const QString& active, const QString& target, const QJsonArray& baseline, bool deletePrevious) {
    return startRequest({{"profile", active}, {"baseline", baseline}, {"target", target}, {"deletePrevious", deletePrevious}});
}

bool Preview::startRequest(const QJsonObject& request) {
    if (m_active)
        return false;
    m_request = QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';
    const auto address = "mbinder-desktop-" + QUuid::createUuid().toString(QUuid::Id128);
    if (m_request.size() >= RequestLimit || !m_server.listen(address))
        return false;
    if (!QProcess::startDetached(QCoreApplication::applicationFilePath(), {"--preview-worker", m_server.fullServerName()})) {
        m_server.close();
        return false;
    }
    m_active = true;
    m_cancelRequested = false;
    m_startTimer.start(4000);
    return true;
}

void Preview::acceptWorker() {
    if (!m_active || m_socket)
        return;
    m_socket = m_server.nextPendingConnection();
    if (!m_socket)
        return;
    m_server.close();
    m_startTimer.stop();
    connect(m_socket, &QLocalSocket::readyRead, this, &Preview::readWorker);
    connect(m_socket, &QLocalSocket::disconnected, this, [this] {
        readWorker();
        if (m_active)
            finish(false, message("The connection to the display preview was lost."));
    });
    m_socket->write(m_request);
}

void Preview::readWorker() {
    while (m_socket && m_socket->canReadLine()) {
        const auto reply = QJsonDocument::fromJson(m_socket->readLine()).object();
        const auto event = reply.value("event").toString();
        if (event == "ready" && !m_cancelRequested)
            emit previewReady();
        if (event == "finished")
            finish(reply.value("kept").toBool(), reply.value("message").toString());
    }
}

void Preview::sendCommand(const QByteArray& command) {
    if (m_socket)
        m_socket->write(command + '\n');
}

void Preview::confirm() {
    if (!m_cancelRequested)
        sendCommand("confirm");
}

void Preview::cancel() {
    if (!m_active || m_cancelRequested)
        return;
    m_cancelRequested = true;
    if (m_socket)
        sendCommand("cancel");
    else
        finish(false, {});
}

void Preview::finish(bool kept, const QString& detail) {
    m_active = false;
    m_startTimer.stop();
    m_server.close();
    if (m_socket) {
        disconnect(m_socket, nullptr, this, nullptr);
        m_socket->close();
        m_socket->deleteLater();
        m_socket = nullptr;
    }
    emit finished(kept, detail);
}

int runPreviewWorker(const QString& socketName) {
    QLocalSocket socket;
    socket.connectToServer(socketName);
    if (!socket.waitForConnected(3000))
        return 1;

    const auto request = QJsonDocument::fromJson(readLine(socket, QDeadlineTimer(4000))).object();
    const auto active = request.value("profile").toString();
    const bool switching = request.value("target").isString();
    const bool legacy = !switching && (active == "home" || active == "work") && !QFileInfo::exists(Profiles::statePath());
    Outputs baseline;
    if (!request.value("profile").isString() || !indexOutputs(request.value("baseline").toArray(), baseline)) {
        sendEvent(socket, "finished", false, message("The proposed display settings are invalid."));
        return 1;
    }
    const auto directory = legacy ? stateDirectory() : Profiles::directory();
    if (!QDir().mkpath(directory)) {
        sendEvent(socket, "finished", false, message("The display profile directory could not be opened."));
        return 1;
    }
    const ProfileLock sessionLock(directory + "/mbinder.desktop-preview.lock");
    if (!sessionLock.lock()) {
        sendEvent(socket, "finished", false, message("Another display preview is already running."));
        return 1;
    }

    if (!legacy) {
        ManagedTransaction transaction;
        transaction.active = active;
        transaction.target = switching ? request.value("target").toString() : active;
        transaction.switching = switching;
        transaction.deletePrevious = request.value("deletePrevious").toBool();
        transaction.baseline = baseline;
        transaction.changes = request.value("changes").toArray();
        return runTransaction(socket, transaction, [&] { return transaction.stillStaged(); });
    }
    Transaction transaction;
    transaction.profile = active;
    transaction.baseline = baseline;
    if (!prepareChanges(request.value("changes").toArray(), transaction.baseline, transaction.expected, transaction.changes)) {
        sendEvent(socket, "finished", false, message("The proposed display settings are invalid."));
        return 1;
    }
    return runTransaction(socket, transaction);
}
