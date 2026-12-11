#pragma once

#include <QByteArray>
#include <QMutex>
#include <QString>
#include <QThread>

#include <atomic>

class WebSocket final : public QThread {
    Q_OBJECT

  public:
    WebSocket(QByteArray url, QList<QByteArray> headers, QObject *parent);
    ~WebSocket() override;

    bool ready() const { return wakeFd >= 0; }
    bool send(QByteArray message, bool binary);
    void disconnectSocket();

  signals:
    void opened();
    void message(const QString &kind, const QString &preview);
    void closed(const QString &error);

  protected:
    void run() override;

  private:
    void wake() const;
    QString exchange(void *handle);

    const QByteArray url;
    const QList<QByteArray> headers;
    const int wakeFd;
    std::atomic_bool stopping{false};
    QMutex outgoingMutex;
    QList<QPair<QByteArray, bool>> outgoing;
};
