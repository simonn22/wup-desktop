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
            connect(sock, &QLocalSocket::readyRead, this, [this, sock, buf]() {
                buf->append(sock->readAll());
                const qsizetype last_nl = buf->lastIndexOf('\n');
                if (last_nl >= 0) {
                    const QByteArray complete = buf->left(last_nl + 1);
                    buf->remove(0, last_nl + 1);
                    if (on_command_) {
                        on_command_(complete.toStdString());
                    }
                }
            });
            connect(sock, &QLocalSocket::disconnected, this, [this, sock, buf]() {
                if (!buf->isEmpty()) {
                    if (on_command_) {
                        on_command_(buf->toStdString());
                    }
                    buf->clear();
                }
                sock->deleteLater();
            });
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
    const QString name = QString::fromStdString(endpoint.empty() ? Config::default_ctrl_endpoint() : endpoint);
    QLocalSocket sock;
    sock.connectToServer(name, QIODevice::WriteOnly);
    if (!sock.waitForConnected(250)) return false;
    sock.write(cmd.data(), static_cast<qint64>(cmd.size()));
    sock.flush();
    sock.waitForBytesWritten(250);
    sock.disconnectFromServer();
    return true;
}

} // namespace wup
