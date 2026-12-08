// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include "core/ctrl_ipc.h"

#include <QLocalSocket>

#include "core/config.h"

namespace wup {

CtrlIpcServer::CtrlIpcServer(QObject* parent) : QObject(parent) {
    connect(&server_, &QLocalServer::newConnection, this, [this]() {
        while (QLocalSocket* sock = server_.nextPendingConnection()) {
            connect(sock, &QLocalSocket::readyRead, this, [this, sock]() {
                const QByteArray data = sock->readAll();
                if (!data.isEmpty() && on_command_) {
                    on_command_(data.toStdString());
                }
            });
            connect(sock, &QLocalSocket::disconnected, sock, &QObject::deleteLater);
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
