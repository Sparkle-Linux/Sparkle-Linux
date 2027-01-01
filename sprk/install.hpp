// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026-2027 toasterbread001 and Sparkle Linux contributors

#pragma once
#include <string>

void install_package(const std::string& pkg_name, const std::string& root_dir = "/");
void remove_package(const std::string& pkg_name);

