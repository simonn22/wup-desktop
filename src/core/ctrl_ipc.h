// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <functional>
#include <string>

#include <QLocalServer>
#include <QObject>

#include "core/ctrl_state.h"

namespace wup {

// Cross-platform live control IPC (Unix domain socket on Linux, Named Pipe on Windows).
class CtrlIpcServer : public QObject {
    Q_OBJECT
public:
    explicit CtrlIpcServer(QObject* parent = nullptr);
    ~CtrlIpcServer() override;

    bool start(const std::string& endpoint, std::function<void(const std::string&)> on_command);
    void stop();

    static bool send_command(const std::string& cmd, const std::string& endpoint = {});

private:
    QLocalServer server_;
    std::function<void(const std::string&)> on_command_;
    std::string endpoint_;
};

} // namespace wup
