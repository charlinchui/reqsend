#include "backend.h"
#include "websocket.h"
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

namespace {
const QRegularExpression token("^[!#$%&'*+.^_`|~0-9A-Za-z-]+$");
constexpr qsizetype previewLimit = 1024 * 1024;

QString uid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
QJsonObject group(const QString &name) {
    return {{"id", uid()}, {"name", name}, {"requests", QJsonArray()}, {"folders", QJsonArray()}};
}

template <typename Update> bool updateGroup(QJsonArray &groups, const QString &id, const Update &update) {
    for (qsizetype i = 0; i < groups.size(); ++i) {
        auto entry = groups[i].toObject();
        if (entry["id"].toString() == id) {
            update(entry);
            groups[i] = entry;
            return true;
        }
        auto folders = entry["folders"].toArray();
        if (updateGroup(folders, id, update)) {
            entry["folders"] = folders;
            groups[i] = entry;
            return true;
        }
    }
    return false;
}
int locate(const QJsonArray &items, const QString &id) {
    for (int i = 0; i < items.size(); ++i)
        if (items[i].toObject()["id"].toString() == id)
            return i;
    return -1;
}
QString str(const QJsonObject &obj, const char *key) { return obj.value(key).toString(); }
QByteArray pairs(QJsonArray rows) {
    QByteArrayList parts;
    for (const auto &row : rows) {
        const auto obj = row.toObject();
        parts << QUrl::toPercentEncoding(str(obj, "key")) + '=' + QUrl::toPercentEncoding(str(obj, "value"));
    }
    return parts.join('&');
}
QString appendQuery(QString url, const QString &extra) {
    if (extra.isEmpty())
        return url;
    const auto hash = url.indexOf('#');
    const auto fragment = hash < 0 ? QString() : url.mid(hash);
    if (hash >= 0)
        url.truncate(hash);
    const auto query = url.indexOf('?');
    if (query < 0)
        url += '?';
    else if (query + 1 < url.size() && !url.endsWith('&'))
        url += '&';
    return url + extra + fragment;
}
QString displayAddress(const QJsonObject &d) {
    return appendQuery(str(d, "url"), QString::fromUtf8(pairs(d["params"].toArray())));
}
QByteArray address(const QJsonObject &d) {
    const QUrl url(displayAddress(d).trimmed());
    return url.toEncoded(QUrl::RemoveFragment);
}
QString contentType(QString mode) {
    if (mode == "JSON")
        return "application/json";
    if (mode == "Text")
        return "text/plain";
    if (mode == "Form")
        return "application/x-www-form-urlencoded";
    if (mode == "File")
        return "application/octet-stream";
    return {};
}
QJsonArray headers(const QJsonObject &d) {
    auto result = d["headers"].toArray();
    const auto type = contentType(str(d, "mode"));
    for (const auto &h : result)
        if (!str(h.toObject(), "key").compare("Content-Type", Qt::CaseInsensitive))
            return result;
    if (!type.isEmpty())
        result.append(QJsonObject{{"key", "Content-Type"}, {"value", type}});
    return result;
}
QJsonObject postman(const QJsonObject &d) {
    QJsonObject request{
        {"method", d["method"]}, {"url", QString::fromUtf8(address(d))}, {"header", headers(d)}};
    const auto mode = str(d, "mode");
    QJsonObject body;
    if (mode == "Form")
        body = {{"mode", "urlencoded"}, {"urlencoded", d["form"]}};
    else if (mode == "Multipart") {
        QJsonArray rows;
        for (auto r : d["multipart"].toArray()) {
            auto row = r.toObject();
            if (row["type"] == "file")
                row["src"] = row.take("value");
            rows.append(row);
        }
        body = {{"mode", "formdata"}, {"formdata", rows}};
    } else if (mode == "File")
        body = {{"mode", "file"}, {"file", QJsonObject{{"src", d["file"]}}}};
    else if (mode == "Text" || mode == "JSON")
        body = {
            {"mode", "raw"},
            {"raw", d["body"]},
            {"options", QJsonObject{{"raw", QJsonObject{{"language", mode == "JSON" ? "json" : "text"}}}}}};
    if (!body.isEmpty())
        request["body"] = body;
    return {{"name", d["name"]}, {"request", request}};
}
QJsonArray exportItems(const QJsonObject &collection) {
    QJsonArray items;
    for (const auto &request : collection["requests"].toArray())
        items.append(postman(request.toObject()));
    for (const auto &folder : collection["folders"].toArray()) {
        auto child = folder.toObject();
        items.append(QJsonObject{{"name", child["name"]}, {"item", exportItems(child)}});
    }
    return items;
}

QJsonArray importRows(const QJsonArray &rows) {
    QJsonArray result;
    for (const auto &value : rows) {
        const auto row = value.toObject();
        if (!row["disabled"].toBool() && row["key"].isString())
            result.append(QJsonObject{{"key", row["key"]}, {"value", row["value"].toString()}});
    }
    return result;
}

QString urlPart(const QJsonValue &value, const QString &separator) {
    if (value.isString())
        return value.toString();
    QStringList segments;
    for (const auto &segment : value.toArray())
        segments << segment.toString();
    return segments.join(separator);
}

bool importRequest(const QJsonValue &source, QJsonObject &draft) {
    const auto request = source.isString() ? QJsonObject{{"url", source}} : source.toObject();
    const auto url = request["url"];
    if (!url.isString() && !url.isObject())
        return false;
    const auto details = url.toObject();
    QString raw = url.isString() ? url.toString() : details["raw"].toString();
    const auto query = details["query"].toArray();
    if (raw.isEmpty() && url.isObject()) {
        raw = str(details, "protocol");
        if (!raw.isEmpty())
            raw += "://";
        raw += urlPart(details["host"], ".");
        if (!str(details, "port").isEmpty())
            raw += ":" + str(details, "port");
        const auto path = urlPart(details["path"], "/");
        if (!path.isEmpty())
            raw += "/" + path;
    }
    if (!query.isEmpty()) {
        raw = raw.left(raw.indexOf('?') < 0 ? raw.size() : raw.indexOf('?'));
        draft["params"] = importRows(query);
    }
    draft["method"] = request["method"].toString("GET");
    draft["url"] = raw;
    const auto requestHeaders = request["header"];
    if (requestHeaders.isString()) {
        QJsonArray rows;
        for (const auto &line : requestHeaders.toString().split('\n')) {
            const auto colon = line.indexOf(':');
            if (colon > 0)
                rows.append(QJsonObject{{"key", line.left(colon).trimmed()},
                                        {"value", line.mid(colon + 1).trimmed()}});
        }
        draft["headers"] = rows;
    } else {
        draft["headers"] = importRows(requestHeaders.toArray());
    }
    draft["mode"] = "None";
    const auto body = request["body"].toObject();
    const auto mode = str(body, "mode");
    if (body["disabled"].toBool() || mode.isEmpty())
        return true;
    if (mode == "raw") {
        const auto rawOptions = body["options"].toObject()["raw"].toObject();
        draft["mode"] = rawOptions["language"] == "json" ? "JSON" : "Text";
        draft["body"] = body["raw"].toString();
    } else if (mode == "urlencoded") {
        draft["mode"] = "Form";
        draft["form"] = importRows(body["urlencoded"].toArray());
    } else if (mode == "formdata") {
        QJsonArray rows;
        for (const auto &value : body["formdata"].toArray()) {
            const auto row = value.toObject();
            if (row["disabled"].toBool() || !row["key"].isString())
                continue;
            if (row["type"] == "file") {
                const auto source = row["src"];
                const auto paths = source.isArray() ? source.toArray() : QJsonArray{source};
                for (const auto &path : paths)
                    rows.append(
                        QJsonObject{{"key", row["key"]}, {"type", "file"}, {"value", path.toString()}});
            } else {
                rows.append(
                    QJsonObject{{"key", row["key"]}, {"type", "text"}, {"value", row["value"].toString()}});
            }
        }
        draft["mode"] = "Multipart";
        draft["multipart"] = rows;
    } else if (mode == "file") {
        const auto file = body["file"].toObject();
        if (file["content"].isString())
            return false;
        draft["mode"] = "File";
        draft["file"] = file["src"].toString();
    } else {
        return false;
    }
    return true;
}

bool importItems(const QJsonArray &items, QJsonObject &collection) {
    QJsonArray folders, requests;
    for (const auto &value : items) {
        const auto item = value.toObject();
        const auto name = str(item, "name").trimmed();
        if (name.isEmpty())
            return false;
        if (item["item"].isArray()) {
            auto folder = group(name);
            if (!importItems(item["item"].toArray(), folder))
                return false;
            folders.append(folder);
        } else {
            QJsonObject request{{"id", uid()}, {"name", name}};
            if (!importRequest(item["request"], request))
                return false;
            requests.append(request);
        }
    }
    collection["folders"] = folders;
    collection["requests"] = requests;
    return true;
}

bool writeJson(const QString &path, const QByteArray &bytes, QString &error) {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFile::ReadOwner | QFile::WriteOwner) ||
        file.write(bytes) != bytes.size() || !file.commit()) {
        error = file.errorString();
        return false;
    }
    return true;
}
} // namespace

