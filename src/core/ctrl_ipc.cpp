// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include "core/ctrl_ipc.h"

#include <memory>

#include <QLocalSocket>

#include "core/config.h"

namespace wup {

CtrlIpcServer::CtrlIpcServer(QObject* parent) : QObject(parent) {
    connect(&server_, &QLocalServer::newConnection, this, [this]() {
        while (QLocalSocket* sock = server_.nextPendingConnection()) {
            auto buf = std::make_shared<QByteArray>();
            auto drain_lines = [this, sock, buf]() {
                const QByteArray chunk = sock->readAll();
                if (!chunk.isEmpty()) buf->append(chunk);
                const qsizetype last_nl = buf->lastIndexOf('\n');
                if (last_nl >= 0) {
                    const QByteArray complete = buf->left(last_nl + 1);
                    buf->remove(0, last_nl + 1);
                    if (on_command_) {
                        on_command_(complete.toStdString());
                    }
                    if (sock->isWritable()) {
                        sock->write("OK\n", 3);
                        sock->flush();
                    }
                }
            };
            auto flush_remaining = [this, sock, buf]() {
                const QByteArray chunk = sock->readAll();
                if (!chunk.isEmpty()) buf->append(chunk);
                if (!buf->isEmpty()) {
                    const std::string rest = buf->toStdString();
                    buf->clear();
                    if (on_command_) {
                        on_command_(rest);
                    }
                }
                sock->deleteLater();
            };

            connect(sock, &QLocalSocket::readyRead, this, drain_lines);
            connect(sock, &QLocalSocket::disconnected, this, flush_remaining);

            if (sock->bytesAvailable() > 0) {
                drain_lines();
            }
            if (sock->state() == QLocalSocket::UnconnectedState) {
                flush_remaining();
            }
        }
    });
}

CtrlIpcServer::~CtrlIpcServer() {
    stop();
}

bool CtrlIpcServer::start(const std::string& endpoint, std::function<void(const std::string&)> on_command) {
    stop();
    endpoint_ = endpoint.empty() ? Config::default_ctrl_endpoint() : endpoint;
    on_command_ = std::move(on_command);
    const QString name = QString::fromStdString(endpoint_);
    QLocalServer::removeServer(name);
    server_.setSocketOptions(QLocalServer::UserAccessOption);
    return server_.listen(name);
}

void CtrlIpcServer::stop() {
    if (server_.isListening()) {
        server_.close();
    }
    if (!endpoint_.empty()) {
        QLocalServer::removeServer(QString::fromStdString(endpoint_));
    }
}

bool CtrlIpcServer::send_command(const std::string& cmd, const std::string& endpoint) {
    if (cmd.empty()) return false;
    std::string payload = cmd;
    if (payload.back() != '\n') payload.push_back('\n');
    const QString name = QString::fromStdString(endpoint.empty() ? Config::default_ctrl_endpoint() : endpoint);
    QLocalSocket sock;
    sock.connectToServer(name, QIODevice::ReadWrite);
    if (!sock.waitForConnected(250)) return false;
    sock.write(payload.data(), static_cast<qint64>(payload.size()));
    sock.flush();
    while (sock.bytesToWrite() > 0) {
        if (!sock.waitForBytesWritten(250)) break;
    }
    // Wait briefly for server acknowledgement so Windows Named Pipes never close
    // before the server has read the command from the pipe buffer.
    sock.waitForReadyRead(200);
    sock.disconnectFromServer();
    return true;
}

} // namespace wup
