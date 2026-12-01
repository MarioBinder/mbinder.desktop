#include "preview.h"
#include "monitorlayout.h"

#include <QCoreApplication>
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
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace {

constexpr int ConfirmationMs = 15000;
constexpr qint64 RequestLimit = 256 * 1024;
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

bool readFile(const QString& path, FileState& result) {
    result = {};
    if (!QFileInfo::exists(path))
        return true;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    result.exists = true;
    result.bytes = file.read(RequestLimit + 1);
    return file.error() == QFile::NoError && result.bytes.size() <= RequestLimit;
}

QString activeProfile(const FileState& state) {
    auto content = state.bytes;
    while (content.endsWith('\n'))
        content.chop(1);
    if (content.isEmpty() || content == "home")
        return QStringLiteral("home");
    return content == "work" || content == "arbeit" ? QStringLiteral("work") : QString{};
}

bool saveLayout(const QString& path, const QByteArray& data) {
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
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

bool sameTopology(const Outputs& expected, const Outputs& actual) {
    if (expected.size() != actual.size())
        return false;
    for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
        const auto other = actual.value(it.key());
        if (other.isEmpty() || !sameIdentity(it.value(), other) || it->value("disabled") != other.value("disabled"))
            return false;
    }
    return true;
}

bool matchesLayout(const Outputs& expected, const Outputs& actual) {
    if (!sameTopology(expected, actual))
        return false;
    for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
        if (it->value("disabled").toBool())
            continue;
        const auto other = actual.value(it.key());
        // Hyprland advertises refresh rates with two decimals, but reports the current rate more precisely.
        if (it->value("width") != other.value("width") || it->value("height") != other.value("height")
            || it->value("x") != other.value("x") || it->value("y") != other.value("y")
            || it->value("transform") != other.value("transform") || it->value("mirrorOf") != other.value("mirrorOf")
            || std::abs(it->value("refreshRate").toDouble() - other.value("refreshRate").toDouble()) > 0.006
            || std::abs(it->value("scale").toDouble() - other.value("scale").toDouble()) > 0.001)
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

bool reload() {
    if (hyprctl({"reload"}) != "ok")
        return false;
    const auto errors = QJsonDocument::fromJson(hyprctl({"-j", "configerrors"}));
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
    if (m_active)
        return false;
    const QJsonObject request{{"profile", profile}, {"baseline", baseline}, {"changes", changes}};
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
    Transaction transaction;
    transaction.profile = request.value("profile").toString();
    if ((transaction.profile != "home" && transaction.profile != "work")
        || !indexOutputs(request.value("baseline").toArray(), transaction.baseline)
        || !prepareChanges(request.value("changes").toArray(), transaction.baseline, transaction.expected, transaction.changes)) {
        sendEvent(socket, "finished", false, message("The proposed display settings are invalid."));
        return 1;
    }

    if (!QDir().mkpath(transaction.directory)) {
        sendEvent(socket, "finished", false, message("The display profile directory could not be opened."));
        return 1;
    }
    const ProfileLock sessionLock(transaction.directory + "/mbinder.desktop-preview.lock");
    if (!sessionLock.lock()) {
        sendEvent(socket, "finished", false, message("Another display preview is already running."));
        return 1;
    }

    QString detail = transaction.stage();
    bool kept = false;
    if (detail.isEmpty()) {
        QDeadlineTimer deadline(ConfirmationMs);
        if (sendEvent(socket, "ready") && readLine(socket, deadline) == "confirm" && !deadline.hasExpired()) {
            detail = transaction.commit();
            kept = detail.isEmpty();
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