Backend::Backend(QString folder, std::unique_ptr<QNetworkAccessManager> transport)
    : network(transport ? std::move(transport) : std::make_unique<QNetworkAccessManager>()) {
    if (folder.isEmpty())
        folder = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    filename = QDir(folder).filePath("collections.json");
    workspaceFile = QDir(folder).filePath("workspace.json");
    workspaceWriter.setMaxThreadCount(1);
    QFile file(filename);
    if (!file.exists()) {
        groups.append(group(tr("My collection")));
        return;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        fail(file.errorString());
        return;
    }
    stored = file.readAll();
    const auto doc = QJsonDocument::fromJson(stored);
    if (!doc.isArray()) {
        fail(tr("Could not read the collection library."));
        return;
    }
    groups = doc.array();
}
Backend::~Backend() {
    // Wake every connection before waiting for its worker to finish.
    for (auto *socket : sockets)
        socket->disconnectSocket();
    for (auto *socket : sockets)
        socket->wait();
}

bool Backend::fail(QString reason) {
    message = reason;
    emit issueChanged();
    return false;
}
bool Backend::commit(QJsonArray next) {
    if (!QDir().mkpath(QFileInfo(filename).absolutePath()))
        return fail(tr("Could not create the library folder."));
    QLockFile lock(filename + ".lock");
    if (!lock.tryLock(0))
        return fail(tr("The library is busy. Try again."));
    QFile current(filename);
    if (current.exists() && (!current.open(QIODevice::ReadOnly) || current.readAll() != stored ||
                             !QJsonDocument::fromJson(stored).isArray()))
        return fail(tr("The library changed or is unreadable. Reopen Reqsend before saving."));
    auto bytes = QJsonDocument(next).toJson();
    QString error;
    if (!writeJson(filename, bytes, error))
        return fail(error);
    stored = bytes;
    groups = next;
    emit collectionsChanged();
    return true;
}
QString Backend::newId() const { return uid(); }
bool Backend::addCollection(QString name) {
    if (name.trimmed().isEmpty())
        return fail(tr("Enter a collection name."));
    auto next = groups;
    next.append(group(name.trimmed()));
    return commit(next);
}
bool Backend::renameCollection(const QString &id, QString name) {
    name = name.trimmed();
    if (name.isEmpty())
        return fail(tr("Enter a collection name."));
    const auto index = locate(groups, id);
    if (index < 0)
        return fail(tr("Choose a collection."));
    auto collection = groups[index].toObject();
    if (collection["name"].toString() == name)
        return true;
    collection["name"] = name;
    auto next = groups;
    next[index] = collection;
    return commit(next);
}

