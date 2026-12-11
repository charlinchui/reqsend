#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>
#include <QTcpServer>
#include <QTcpSocket>


#include "backend.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class ReqsendTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void savesReloadsAndExports() {
        QTemporaryDir dir;
        Backend library(dir.path());
        QVERIFY(library.addCollection("Payments"));
        const QString group = library.collections().last().toMap()["id"].toString();
        QVariantMap request{{"id",library.newId()},{"name","Update charge"},{"method","PATCH"},
            {"url","https://example.test/charges?existing=yes"},{"mode","JSON"},{"body","{}"},
            {"params",QVariantList{QVariantMap{{"key","value"},{"value","a+b & c"}}}}};
        QVERIFY(library.saveRequest(group,request));
        request["body"] = "{\"value\":2}";
        QVERIFY(library.saveRequest(group,request));
        Backend reopened(dir.path());
        QCOMPARE(reopened.collections(),library.collections());
        const auto output = dir.filePath("export.json");
        QVERIFY(reopened.exportCollection(group,QUrl::fromLocalFile(output)));
        auto exported = readCatalog(output);
        QCOMPARE(exported["info"].toObject()["name"].toString(),"Payments");
        auto items = exported["item"].toArray();
        QCOMPARE(items.size(),1);
        auto r = items.first().toObject()["request"].toObject();
        QCOMPARE(r["method"].toString(),"PATCH");
        QCOMPARE(r["url"].toString(),"https://example.test/charges?existing=yes&value=a%2Bb%20%26%20c");
        QCOMPARE(r["body"].toObject()["raw"].toString(),request["body"].toString());
        QCOMPARE(r["header"].toArray().first().toObject()["value"].toString(),"application/json");
        QVERIFY(reopened.addCollection("Next"));
        QVERIFY(!library.saveRequest(group,request));
    }

    void importsAndExportsNestedCollections() {
        QTemporaryDir dir;
        const auto source = dir.filePath("source.json");
        const QByteArray fixture =
            "{"
            "\"info\":{\"name\":\"Environments\"},"
            "\"item\":[{\"name\":\"Staging\",\"item\":[{\"name\":\"Health\",\"request\":{"
            "\"method\":\"POST\",\"url\":{\"raw\":\"https://example.test/health?old=value\","
            "\"query\":[{\"key\":\"q\",\"value\":\"hello world\"},{\"key\":\"old\",\"value\":\"value\",\"disabled\":true}]},"
            "\"header\":[{\"key\":\"X-Env\",\"value\":\"staging\"}],"
            "\"body\":{\"mode\":\"raw\",\"raw\":\"{}\",\"options\":{\"raw\":{\"language\":\"json\"}}}"
            "}}]},{\"name\":\"Production\",\"item\":[]}]"
            "}";
        QVERIFY(write(source, fixture));
        Backend backend(dir.filePath("library"));
        QVERIFY(backend.importCollection(QUrl::fromLocalFile(source)));
        const auto imported = backend.collections().last().toMap();
        const auto folders = imported["folders"].toList();
        QCOMPARE(folders.size(), 2);
        const auto staging = folders.first().toMap();
        const auto request = staging["requests"].toList().first().toMap();
        QCOMPARE(request["url"].toString(), "https://example.test/health");
        QCOMPARE(request["params"].toList().size(), 1);
        QCOMPARE(request["mode"].toString(), "JSON");
        QVERIFY(backend.addFolder(staging["id"].toString(), "Smoke tests"));
        auto edited = request;
        edited["name"] = "Readiness";
        QVERIFY(backend.saveRequest(staging["id"].toString(), edited));

        Backend reopened(dir.filePath("library"));
        QCOMPARE(reopened.collections(), backend.collections());
        const auto output = dir.filePath("export.json");
        QVERIFY(reopened.exportCollection(imported["id"].toString(), QUrl::fromLocalFile(output)));
        const auto entries = readCatalog(output)["item"].toArray();
        QCOMPARE(entries.size(), 2);
        const auto children = entries.first().toObject()["item"].toArray();
        QCOMPARE(children.size(), 2);
        const auto exported = children.first().toObject();
        QCOMPARE(exported["name"].toString(), "Readiness");
        QCOMPARE(exported["request"].toObject()["url"].toString(), "https://example.test/health?q=hello%20world");
        QCOMPARE(children.last().toObject()["name"].toString(), "Smoke tests");
        QVERIFY(reopened.importCollection(QUrl::fromLocalFile(output)));
        QVERIFY(reopened.collections().last().toMap()["id"].toString() != imported["id"].toString());
        QVERIFY(write(source, R"({"info":{"name":"Invalid"},"item":[42]})"));
        QVERIFY(!reopened.importCollection(QUrl::fromLocalFile(source)));
        QCOMPARE(reopened.collections().size(), 3);
    }

    void queryEditingPreservesOrderAndEncoding() {
        QTemporaryDir dir;
        Backend backend(dir.path());
        const auto initial = backend.displayUrl({
            {"url", "https://api.test/path?tag=a+b&flag#chapter"},
            {"params", QVariantList{QVariantMap{{"key", "countryId"}, {"value", "14"}}}}
        });
        QCOMPARE(initial, "https://api.test/path?tag=a+b&flag&countryId=14#chapter");
        auto rows = backend.queryParameters(initial);
        QCOMPARE(rows.size(), 3);
        QCOMPARE(rows.first().toMap()["value"].toString(), "a+b");
        rows.append(QVariantMap{{"key", "tag"}, {"value", "spaces & equals="}});
        QCOMPARE(backend.replaceQuery(initial, rows),
                 "https://api.test/path?tag=a+b&flag&countryId=14&tag=spaces%20%26%20equals%3D#chapter");
        QCOMPARE(backend.replaceQuery(initial, {}), "https://api.test/path#chapter");
        QVERIFY(backend.queryParameters("https://api.test/#chapter?flag").isEmpty());
    }

    void rejectsInvalidRequests() {
        QTemporaryDir dir;
        Backend backend(dir.path());
        QSignalSpy errors(&backend,&Backend::issueChanged);
        backend.send({{"method","GET"},{"url","file:///tmp/example"}});
        backend.send({{"method","BAD VERB"},{"url","https://example.test"}});
        backend.send({{"method","PATCH"},{"url","https://example.test"},
            {"headers",QVariantList{QVariantMap{{"key","Bad Name"},{"value","x"}}}}});
        QCOMPARE(errors.count(),3);
        QVERIFY(!backend.busy());
    }

    void sendsEncodedBodiesAndReadsReply() {
        class Recorder final : public QNetworkAccessManager {
        public:
            QNetworkRequest captured;
            QByteArray bytes;
            QNetworkReply *createRequest(Operation, const QNetworkRequest &request, QIODevice *body) override {
                captured = request;
                bytes = body ? body->readAll() : QByteArray();
                return QNetworkAccessManager::createRequest(GetOperation,QNetworkRequest(QUrl("data:text/plain,received")),nullptr);
            }
        };
        QTemporaryDir directory;
        auto transport = std::make_unique<Recorder>();
        auto recorder = transport.get();
        Backend client(directory.path(),std::move(transport));
        QSignalSpy responses(&client,&Backend::received);
        QVariantMap request{{"method","PROPFIND"},{"mode","Form"},{"url","https://example.test/entries"},
            {"params",QVariantList{QVariantMap{{"key","q"},{"value","two words"}}}},
            {"form",QVariantList{QVariantMap{{"key","a"},{"value","&b="}}}},
            {"headers",QVariantList{QVariantMap{{"key","X-Mode"},{"value","test"}}}}};
        client.send(request);
        QTRY_COMPARE(responses.count(),1);
        QCOMPARE(recorder->captured.url().toEncoded(),"https://example.test/entries?q=two%20words");
        QCOMPARE(recorder->captured.attribute(QNetworkRequest::CustomVerbAttribute).toByteArray(),"PROPFIND");
        QCOMPARE(recorder->captured.rawHeader("X-Mode"),"test");
        QCOMPARE(recorder->bytes,"a=%26b%3D");
        const auto result = responses.first().first().toMap();
        QCOMPARE(result["body"].toString(),"received");
        QCOMPARE(result["bytes"].toInt(),8);
        const auto file = directory.filePath("payload.bin");
        const QByteArray binary("hello\0world",11);
        QVERIFY(write(file,binary));
        request["mode"] = "File";
        request["file"] = file;
        client.send(request);
        QTRY_COMPARE(responses.count(),2);
        QCOMPARE(recorder->bytes,binary);
        request["mode"] = "Multipart";
        request["multipart"] = QVariantList{QVariantMap{{"key","upload"},{"type","file"},{"value",file}}};
        client.send(request);
        QTRY_COMPARE(responses.count(),3);
        QVERIFY(recorder->captured.rawHeader("Content-Type").startsWith("multipart/form-data; boundary="));
        QVERIFY(recorder->bytes.contains("name=\"upload\"; filename=\"payload.bin\""));
        QVERIFY(recorder->bytes.contains(binary));
        QVERIFY(client.send(request, "first"));
        QVERIFY(client.send(request, "second"));
        QCOMPARE(client.activeRequests().size(), 2);
        QTRY_COMPARE(responses.count(), 5);
        QSet<QString> sources;
        for (int i = 3; i < 5; ++i)
            sources.insert(responses.at(i).first().toMap()["tabId"].toString());
        QCOMPARE(sources, (QSet<QString>{"first", "second"}));
        QVERIFY(!client.busy());
    }

    void webSocketRoundTrip() {
        QTemporaryDir directory;
        Backend client(directory.path());
        QTcpServer server;
        QVERIFY2(server.listen(QHostAddress::LocalHost), qPrintable(server.errorString()));
        QSignalSpy state(&client, &Backend::webSocketState);
        QSignalSpy messages(&client, &Backend::webSocketMessage);
        const auto url = QStringLiteral("ws://127.0.0.1:%1/chat").arg(server.serverPort());
        QVERIFY(client.connectWebSocket({{"url", url}}, "chat"));
        QTRY_VERIFY(server.hasPendingConnections());
        auto *peer = server.nextPendingConnection();
        QByteArray incoming;
        connect(peer, &QTcpSocket::readyRead, this, [&] { incoming += peer->readAll(); });
        incoming += peer->readAll();
        QTRY_VERIFY(incoming.contains("\r\n\r\n"));
        QVERIFY(incoming.startsWith("GET /chat HTTP/1.1"));
        QByteArray key;
        for (auto line : incoming.split('\n')) {
            if (line.toLower().startsWith("sec-websocket-key:"))
                key = line.mid(qstrlen("sec-websocket-key:")).trimmed();
        }
        QVERIFY(!key.isEmpty());
        const auto accept = QCryptographicHash::hash(
            key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", QCryptographicHash::Sha1).toBase64();
        peer->write("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                    "Sec-WebSocket-Accept: " + accept + "\r\n\r\n");
        QTRY_COMPARE(state.size(), 2);
        QCOMPARE(state.last()[1].toString(), "connected");

        peer->write(QByteArray::fromHex("0102686580036c6c6f820200ff"));
        QTRY_COMPARE(messages.size(), 2);
        QCOMPARE(messages[0][2].toString(), "hello");
        QCOMPARE(messages[1][1].toString(), "binary");
        QCOMPARE(messages[1][2].toString(), "00 ff");
        incoming.clear();
        QVERIFY(client.sendWebSocket("chat", "ping", false));
        QVERIFY(!client.sendWebSocket("chat", "invalid hex", true));
        QVERIFY(client.sendWebSocket("chat", "00 ff", true));
        QTRY_VERIFY(incoming.size() >= 18);
        QCOMPARE(quint8(incoming[0]), 0x81);
        QCOMPARE(quint8(incoming[1]), 0x84);
        QByteArray decoded;
        for (int i = 0; i < 4; ++i)
            decoded += char(incoming[6+i] ^ incoming[2+i]);
        QCOMPARE(decoded, "ping");
        QCOMPARE(quint8(incoming[10]), 0x82);
        QCOMPARE(quint8(incoming[11]), 0x82);
        QCOMPARE(quint8(incoming[16] ^ incoming[12]), 0x00);
        QCOMPARE(quint8(incoming[17] ^ incoming[13]), 0xff);
        client.cancel("chat");
        QTRY_COMPARE(state.last()[1].toString(), "disconnected");
    }

    void rejectsInvalidWebSocketRequests() {
        QTemporaryDir directory;
        Backend client(directory.path());
        QSignalSpy states(&client, &Backend::webSocketState);
        QVERIFY(!client.connectWebSocket({{"url", "https://example.test"}}, "chat"));
        QVERIFY(!client.connectWebSocket({{"url", "ws://"}}, "chat"));
        QVERIFY(!client.connectWebSocket({{"url", "ws://example.test"},
            {"headers", QVariantList{QVariantMap{{"key", "Bad Header"}, {"value", "value"}}}}}, "chat"));
        QVERIFY(!client.sendWebSocket("chat", "hello", false));
        QVERIFY(states.isEmpty());
    }

    void httpRoundTrip() {
        QTcpServer server;
        QVERIFY2(server.listen(QHostAddress::LocalHost),qPrintable(server.errorString()));
        QByteArray wire;
        connect(&server,&QTcpServer::newConnection,this,[&] {
            auto client = server.nextPendingConnection();
            connect(client,&QTcpSocket::readyRead,client,[&,client] {
                wire += client->readAll();
                if (wire.endsWith("hello")) {
                    client->write("HTTP/1.1 422 Unprocessable Content\r\nContent-Length: 4\r\nX-Reply: sample\r\nConnection: close\r\n\r\noops");
                    client->disconnectFromHost();
                }
            });
        });
        QTemporaryDir dir;
        Backend backend(dir.path());
        QSignalSpy result(&backend,&Backend::received);
        backend.send({{"method","PROPFIND"},{"mode","Text"},{"body","hello"},
            {"url",QString("http://127.0.0.1:%1/test").arg(server.serverPort())},
            {"params",QVariantList{QVariantMap{{"key","q"},{"value","a b"}}}},
            {"headers",QVariantList{QVariantMap{{"key","X-Test"},{"value","sample"}}}}});
        QVERIFY(backend.busy());
        QTRY_COMPARE_WITH_TIMEOUT(result.count(),1,5000);
        QVERIFY(wire.startsWith("PROPFIND /test?q=a%20b HTTP/1.1"));
        QVERIFY(wire.toLower().contains("x-test: sample"));
        const auto response = result.first().first().toMap();
        QCOMPARE(response["status"].toInt(),422);
        QCOMPARE(response["body"].toString(),"oops");
        QVERIFY(response["headers"].toString().toLower().contains("x-reply: sample"));
        QVERIFY(!backend.busy());
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(dir.path());

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto *url = item(window->contentItem(),"urlField");
        QVERIFY(url);
        QTest::keyClick(window,Qt::Key_L,Qt::ControlModifier);
        QTRY_VERIFY(url->hasActiveFocus());
        const QString address = "https://example.test";
        for (auto ch : address) QTest::keyClick(window,ch.toLatin1());
        QCOMPARE(url->property("text").toString(),address);
        QTest::keyClick(window,Qt::Key_S,Qt::ControlModifier);
        auto *save = window->findChild<QObject *>("saveDialog");
        QVERIFY(save);
        QTRY_VERIFY(save->property("opened").toBool());
        QTest::keyClick(window,Qt::Key_Return);
        QTRY_COMPARE(backend.collections().first().toMap()["requests"].toList().size(),1);
        QCOMPARE(backend.collections().first().toMap()["requests"].toList().first().toMap()["url"].toString(),address);
        QTRY_VERIFY(!save->property("visible").toBool());
        QTest::keyClick(window,Qt::Key_N,Qt::ControlModifier);
        QTRY_COMPARE(url->property("text").toString(),QString());

        QVERIFY(backend.addCollection("Second collection"));
        const auto collections = backend.collections();
        const auto firstId = collections.first().toMap()["id"].toString();
        const auto secondId = collections.last().toMap()["id"].toString();
        auto clickItem = [&](const QString &name, Qt::MouseButton button) {
            auto *target = item(window->contentItem(), name);
            QVERIFY2(target && target->isVisible(), qPrintable(name));
            const QPoint center = target->mapToScene(target->boundingRect().center()).toPoint();
            QTest::mouseClick(window, button, Qt::NoModifier, center);
        };
        auto waitForLayout = [&] {
            QSignalSpy frame(window, &QQuickWindow::frameSwapped);
            window->update();
            QTRY_VERIFY(!frame.isEmpty());
        };
        auto chooseAction = [&](const QString &parentId, const QString &prefix) {
            waitForLayout();
            clickItem("collection-" + parentId, Qt::RightButton);
            const auto name = prefix + parentId;
            QTRY_VERIFY(item(window->contentItem(), name));
            auto *action = item(window->contentItem(), name);
            auto *menu = action->property("menu").value<QObject *>();
            QVERIFY(menu);
            QTRY_VERIFY(menu->property("opened").toBool());
            clickItem(name, Qt::LeftButton);
        };
        chooseAction(secondId, "rename-collection-");
        auto *collectionDialog = window->findChild<QObject *>("collectionNameDialog");
        QVERIFY(collectionDialog);
        QTRY_VERIFY(collectionDialog->property("opened").toBool());
        for (auto ch : QString("Environment")) QTest::keyClick(window, ch.toLatin1());
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!collectionDialog->property("visible").toBool());
        QCOMPARE(backend.collections().last().toMap()["name"].toString(), "Environment");
        QCOMPARE(backend.collections().last().toMap()["id"].toString(), secondId);
        chooseAction(secondId, "add-folder-");
        auto *folderDialog = window->findChild<QObject *>("newFolderDialog");
        QVERIFY(folderDialog);
        QTRY_VERIFY(folderDialog->property("opened").toBool());
        for (auto ch : QString("Staging")) QTest::keyClick(window, ch.toLatin1());
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!folderDialog->property("visible").toBool());
        const auto folders = backend.collections().last().toMap()["folders"].toList();
        QCOMPARE(folders.size(), 1);
        const auto folderId = folders.first().toMap()["id"].toString();
        QTRY_VERIFY(item(window->contentItem(), "collection-" + folderId));

        clickItem("collection-" + secondId, Qt::LeftButton);
        QTRY_VERIFY(!item(window->contentItem(), "collection-" + folderId));
        waitForLayout();
        clickItem("collection-" + secondId, Qt::LeftButton);
        QTRY_VERIFY(item(window->contentItem(), "collection-" + folderId));

        chooseAction(folderId, "add-request-");
        auto *create = window->findChild<QObject *>("createRequestDialog");
        QVERIFY(create);
        QTRY_VERIFY(create->property("opened").toBool());
        for (auto ch : QString("Health")) QTest::keyClick(window, ch.toLatin1());
        QTest::keyClick(window, Qt::Key_Return);
        auto *createUrl = item(window->contentItem(), "createUrlField");
        QVERIFY(createUrl && createUrl->hasActiveFocus());
        for (auto ch : address) QTest::keyClick(window, ch.toLatin1());
        clickItem("createRequestSave", Qt::LeftButton);
        QTRY_VERIFY(!create->property("visible").toBool());
        const auto collection = backend.collections().last().toMap();
        const auto requests = collection["folders"].toList().first().toMap()["requests"].toList();
        QCOMPARE(requests.size(), 1);
        QCOMPARE(requests.first().toMap()["name"].toString(), "Health");
        QCOMPARE(requests.first().toMap()["url"].toString(), address);
        QVERIFY(collection["requests"].toList().isEmpty());
        QCOMPARE(window->property("owner").toString(), folderId);
        QCOMPARE(backend.collections().first().toMap()["id"].toString(), firstId);
        waitForLayout();
        clickItem("parameterKey-0", Qt::LeftButton);
        for (auto ch : QString("countryId")) QTest::keyClick(window, ch.toLatin1());
        clickItem("parameterValue-0", Qt::LeftButton);
        for (auto ch : QString("14")) QTest::keyClick(window, ch.toLatin1());
        QCOMPARE(url->property("text").toString(), address + "?countryId=14");
        clickItem("addParameterRow", Qt::LeftButton);
        waitForLayout();
        clickItem("parameterKey-1", Qt::LeftButton);
        for (auto ch : QString("lang")) QTest::keyClick(window, ch.toLatin1());
        clickItem("parameterValue-1", Qt::LeftButton);
        for (auto ch : QString("a&b")) QTest::keyClick(window, ch.toLatin1());
        QCOMPARE(url->property("text").toString(), address + "?countryId=14&lang=a%26b");
        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        for (auto ch : address + "?page=2") QTest::keyClick(window, ch.toLatin1());
        QTRY_VERIFY(item(window->contentItem(), "parameterKey-0"));
        QCOMPARE(item(window->contentItem(), "parameterKey-0")->property("text").toString(), "page");
        QCOMPARE(item(window->contentItem(), "parameterValue-0")->property("text").toString(), "2");
        QVERIFY(!item(window->contentItem(), "parameterKey-1"));
        waitForLayout();
        const auto requestId = requests.first().toMap()["id"].toString();
        auto *source = item(window->contentItem(), "request-" + requestId);
        auto *target = item(window->contentItem(), "collection-" + firstId);
        QVERIFY(source && target);
        const auto start = source->mapToScene(source->boundingRect().center()).toPoint();
        const auto end = target->mapToScene(target->boundingRect().center()).toPoint();
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(window, (start + end) / 2);
        QTest::mouseMove(window, end);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, end);
        QTRY_COMPARE(window->property("owner").toString(), firstId);
        const auto moved = backend.collections().first().toMap()["requests"].toList();
        QCOMPARE(moved.size(), 2);
        QCOMPARE(moved.last().toMap()["id"].toString(), requestId);
        QVERIFY(backend.collections().last().toMap()["folders"].toList().first()
                    .toMap()["requests"].toList().isEmpty());
        QCOMPARE(moved.last().toMap()["url"].toString(), address);
        QCOMPARE(url->property("text").toString(), address + "?page=2");
        waitForLayout();
        clickItem("requestTitle", Qt::LeftButton);
        auto *titleEditor = item(window->contentItem(), "requestTitleEditor");
        QVERIFY(titleEditor && titleEditor->hasActiveFocus());
        for (auto ch : QString("Readiness")) QTest::keyClick(window, ch.toLatin1());
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(item(window->contentItem(), "requestTitle")->property("text").toString(), "Readiness");
        const auto renamed = backend.collections().first().toMap()["requests"].toList().last().toMap();
        QCOMPARE(renamed["name"].toString(), "Readiness");
        QCOMPARE(renamed["url"].toString(), address);
        clickItem("requestTitle", Qt::LeftButton);
        QTest::keyClick(window, Qt::Key_X);
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(item(window->contentItem(), "requestTitle")->property("text").toString(), "Readiness");
        QVERIFY(!titleEditor->isVisible());
        QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
        const auto saved = backend.collections().first().toMap()["requests"].toList().last().toMap();
        QCOMPARE(saved["id"].toString(), requestId);
        QCOMPARE(saved["url"].toString(), address + "?page=2");
        waitForLayout();
        const auto firstRequestId = moved.first().toMap()["id"].toString();
        clickItem("request-" + firstRequestId, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(window->property("reqId").toString(), firstRequestId, 1500);
        QCOMPARE(url->property("text").toString(), address);
        QTest::keyClick(window, Qt::Key_W, Qt::ControlModifier);
        QTRY_COMPARE(window->property("tabs").toList().size(), 1);
        clickItem("request-" + firstRequestId, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(window->property("reqId").toString(), firstRequestId, 1500);
        QCOMPARE(window->property("tabs").toList().size(), 2);
        QCOMPARE(url->property("text").toString(), address);
        clickItem("request-" + requestId, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(window->property("reqId").toString(), requestId, 1500);
        QCOMPARE(url->property("text").toString(), address + "?page=2");
        clickItem("requestEditorTab-2", Qt::LeftButton);
        waitForLayout();
        auto *bodyMode = item(window->contentItem(), "requestBodyMode");
        QVERIFY(bodyMode);
        bodyMode->setProperty("currentIndex", 2);
        auto *body = item(window->contentItem(), "requestBodyText");
        QVERIFY(body);
        body->forceActiveFocus();
        const QString content = "sample body";
        for (auto ch : content) QTest::keyClick(window, ch.toLatin1());
        clickItem("requestEditorTab-0", Qt::LeftButton);
        QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
        QCOMPARE(backend.collections().first().toMap()["requests"].toList().last().toMap()["body"].toString(),
                 content);
        waitForLayout();
        clickItem("request-" + firstRequestId, Qt::LeftButton);
        QTRY_COMPARE(window->property("reqId").toString(), firstRequestId);
        clickItem("request-" + requestId, Qt::LeftButton);
        QTRY_COMPARE(window->property("reqId").toString(), requestId);
        clickItem("requestEditorTab-2", Qt::LeftButton);
        QTRY_COMPARE(body->property("text").toString(), content);
        QTest::keyClick(window, Qt::Key_T, Qt::ControlModifier);
        QTRY_COMPARE(window->property("tabs").toList().size(), 3);
        QTRY_VERIFY(url->hasActiveFocus());
        const QString unsaved = "https://example.test/unsaved";
        for (auto ch : unsaved) QTest::keyClick(window, ch.toLatin1());
        clickItem("requestTitle", Qt::LeftButton);
        for (auto ch : QString("Draft")) QTest::keyClick(window, ch.toLatin1());
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(item(window->contentItem(), "requestTitle")->property("text").toString(), "Draft");
        window->resize(1380, 900);
        QTRY_COMPARE(window->property("maxPanes").toInt(), 4);
        waitForLayout();
        auto *splitTab = item(window->contentItem(), "selectTab-0");
        auto *splitTarget = item(window->contentItem(), "paneDrop-1");
        QVERIFY(splitTab && splitTarget);
        const auto tabStart = splitTab->mapToScene(splitTab->boundingRect().center()).toPoint();
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, tabStart);
        QTest::mouseMove(window, tabStart + QPoint(0, 20));
        QTRY_VERIFY(splitTarget->isVisible());
        const auto dropPoint = splitTarget->mapToScene(splitTarget->boundingRect().center()).toPoint();
        QTest::mouseMove(window, dropPoint);
        QTRY_VERIFY(splitTarget->property("containsDrag").toBool());
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, dropPoint);
        QTRY_COMPARE(window->property("paneCount").toInt(), 2);
        const auto openTabs = window->property("tabs").toList();
        QCOMPARE(window->property("visibleTabs").toList().at(1).toString(),
                 openTabs.first().toMap()["key"].toString());
        waitForLayout();
        clickItem("addPane", Qt::LeftButton);
        QTRY_COMPARE(window->property("paneCount").toInt(), 3);
        clickItem("addPane", Qt::LeftButton);
        QTRY_COMPARE(window->property("paneCount").toInt(), 4);
        auto *addPane = item(window->contentItem(), "addPane");
        QVERIFY(addPane && !addPane->isEnabled());
        window->resize(790, 610);
        QTRY_COMPARE(window->property("paneCount").toInt(), 2);
        QVERIFY(!addPane->isEnabled());
        QTest::keyClick(window, Qt::Key_W, Qt::ControlModifier);
        QTRY_COMPARE(window->property("tabs").toList().size(), 4);
        QVERIFY(QMetaObject::invokeMethod(window, "activateTab",
                 Q_ARG(QVariant, openTabs.last().toMap()["key"])));
        QTest::keyClick(window, Qt::Key_T, Qt::ControlModifier);
        QTRY_COMPARE(window->property("tabs").toList().size(), 5);
        auto *socketUrl = item(window->contentItem(), "urlField");
        QVERIFY(socketUrl);
        QTRY_VERIFY(socketUrl->hasActiveFocus());
        for (auto ch : QString("ws://")) QTest::keyClick(window, ch.toLatin1());
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(window->property("notice").toString().contains("wss://"));
        const auto socketTab = window->property("tabs").toList().last().toMap();
        QCOMPARE(socketTab["socketError"].toString(), backend.issue());
        const QVariant socketKey = socketTab["key"];
        QVERIFY(QMetaObject::invokeMethod(window, "removeTab", Q_ARG(QVariant, socketKey)));
        QVERIFY(QMetaObject::invokeMethod(window, "activateTab",
                 Q_ARG(QVariant, openTabs.last().toMap()["key"])));
        const auto activeBeforeClose = window->property("activeTabId").toString();
        QVERIFY(window->close());

        Backend anotherLaunch(dir.path());
        QQmlApplicationEngine restored;
        restored.rootContext()->setContextProperty("translator", &translator);
        restored.rootContext()->setContextProperty("theme", &theme);
        restored.rootContext()->setContextProperty("backend", &anotherLaunch);
        restored.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!restored.rootObjects().isEmpty());
        auto *restoredWindow = qobject_cast<QQuickWindow *>(restored.rootObjects().first());
        QVERIFY(restoredWindow);
        QCOMPARE(restoredWindow->property("activeTabId").toString(), activeBeforeClose);
        QCOMPARE(restoredWindow->property("splitMode").toInt(), 4);
        QCOMPARE(restoredWindow->property("tabs").toList().size(), 4);
        QTRY_VERIFY(item(restoredWindow->contentItem(), "urlField"));
        QCOMPARE(item(restoredWindow->contentItem(), "urlField")->property("text").toString(), unsaved);
        const auto restoredTabs = restoredWindow->property("tabs").toList();
        QCOMPARE(restoredTabs.at(2).toMap()["draft"].toMap()["name"].toString(), "Draft");
        QCOMPARE(anotherLaunch.collections(), backend.collections());
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(ReqsendTests)
#include "reqsend_tests.moc"
