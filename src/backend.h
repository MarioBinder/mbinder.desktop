#pragma once

#include "preview.h"
#include "profiles.h"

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
#include <functional>

class QQuickView;
class Theme;

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList monitors READ monitors NOTIFY monitorsChanged)
    Q_PROPERTY(QString profile READ profile NOTIFY profileChanged)
    Q_PROPERTY(QString profileName READ profileName NOTIFY profileChanged)
    Q_PROPERTY(QVariantList profiles READ profiles NOTIFY profilesChanged)
    Q_PROPERTY(QString editingProfile READ editingProfile NOTIFY editorChanged)
    Q_PROPERTY(QString editingName READ editingName NOTIFY editorChanged)
    Q_PROPERTY(QString targetProfileName READ targetProfileName NOTIFY targetChanged)
    Q_PROPERTY(QStringList missingMonitors READ missingMonitors NOTIFY targetChanged)
    Q_PROPERTY(QStringList ambiguousMonitors READ ambiguousMonitors NOTIFY targetChanged)
    Q_PROPERTY(bool legacyAvailable READ legacyAvailable NOTIFY profilesChanged)
    Q_PROPERTY(QString legacyImportSummary READ legacyImportSummary NOTIFY legacySummaryChanged)
    Q_PROPERTY(bool legacyImportReady READ legacyImportReady NOTIFY legacySummaryChanged)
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
    QString profile() const { return m_profiles.active; }
    QString profileName() const { return label(profile()); }
    QVariantList profiles() const;
    QString editingProfile() const { return m_editor; }
    QString editingName() const { return m_editor.isEmpty() ? QString() : label(m_editor); }
    QString targetProfileName() const { return m_switching ? label(m_target) : QString(); }
    QStringList missingMonitors() const { return m_missingMonitors; }
    QStringList ambiguousMonitors() const { return m_ambiguousMonitors; }
    bool legacyAvailable() const;
    QString legacyImportSummary() const { return m_legacySummary; }
    bool legacyImportReady() const { return m_legacyReady; }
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
    Q_INVOKABLE bool switchProfile(const QString &profile);
    Q_INVOKABLE bool createProfile(const QString &name);
    Q_INVOKABLE bool renameProfile(const QString &id, const QString &name);
    Q_INVOKABLE bool duplicateProfile(const QString &id, const QString &name);
    Q_INVOKABLE bool deleteProfile(const QString &id);
    Q_INVOKABLE bool editProfile(const QString &id);
    Q_INVOKABLE bool closeEditor();
    Q_INVOKABLE bool saveProfile();
    Q_INVOKABLE void inspectLegacy();
    Q_INVOKABLE bool importLegacy();
    void requestNextProfile() { m_nextRequested = true; }
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE void discard();
    Q_INVOKABLE void apply();
    Q_INVOKABLE void confirm();
    Q_INVOKABLE void revert();

signals:
    void monitorsChanged();
    void profileChanged();
    void profilesChanged();
    void editorChanged();
    void targetChanged();
    void legacySummaryChanged();
    void draftChanged();
    void availableChanged();
    void phaseChanged();
    void secondsRemainingChanged();
    void messageChanged();

private:
    using Changes = QHash<QString, QJsonObject>;

    QJsonObject original(const QString &name) const;
    QJsonObject staged(const QString &name) const;
    QJsonArray sourceOutputs() const;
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
    void queueRefresh();
    void finishPreview(bool kept, const QString &message);
    void clearIdentification();
    QString label(const QString &id) const;
    bool loadProfiles();
    bool changeProfiles(const std::function<bool(Profiles::State &, QString &)> &change);
    bool beginSwitch(const QString &id, const QString &removeId = {});
    bool startImport(bool dryRun);
    void finishImport(bool success, const QString &output);
    void nextProfile();

    Theme &m_theme;
    Preview m_preview;
    Profiles::State m_profiles;
    QJsonArray m_live, m_editorOutputs;
    Changes m_changes;
    QVector<Changes> m_undo, m_redo;
    QString m_editor, m_target, m_hyprctl, m_legacySummary;
    QStringList m_missingMonitors, m_ambiguousMonitors;
    QString m_phase = QStringLiteral("idle");
    QString m_message;
    bool m_messageError = false, m_available = false, m_storeReadable = true;
    bool m_queuedRefresh = false, m_switching = false, m_nextRequested = false;
    bool m_legacyDryRun = false, m_legacyReady = false;
    int m_secondsRemaining = 15;
    QProcess m_probe, m_import;
    QLocalSocket m_events;
    QByteArray m_eventBuffer;
    QTimer m_probeTimeout, m_importTimeout, m_refreshDelay, m_reconnectDelay, m_countdown;
    QElapsedTimer m_previewClock;
    QFileSystemWatcher m_profileWatcher;
    QList<QPointer<QQuickView>> m_identifiers;
    QTimer m_identificationTimeout;
};