bool Backend::addFolder(QString parentId, QString name) {
    name = name.trimmed();
    if (name.isEmpty())
        return fail(tr("Enter a folder name."));
    auto next = groups;
    if (!updateGroup(next, parentId, [&](QJsonObject &parent) {
            auto folders = parent["folders"].toArray();
            folders.append(group(name));
            parent["folders"] = folders;
        }))
        return fail(tr("Choose a collection or folder."));
    return commit(next);
}

bool Backend::saveRequest(QString id, QVariantMap draft) {
    if (draft.value("name").toString().trimmed().isEmpty())
        return fail(tr("Enter a request name."));
    auto next = groups;
    if (!updateGroup(next, id, [&](QJsonObject &collection) {
            auto entries = collection["requests"].toArray();
            const auto d = QJsonObject::fromVariantMap(draft);
            const int index = locate(entries, str(d, "id"));
            if (index < 0)
                entries.append(d);
            else
                entries[index] = d;
            collection["requests"] = entries;
        }))
        return fail(tr("Choose a collection or folder."));
    return commit(next);
}

bool Backend::renameRequest(const QString &groupId, const QString &requestId, QString name) {
    name = name.trimmed();
    if (name.isEmpty())
        return fail(tr("Enter a request name."));

    auto next = groups;
    bool found = false;
    updateGroup(next, groupId, [&](QJsonObject &collection) {
        auto requests = collection["requests"].toArray();
        const int index = locate(requests, requestId);
        if (index < 0)
            return;
        auto request = requests[index].toObject();
        request["name"] = name;
        requests[index] = request;
        collection["requests"] = requests;
        found = true;
    });
    if (!found)
        return fail(tr("The request could not be found."));
    return commit(next);
}

