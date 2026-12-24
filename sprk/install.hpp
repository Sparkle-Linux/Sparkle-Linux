#pragma once
#include <string>

void install_package(const std::string& pkg_name, const std::string& root_dir = "/");
void remove_package(const std::string& pkg_name);

