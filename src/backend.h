#pragma once

#include "preview.h"

#include <QElapsedTimer>
#include <QFileSystemWatcher>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QLocalSocket>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QVariant>
#include <QVector>

class QQuickView;
class Theme;

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList monitors READ monitors NOTIFY monitorsChanged)
    Q_PROPERTY(QString profile READ profile NOTIFY profileChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY draftChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY draftChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY draftChanged)
    Q_PROPERTY(bool canApply READ canApply NOTIFY draftChanged)
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    Q_PROPERTY(QString phase READ phase NOTIFY phaseChanged)
    Q_PROPERTY(int secondsRemaining READ secondsRemaining NOTIFY secondsRemainingChanged)
    Q_PROPERTY(QString message READ message NOTIFY messageChanged)
    Q_PROPERTY(bool messageError READ messageError NOTIFY messageChanged)

public:
    explicit Backend(Theme &theme, QObject *parent = nullptr);
    ~Backend() override;

    QVariantList monitors() const;
    QString profile() const { return m_profile; }
    bool dirty() const { return !m_changes.isEmpty(); }
    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }
    bool canApply() const;
    bool available() const { return m_available; }
    QString phase() const { return m_phase; }
    int secondsRemaining() const { return m_secondsRemaining; }
    QString message() const { return m_message; }
    bool messageError() const { return m_messageError; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE QVariantMap snapPosition(const QString &name, int x, int y, int snapDistance) const;
    Q_INVOKABLE void moveMonitor(const QString &name, int x, int y, int snapDistance);
    Q_INVOKABLE void setResolution(const QString &name, const QString &resolution);
    Q_INVOKABLE void setMode(const QString &name, const QString &mode);
    Q_INVOKABLE void identify();
    Q_INVOKABLE void switchProfile(const QString &profile);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE void discard();
    Q_INVOKABLE void apply();
    Q_INVOKABLE void confirm();
    Q_INVOKABLE void revert();

signals:
    void monitorsChanged();
    void profileChanged();
    void draftChanged();
    void availableChanged();
    void phaseChanged();
    void secondsRemainingChanged();
    void messageChanged();

private:
    using Changes = QHash<QString, QJsonObject>;

    QJsonObject original(const QString &name) const;
    QJsonObject staged(const QString &name) const;
    QVector<QJsonObject> layout() const;
    void updateDraft(const QJsonObject &output);
    void resetDraft();
    void publishDraft();
    void setPhase(const QString &phase);
    void setMessage(const QString &message, bool error = false);
    void loadFailed(const QString &message);
    void readSnapshot();
    void reconnect();
    void onEvents();
    void externalChange();
    void queueRefresh();
    void finishPreview(bool kept, const QString &message);
    void clearIdentification();
    static QString activeProfile();

    Theme &m_theme;
    Preview m_preview;
    QJsonArray m_live;
    Changes m_changes;
    QVector<Changes> m_undo, m_redo;
    QString m_profile, m_hyprctl;
    QString m_phase = QStringLiteral("idle");
    QString m_message;
    bool m_messageError = false, m_available = false, m_previewInvalidated = false;
    bool m_queuedRefresh = false;
    int m_secondsRemaining = 15;
    QProcess m_probe, m_switch;
    QLocalSocket m_events;
    QByteArray m_eventBuffer;
    QTimer m_probeTimeout, m_switchTimeout, m_refreshDelay, m_reconnectDelay, m_countdown;
    QElapsedTimer m_previewClock;
    QFileSystemWatcher m_profileWatcher;
    QList<QPointer<QQuickView>> m_identifiers;
    QTimer m_identificationTimeout;
};