bool Backend::moveRequest(const QString &sourceId, const QString &requestId, const QString &destinationId) {
    if (sourceId == destinationId)
        return true;
    auto next = groups;
    QJsonObject request;
    updateGroup(next, sourceId, [&](QJsonObject &source) {
        auto entries = source["requests"].toArray();
        const int index = locate(entries, requestId);
        if (index >= 0) {
            request = entries.takeAt(index).toObject();
            source["requests"] = entries;
        }
    });
    if (request.isEmpty())
        return fail(tr("The request could not be found."));
    if (!updateGroup(next, destinationId, [&](QJsonObject &destination) {
            auto entries = destination["requests"].toArray();
            entries.append(request);
            destination["requests"] = entries;
        }))
        return fail(tr("Choose a collection or folder."));
    return commit(next);
}

QString Backend::displayUrl(const QVariantMap &draft) const {
    return displayAddress(QJsonObject::fromVariantMap(draft));
}

QVariantList Backend::queryParameters(const QString &url) const {
    const auto hash = url.indexOf('#');
    const auto question = url.indexOf('?');
    if (question < 0 || (hash >= 0 && hash < question))
        return {};
    const auto end = hash < 0 ? url.size() : hash;
    QVariantList rows;
    for (const auto &encoded : url.mid(question + 1, end - question - 1).split('&', Qt::SkipEmptyParts)) {
        const auto equals = encoded.indexOf('=');
        const auto key = equals < 0 ? encoded : encoded.left(equals);
        const auto value = equals < 0 ? QString() : encoded.mid(equals + 1);
        rows.append(QVariantMap{{"key", QUrl::fromPercentEncoding(key.toUtf8())},
                                {"value", QUrl::fromPercentEncoding(value.toUtf8())},
                                {"encoded", encoded}});
    }
    return rows;
}

QString Backend::replaceQuery(const QString &url, const QVariantList &rows) const {
    const auto hash = url.indexOf('#');
    const auto end = hash < 0 ? url.size() : hash;
    const auto question = url.indexOf('?');
    const auto base = url.left(question >= 0 && question < end ? question : end);
    QStringList query;
    for (const auto &entry : rows) {
        const auto row = entry.toMap();
        const auto key = row["key"].toString();
        const auto value = row["value"].toString();
        const auto encoded = row["encoded"].toString();
        if (!encoded.isEmpty())
            query.append(encoded);
        else if (!key.isEmpty() || !value.isEmpty())
            query.append(
                QString::fromUtf8(QUrl::toPercentEncoding(key) + '=' + QUrl::toPercentEncoding(value)));
    }
    return appendQuery(base + url.mid(end), query.join('&'));
}

bool Backend::importCollection(QUrl source) {
    if (!source.isLocalFile())
        return fail(tr("Choose a local collection file."));
    QFile file(source.toLocalFile());
    if (!file.open(QIODevice::ReadOnly))
        return fail(file.errorString());
    const auto doc = QJsonDocument::fromJson(file.readAll()).object();
    const auto name = str(doc["info"].toObject(), "name").trimmed();
    if (name.isEmpty() || !doc["item"].isArray())
        return fail(tr("Choose a Postman collection JSON file."));
    auto imported = group(name);
    if (!importItems(doc["item"].toArray(), imported))
        return fail(tr("The collection contains an invalid request or an unsupported body format."));
    auto next = groups;
    next.append(imported);
    return commit(next);
}

bool Backend::exportCollection(QString id, QUrl destination) {
    const int i = locate(groups, id);
    if (i < 0 || !destination.isLocalFile())
        return fail(tr("Choose a local export file."));
    if (QFileInfo(destination.toLocalFile()) == QFileInfo(filename))
        return fail(tr("Choose a file outside the collection library."));
    const auto collection = groups[i].toObject();
    const auto items = exportItems(collection);
    QJsonObject info{{"name", collection["name"]},
                     {"_postman_id", id},
                     {"schema", "https://schema.getpostman.com/json/collection/v2.1.0/collection.json"}};
    QString error;
    return writeJson(destination.toLocalFile(),
                     QJsonDocument(QJsonObject{{"info", info}, {"item", items}}).toJson(), error) ||
           fail(error);
}

QVariantMap Backend::loadWorkspace() const {
    QFile file(workspaceFile);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object().toVariantMap();
}

