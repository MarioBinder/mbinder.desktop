#include "profiles.h"
#include "monitorlayout.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QThread>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace Profiles {
namespace {

constexpr qsizetype MaxSize = 4 * 1024 * 1024;
constexpr auto Header = "mbinder.desktop profiles 1";

QString errorText(const char *text) {
    return QCoreApplication::translate("Profiles", text);
}

bool setError(QString *error, const char *text) {
    if (error)
        *error = errorText(text);
    return false;
}

bool validId(const QByteArray &id) {
    static const QRegularExpression pattern("^[a-z0-9][a-z0-9-]{0,63}$");
    return pattern.match(QString::fromLatin1(id)).hasMatch();
}

bool unhex(const QByteArray &encoded, QString &value) {
    if (encoded.size() > 1024 || encoded.size() % 2 != 0)
        return false;
    const auto decoded = QByteArray::fromHex(encoded);
    if (decoded.toHex() != encoded.toLower())
        return false;
    value = QString::fromUtf8(decoded);
    return value.toUtf8() == decoded && std::ranges::none_of(value, [](QChar character) {
        return character.isNull() || character.category() == QChar::Other_Control;
    });
}

bool parseMode(const QByteArray &encoded, int &width, int &height, double &rate) {
    static const QRegularExpression pattern("^([1-9][0-9]{0,4})x([1-9][0-9]{0,4})@([0-9]{1,4}(?:\\.[0-9]{1,3})?)$");
    const auto match = pattern.match(QString::fromLatin1(encoded));
    if (!match.hasMatch())
        return false;
    width = match.captured(1).toInt();
    height = match.captured(2).toInt();
    rate = match.captured(3).toDouble();
    return width <= 65535 && height <= 65535 && rate > 0;
}

bool parseOutput(const QList<QByteArray> &fields, QJsonObject &output) {
    if (fields.size() != 13)
        return false;
    static const QRegularExpression connector("^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$");
    const auto name = QString::fromLatin1(fields[2]);
    QString description, serial, model;
    if (!connector.match(name).hasMatch() || !unhex(fields[3], description)
        || !unhex(fields[4], serial) || !unhex(fields[5], model))
        return false;
    const bool disabled = fields[11] == "0";
    if (!disabled && fields[11] != "1")
        return false;
    int width = 0, height = 0;
    double rate = 0;
    if ((!fields[6].isEmpty() || !disabled) && !parseMode(fields[6], width, height, rate))
        return false;
    bool xValid, yValid, scaleValid, transformValid;
    const int x = fields[7].toInt(&xValid);
    const int y = fields[8].toInt(&yValid);
    const double scale = fields[9].toDouble(&scaleValid);
    const int transform = fields[10].toInt(&transformValid);
    if (!xValid || !yValid || x < -10000000 || x > 10000000 || y < -10000000 || y > 10000000
        || !scaleValid || !std::isfinite(scale) || scale < 0.1 || scale > 20
        || !transformValid || transform < 0 || transform > 7)
        return false;
    QJsonArray modes;
    if (!fields[12].isEmpty()) {
        const auto entries = fields[12].split(',');
        if (entries.size() > 256)
            return false;
        for (const auto &entry : entries) {
            int modeWidth, modeHeight;
            double modeRate;
            if (!entry.endsWith("Hz") || !parseMode(entry.chopped(2), modeWidth, modeHeight, modeRate))
                return false;
            modes.append(QString::fromLatin1(entry));
        }
    }
    output = {{"name", name}, {"description", description}, {"serial", serial}, {"model", model},
              {"width", width}, {"height", height}, {"refreshRate", rate}, {"x", x}, {"y", y},
              {"scale", scale}, {"transform", transform}, {"disabled", disabled}, {"availableModes", modes}};
    return true;
}

QByteArray field(const QJsonObject &output, const char *key) {
    return output.value(key).toString().toUtf8().toHex();
}

void encodeOutputs(QByteArray &data, const QString &id, const QJsonArray &outputs) {
    for (const auto &value : outputs) {
        const auto output = value.toObject();
        const auto mode = MonitorLayout::currentMode(output);
        QList<QByteArray> modes;
        for (const auto &available : output.value("availableModes").toArray()) {
            const auto entry = available.toString().toLatin1();
            int width, height;
            double rate;
            if (entry.endsWith("Hz") && parseMode(entry.chopped(2), width, height, rate) && !modes.contains(entry))
                modes.append(entry);
        }
        const QList<QByteArray> fields{"output", id.toLatin1(), output.value("name").toString().toLatin1(),
            field(output, "description"), field(output, "serial"), field(output, "model"),
            mode.pixels.isEmpty() || mode.centihertz <= 0 ? QByteArray() : mode.key().toLatin1(),
            QByteArray::number(output.value("x").toInt()), QByteArray::number(output.value("y").toInt()),
            QByteArray::number(qMax(0.1, output.value("scale").toDouble(1)), 'g', 8),
            QByteArray::number(output.value("transform").toInt()), output.value("disabled").toBool() ? "0" : "1",
            modes.join(',')};
        data += fields.join('\t') + '\n';
    }
}

}

