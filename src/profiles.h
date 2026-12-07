#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QList>
#include <QString>

namespace Profiles {

struct Profile {
    QString id, name;
    QJsonArray outputs;
};

struct State {
    QString active;
    QJsonArray standard;
    QList<Profile> profiles;
};

QString directory();
QString statePath();
QString lockPath();
QString previewPath();
bool load(State &state, QString *error = nullptr);
bool save(const State &state, QString *error = nullptr);
QByteArray encode(const State &state);
bool decode(const QByteArray &data, State &state, QString *error = nullptr);
Profile *find(State &state, const QString &id);
const Profile *find(const State &state, const QString &id);

class Lock {
public:
    Lock();
    ~Lock();
    Lock(const Lock &) = delete;
    Lock &operator=(const Lock &) = delete;
    bool acquire(int milliseconds = 150);

private:
    int m_fd = -1;
};

}