void Backend::saveWorkspace(QVariantMap workspace, bool flush) {
    auto write = [path = workspaceFile, workspace = std::move(workspace)] {
        if (!QDir().mkpath(QFileInfo(path).absolutePath()))
            return false;
        QLockFile lock(path + ".lock");
        if (!lock.tryLock(0))
            return false;
        QString error;
        return writeJson(path,
                         QJsonDocument(QJsonObject::fromVariantMap(workspace)).toJson(QJsonDocument::Compact),
                         error);
    };
    if (flush) {
        workspaceWriter.waitForDone();
        if (!write())
            fail(tr("Could not save open tabs."));
        return;
    }
    workspaceWriter.start([this, write = std::move(write)] {
        if (!write()) {
            QMetaObject::invokeMethod(
                this, [this] { fail(tr("Could not save open tabs.")); }, Qt::QueuedConnection);
        }
    });
}

bool Backend::connectWebSocket(const QVariantMap &draft, const QString &tabId) {
    if (sockets.contains(tabId) || active.contains(tabId))
        return false;
    const auto request = QJsonObject::fromVariantMap(draft);
    const auto url = QUrl::fromEncoded(address(request), QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() || (url.scheme() != "ws" && url.scheme() != "wss"))
        return fail(tr("Enter a complete ws:// or wss:// URL."));

    QList<QByteArray> handshake;
    QHttpHeaders validated;
    for (const auto &entry : request["headers"].toArray()) {
        const auto header = entry.toObject();
        const auto key = str(header, "key");
        const auto value = str(header, "value").toUtf8();
        if (!token.match(key).hasMatch() || !validated.append(key.toLatin1(), value))
            return fail(tr("Check the header names and values."));
        // A trailing semicolon tells libcurl to send an explicitly empty header.
        handshake.append(key.toLatin1() + (value.isEmpty() ? ";" : ": " + value));
    }

    auto *socket = new WebSocket(url.toEncoded(), handshake, this);
    if (!socket->ready()) {
        socket->deleteLater();
        return fail(tr("Could not initialize the WebSocket connection."));
    }
    sockets.insert(tabId, socket);
    connect(socket, &WebSocket::opened, this, [this, tabId] {
        connectedSockets.insert(tabId);
        emit webSocketState(tabId, QStringLiteral("connected"), {});
    });
    connect(socket, &WebSocket::message, this, [this, tabId](const QString &kind, const QString &value) {
        emit webSocketMessage(tabId, kind, value);
    });
    connect(socket, &WebSocket::closed, this, [this, tabId](const QString &error) {
        sockets.remove(tabId);
        connectedSockets.remove(tabId);
        emit webSocketState(tabId, QStringLiteral("disconnected"), error);
    });
    connect(socket, &QThread::finished, socket, &QObject::deleteLater);
    emit webSocketState(tabId, QStringLiteral("connecting"), {});
    socket->start();
    return true;
}

bool Backend::sendWebSocket(const QString &tabId, const QString &message, bool binary) {
    if (!connectedSockets.contains(tabId))
        return fail(tr("Connect to a WebSocket before sending."));
    auto bytes = message.toUtf8();
    if (binary) {
        static const QRegularExpression whitespace("[[:space:]]");
        static const QRegularExpression hex("^(?:[0-9a-fA-F]{2})*$");
        const auto compact = QString(message).remove(whitespace);
        if (!hex.match(compact).hasMatch())
            return fail(tr("Enter pairs of hexadecimal digits for a binary message."));
        bytes = QByteArray::fromHex(compact.toLatin1());
    }
    if (!sockets.value(tabId)->send(std::move(bytes), binary))
        return fail(tr("WebSocket send queue is full or the message exceeds 1 MiB."));
    return true;
}

void Backend::cancel(const QString &tabId) {
    if (auto *socket = sockets.value(tabId)) {
        connectedSockets.remove(tabId);
        socket->disconnectSocket();
        emit webSocketState(tabId, QStringLiteral("closing"), {});
    }
    if (auto *reply = active.value(tabId))
        reply->abort();
}

