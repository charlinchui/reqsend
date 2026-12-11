#include "websocket.h"

#include <QMutexLocker>
#include <curl/curl.h>
#include <cerrno>
#include <cstdint>
#include <memory>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>
#include <utility>

namespace {
constexpr qsizetype previewLimit = 4096;
constexpr qsizetype messageLimit = 1024 * 1024;

QString preview(const QByteArray &bytes, qint64 size, bool binary) {
    auto text = binary ? QString::fromLatin1(bytes.toHex(' ')) : QString::fromUtf8(bytes);
    if (size > bytes.size())
        text += QStringLiteral(" …");
    return text;
}
} // namespace

WebSocket::WebSocket(QByteArray url, QList<QByteArray> headers, QObject *parent)
    : QThread(parent), url(std::move(url)), headers(std::move(headers)),
      wakeFd(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {}

WebSocket::~WebSocket() {
    disconnectSocket();
    wait();
    if (ready())
        ::close(wakeFd);
}

void WebSocket::wake() const {
    const uint64_t value = 1;
    if (ready())
        ::write(wakeFd, &value, sizeof(value));
}

void WebSocket::disconnectSocket() {
    stopping = true;
    wake();
}

bool WebSocket::send(QByteArray bytes, bool binary) {
    const QMutexLocker lock(&outgoingMutex);
    if (stopping || bytes.size() > messageLimit || outgoing.size() >= 16)
        return false;
    outgoing.append({std::move(bytes), binary});
    wake();
    return true;
}

void WebSocket::run() {
    static const auto initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (initialized != CURLE_OK) {
        emit closed(QString::fromLatin1(curl_easy_strerror(initialized)));
        return;
    }
    const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> easy(curl_easy_init(), curl_easy_cleanup);
    const std::unique_ptr<CURLM, decltype(&curl_multi_cleanup)> multi(curl_multi_init(), curl_multi_cleanup);
    if (!easy || !multi) {
        emit closed(tr("Could not initialize the WebSocket connection."));
        return;
    }

    curl_slist *list = nullptr;
    for (const auto &header : headers) {
        auto *next = curl_slist_append(list, header.constData());
        if (!next) {
            curl_slist_free_all(list);
            emit closed(tr("Could not initialize the WebSocket connection."));
            return;
        }
        list = next;
    }
    const std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> requestHeaders(list,
                                                                                     curl_slist_free_all);
    char error[CURL_ERROR_SIZE] = {};
    curl_easy_setopt(easy.get(), CURLOPT_ERRORBUFFER, error);
    curl_easy_setopt(easy.get(), CURLOPT_URL, url.constData());
    curl_easy_setopt(easy.get(), CURLOPT_PROTOCOLS_STR, "ws,wss");
    curl_easy_setopt(easy.get(), CURLOPT_HTTPHEADER, requestHeaders.get());
    curl_easy_setopt(easy.get(), CURLOPT_CONNECT_ONLY, 2L);
    curl_easy_setopt(easy.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(easy.get(), CURLOPT_TIMEOUT_MS, 15000L);

    auto status = curl_multi_add_handle(multi.get(), easy.get());
    int running = 0;
    while (status == CURLM_OK && !stopping) {
        status = curl_multi_perform(multi.get(), &running);
        if (!running || status != CURLM_OK)
            break;
        curl_waitfd wakeup{wakeFd, CURL_WAIT_POLLIN, 0};
        status = curl_multi_poll(multi.get(), &wakeup, 1, 1000, nullptr);
    }

    QString result;
    if (!stopping) {
        int remaining = 0;
        const auto *done = curl_multi_info_read(multi.get(), &remaining);
        if (status != CURLM_OK)
            result = QString::fromLatin1(curl_multi_strerror(status));
        else if (!done)
            result = tr("WebSocket handshake did not finish.");
        else if (done->data.result != CURLE_OK)
            result = QString::fromLatin1(error[0] ? error : curl_easy_strerror(done->data.result));
        else {
            emit opened();
            result = exchange(easy.get());
        }
    }
    curl_multi_remove_handle(multi.get(), easy.get());
    emit closed(result);
}

QString WebSocket::exchange(void *handle) {
    auto *easy = static_cast<CURL *>(handle);
    curl_socket_t socket = CURL_SOCKET_BAD;
    if (curl_easy_getinfo(easy, CURLINFO_ACTIVESOCKET, &socket) != CURLE_OK || socket == CURL_SOCKET_BAD)
        return tr("WebSocket connection was lost.");

    QByteArray incoming;
    qint64 incomingSize = 0;
    QPair<QByteArray, bool> current;
    qsizetype sent = 0;
    bool sending = false;
    char buffer[8192];
    while (!stopping) {
        if (!sending) {
            const QMutexLocker lock(&outgoingMutex);
            if (!outgoing.isEmpty()) {
                current = outgoing.takeFirst();
                sent = 0;
                sending = true;
            }
        }
        if (sending) {
            size_t count = 0;
            const auto code =
                curl_ws_send(easy, current.first.constData() + sent, current.first.size() - sent, &count, 0,
                             current.second ? CURLWS_BINARY : CURLWS_TEXT);
            sent += count;
            if (code != CURLE_OK && code != CURLE_AGAIN)
                return QString::fromLatin1(curl_easy_strerror(code));
            if (code == CURLE_OK && sent == current.first.size()) {
                emit message(QStringLiteral("sent"),
                             preview(current.first.left(previewLimit), sent, current.second));
                sending = false;
                // Continue draining queued messages even if the wakeup counter has already been consumed.
                const QMutexLocker lock(&outgoingMutex);
                if (!outgoing.isEmpty())
                    wake();
            }
        }

        // Bound each pass so a peer sending continuously cannot starve the outgoing queue.
        bool drained = false;
        for (int i = 0; i < 32 && !stopping; ++i) {
            size_t count = 0;
            const curl_ws_frame *frame = nullptr;
            const auto code = curl_ws_recv(easy, buffer, sizeof(buffer), &count, &frame);
            if (code == CURLE_AGAIN) {
                drained = true;
                break;
            }
            if (code != CURLE_OK)
                return QString::fromLatin1(curl_easy_strerror(code));
            if (frame->flags & CURLWS_CLOSE) {
                if (!sending && !frame->bytesleft) {
                    size_t echoed = 0;
                    curl_ws_send(easy, buffer, count, &echoed, 0, CURLWS_CLOSE);
                }
                return {};
            }
            if (!(frame->flags & (CURLWS_TEXT | CURLWS_BINARY)))
                continue;
            incomingSize += count;
            incoming.append(buffer, qMin(qsizetype(count), previewLimit - incoming.size()));
            if (!frame->bytesleft && !(frame->flags & CURLWS_CONT)) {
                const bool binary = frame->flags & CURLWS_BINARY;
                emit message(binary ? QStringLiteral("binary") : QStringLiteral("received"),
                             preview(incoming, incomingSize, binary));
                incoming.clear();
                incomingSize = 0;
            }
        }
        if (!drained)
            continue;
        pollfd descriptors[] = {{socket, static_cast<short>(POLLIN | (sending ? POLLOUT : 0)), 0},
                                {wakeFd, POLLIN, 0}};
        if (poll(descriptors, 2, -1) < 0 && errno != EINTR)
            return tr("WebSocket connection was lost.");
        if (descriptors[1].revents & POLLIN) {
            uint64_t counter;
            ::read(wakeFd, &counter, sizeof(counter));
        }
    }
    if (!sending) {
        constexpr char normalClose[] = {char(3), char(232)};
        size_t count = 0;
        curl_ws_send(easy, normalClose, sizeof(normalClose), &count, 0, CURLWS_CLOSE);
    }
    return {};
}
