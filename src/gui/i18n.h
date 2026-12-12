// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <QString>
#include <string>

namespace wup::i18n {

std::string detect();
void set_language(const std::string& code);
std::string current();
QString tr(const char* spanish_text);
QString tr(const std::string& spanish_text);

} // namespace wup::i18n