QString directory() {
    const auto state = qEnvironmentVariable("XDG_STATE_HOME");
    return QDir(state.isEmpty() ? QDir::homePath() + "/.local/state" : state).filePath("mbinder.desktop");
}

QString statePath() { return directory() + "/profiles.tsv"; }
QString lockPath() { return directory() + "/lock"; }
QString previewPath() { return directory() + "/preview.tsv"; }

const Profile *find(const State &state, const QString &id) {
    const auto position = std::ranges::find_if(state.profiles, [&](const Profile &profile) { return profile.id == id; });
    return position == state.profiles.end() ? nullptr : &*position;
}

Profile *find(State &state, const QString &id) {
    const auto position = std::ranges::find_if(state.profiles, [&](const Profile &profile) { return profile.id == id; });
    return position == state.profiles.end() ? nullptr : &*position;
}

QByteArray encode(const State &state) {
    QByteArray data = QByteArray(Header) + '\n' + "active\t" + state.active.toLatin1() + '\n';
    for (const auto &profile : state.profiles)
        data += "profile\t" + profile.id.toLatin1() + '\t' + profile.name.toUtf8().toHex() + '\n';
    encodeOutputs(data, {}, state.standard);
    for (const auto &profile : state.profiles)
        encodeOutputs(data, profile.id, profile.outputs);
    return data;
}

bool decode(const QByteArray &data, State &state, QString *error) {
    State parsed;
    if (data.size() > MaxSize || !data.endsWith('\n'))
        return setError(error, "Die Profildatei ist ungültig.");
    const auto lines = data.chopped(1).split('\n');
    if (lines.size() < 2 || lines[0] != Header)
        return setError(error, "Die Profildatei ist ungültig.");
    const auto active = lines[1].split('\t');
    if (active.size() != 2 || active[0] != "active" || (!active[1].isEmpty() && !validId(active[1])))
        return setError(error, "Die Profildatei ist ungültig.");
    parsed.active = QString::fromLatin1(active[1]);
    QSet<QString> names;
    QSet<QByteArray> identities;
    for (qsizetype i = 2; i < lines.size(); ++i) {
        const auto fields = lines[i].split('\t');
        if (fields[0] == "profile" && fields.size() == 3 && validId(fields[1])) {
            QString name;
            if (!unhex(fields[2], name) || name.isEmpty() || name.size() > 80 || name != name.trimmed())
                return setError(error, "Ein Profilname ist ungültig.");
            const QString id = QString::fromLatin1(fields[1]);
            if (names.contains(name.toCaseFolded()))
                return setError(error, "Ein Profil mit diesem Namen ist bereits vorhanden.");
            if (find(parsed, id))
                return setError(error, "Die Profildatei enthält eine doppelte Profilkennung.");
            names.insert(name.toCaseFolded());
            parsed.profiles.append(Profile{id, name, {}});
        } else if (fields[0] == "output") {
            QJsonObject output;
            if (!parseOutput(fields, output))
                return setError(error, "Die Profildatei enthält ungültige Monitorwerte.");
            const auto identity = fields.sliced(1, 4).join('\t');
            if (identities.contains(identity))
                return setError(error, "Die Profildatei enthält einen doppelten Monitor.");
            identities.insert(identity);
            if (fields[1].isEmpty())
                parsed.standard.append(output);
            else if (auto *profile = find(parsed, QString::fromLatin1(fields[1])))
                profile->outputs.append(output);
            else
                return setError(error, "Ein Monitor verweist auf ein unbekanntes Profil.");
        } else {
            return setError(error, "Die Profildatei ist ungültig.");
        }
    }
    if (!parsed.active.isEmpty() && !find(parsed, parsed.active))
        return setError(error, "Das aktive Profil fehlt in der Profildatei.");
    state = std::move(parsed);
    return true;
}

bool load(State &state, QString *error) {
    QFile file(statePath());
    if (!QFileInfo::exists(file.fileName())) {
        state = {};
        return true;
    }
    if (!file.open(QIODevice::ReadOnly))
        return setError(error, "Die Profildatei konnte nicht gelesen werden.");
    const auto data = file.read(MaxSize + 1);
    if (file.error() != QFileDevice::NoError)
        return setError(error, "Die Profildatei konnte nicht gelesen werden.");
    return decode(data, state, error);
}

bool save(const State &state, QString *error) {
    const auto data = encode(state);
    State validated;
    if (!decode(data, validated, error))
        return false;
    QSaveFile file(statePath());
    if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
        || file.write(data) != data.size() || !file.commit())
        return setError(error, "Die Profildatei konnte nicht gespeichert werden.");
    return true;
}

Lock::Lock() {
    if (QDir().mkpath(directory()))
        m_fd = ::open(QFile::encodeName(lockPath()).constData(), O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_WRONLY, 0600);
}

Lock::~Lock() {
    if (m_fd >= 0)
        ::close(m_fd);
}

bool Lock::acquire(int milliseconds) {
    if (m_fd < 0)
        return false;
    QDeadlineTimer deadline(milliseconds);
    while (::flock(m_fd, LOCK_EX | LOCK_NB) != 0) {
        if ((errno != EINTR && errno != EWOULDBLOCK) || deadline.hasExpired())
            return false;
        QThread::msleep(20);
    }
    return true;
}

}
