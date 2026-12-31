#pragma once
#include <string>
#include <vector>

void install_packages(const std::vector<std::string>& packages, const std::string& root_dir,
                      const std::string& staging);
void remove_package(const std::string& pkg_name);
