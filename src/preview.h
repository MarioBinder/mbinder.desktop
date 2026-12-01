#pragma once

#include <QJsonArray>
#include <QLocalServer>
#include <QObject>
#include <QTimer>

class Preview : public QObject {
    Q_OBJECT

public:
    explicit Preview(QObject* parent = nullptr);
    bool start(const QString& profile, const QJsonArray& baseline, const QJsonArray& changes);
    void confirm();
    void cancel();

signals:
    void previewReady();
    void finished(bool kept, const QString& message);

private:
    void acceptWorker();
    void readWorker();
    void sendCommand(const QByteArray& command);
    void finish(bool kept, const QString& message);

    QLocalServer m_server;
    QLocalSocket* m_socket = nullptr;
    QTimer m_startTimer;
    QByteArray m_request;
    bool m_active = false;
    bool m_cancelRequested = false;
};

int runPreviewWorker(const QString& socketName);