bool Backend::send(QVariantMap draft, const QString &tabId) {
    if (active.contains(tabId) || sockets.contains(tabId))
        return false;
    auto d = QJsonObject::fromVariantMap(draft);
    const auto method = str(d, "method");
    QUrl url = QUrl::fromEncoded(address(d), QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() || (url.scheme() != "http" && url.scheme() != "https")) {
        fail(tr("Enter a complete HTTP or HTTPS URL."));
        return false;
    }
    if (!token.match(method).hasMatch()) {
        fail(tr("Enter a valid HTTP method."));
        return false;
    }
    QHttpHeaders fields;
    for (const auto &entry : headers(d)) {
        const auto h = entry.toObject();
        if (!token.match(str(h, "key")).hasMatch() ||
            !fields.append(str(h, "key").toLatin1(), str(h, "value").toUtf8())) {
            fail(tr("Check the header names and values."));
            return false;
        }
    }
    QNetworkRequest request(url);
    request.setHeaders(fields);
    request.setTransferTimeout(60000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    const auto verb = method.toLatin1();
    const auto mode = str(d, "mode");
    QElapsedTimer timer;
    timer.start();
    QNetworkReply *reply;
    if (mode == "Multipart") {
        auto parts = std::make_unique<QHttpMultiPart>(QHttpMultiPart::FormDataType);
        for (const auto &entry : d["multipart"].toArray()) {
            auto row = entry.toObject();
            auto key = str(row, "key");
            const auto value = str(row, "value");
            auto quote = [](QString s) { return s.replace("\\", "\\\\").replace("\"", "\\\""); };
            QString disposition = "form-data; name=\"" + quote(key) + "\"";
            QHttpPart part;
            if (row["type"] == "file") {
                auto file = new QFile(value, parts.get());
                if (!file->open(QIODevice::ReadOnly)) {
                    fail(file->errorString());
                    return false;
                }
                disposition += "; filename=\"" + quote(QFileInfo(value).fileName()) + "\"";
                part.setBodyDevice(file);
                part.setHeader(QNetworkRequest::ContentTypeHeader,
                               QMimeDatabase().mimeTypeForFile(value).name());
            } else
                part.setBody(value.toUtf8());
            if (disposition.contains('\r') || disposition.contains('\n')) {
                fail(tr("Invalid multipart field name."));
                return false;
            }
            part.setRawHeader("Content-Disposition", disposition.toUtf8());
            parts->append(part);
        }
        reply = network->sendCustomRequest(request, verb, parts.get());
        parts.release()->setParent(reply);
    } else if (mode == "File") {
        auto file = std::make_unique<QFile>(str(d, "file"));
        if (!file->open(QIODevice::ReadOnly)) {
            fail(file->errorString());
            return false;
        }
        reply = network->sendCustomRequest(request, verb, file.get());
        file.release()->setParent(reply);
    } else if (mode == "None" && verb == "HEAD")
        reply = network->head(request);
    else if (mode == "None")
        reply = network->sendCustomRequest(request, verb);
    else
        reply = network->sendCustomRequest(
            request, verb, mode == "Form" ? pairs(d["form"].toArray()) : str(d, "body").toUtf8());
    active.insert(tabId, reply);
    emit busyChanged();
    auto preview = std::make_shared<QByteArray>();
    auto total = std::make_shared<qint64>(0);
    auto drain = [reply, preview, total] {
        while (reply->bytesAvailable()) {
            const auto chunk = reply->read(65536);
            if (chunk.isEmpty())
                break;
            *total += chunk.size();
            preview->append(chunk.constData(), qMin(chunk.size(), previewLimit - preview->size()));
        }
    };
    connect(reply, &QNetworkReply::readyRead, this, drain);
    connect(reply, &QNetworkReply::finished, this, [this, reply, tabId, timer, drain, preview, total] {
        if (reply->isOpen())
            drain();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        QStringList lines;
        for (const auto &h : reply->rawHeaderPairs())
            lines << QString::fromLatin1(h.first + ": " + h.second);
        QString body = QString::fromUtf8(*preview);
        if (preview->contains('\0'))
            body = QString::fromLatin1(preview->left(4096).toHex(' '));
        QString error;
        if (reply->error() != QNetworkReply::NoError &&
            (!status || status < 400 || reply->error() < QNetworkReply::ContentAccessDenied))
            error = reply->errorString();
        QVariantMap result{
            {"tabId", tabId},
            {"status", status},
            {"reason", reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute)},
            {"headers", lines.join('\n')},
            {"body", body},
            {"error", error},
            {"bytes", *total},
            {"ms", timer.elapsed()},
            {"truncated", *total > previewLimit || (preview->contains('\0') && preview->size() > 4096)}};
        reply->deleteLater();
        active.remove(tabId);
        emit busyChanged();
        emit received(result);
    });
    return true;
}
