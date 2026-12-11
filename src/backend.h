#pragma once
#include <memory>
#include <QHash>
#include <QJsonArray>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QThreadPool>
#include <QUrl>

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList collections READ collections NOTIFY collectionsChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QStringList activeRequests READ activeRequests NOTIFY busyChanged)
    Q_PROPERTY(QString issue READ issue NOTIFY issueChanged)
  public:
    explicit Backend(QString folder = {}, std::unique_ptr<QNetworkAccessManager> transport = {});
    QVariantList collections() const { return groups.toVariantList(); }
    bool busy() const { return !active.isEmpty(); }
    QStringList activeRequests() const { return active.keys(); }
    QString issue() const { return message; }
    Q_INVOKABLE QString newId() const;
    Q_INVOKABLE bool addCollection(QString name);
    Q_INVOKABLE bool renameCollection(const QString &id, QString name);
    Q_INVOKABLE bool addFolder(QString parentId, QString name);
    Q_INVOKABLE bool saveRequest(QString group, QVariantMap draft);
    Q_INVOKABLE bool renameRequest(const QString &groupId, const QString &requestId, QString name);
    Q_INVOKABLE bool moveRequest(const QString &sourceId, const QString &requestId, const QString &destinationId);
    Q_INVOKABLE QString displayUrl(const QVariantMap &draft) const;
    Q_INVOKABLE QVariantList queryParameters(const QString &url) const;
    Q_INVOKABLE QString replaceQuery(const QString &url, const QVariantList &rows) const;
    Q_INVOKABLE bool importCollection(QUrl source);
    Q_INVOKABLE bool exportCollection(QString group, QUrl destination);
    Q_INVOKABLE QVariantMap loadWorkspace() const;
    Q_INVOKABLE void saveWorkspace(QVariantMap workspace, bool flush);
    Q_INVOKABLE bool send(QVariantMap draft, const QString &tabId = {});
    Q_INVOKABLE void cancel(const QString &tabId = {});
    Q_INVOKABLE QString localPath(QUrl file) const { return file.toLocalFile(); }
  signals:
    void collectionsChanged();
    void busyChanged();
    void issueChanged();
    void received(QVariantMap result);

  private:
    bool fail(QString reason);
    bool commit(QJsonArray next);
    QString filename, workspaceFile, message;
    QByteArray stored;
    QJsonArray groups;
    std::unique_ptr<QNetworkAccessManager> network;
    QHash<QString, QNetworkReply *> active;
    QThreadPool workspaceWriter;
};
