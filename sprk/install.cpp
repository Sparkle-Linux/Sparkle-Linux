// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026-2027 toasterbread001 and Sparkle Linux contributors

/*
 * TODO
 * 1. Этап установки пакета после того как fetch.cpp засунул пакет
 * 2. Этап симлинка
 */
#include "install.hpp"
#include <filesystem>
#include <system_error>
#include <utility>
#include <iostream>
#include <cstdlib>

namespace fs = std::filesystem;
// Директории

	static void prepare_root(const fs::path& root) {
		std::error_code ec;
		fs::create_directories(root / "usr/lib", ec);
		fs::create_directories(root / "usr/bin", ec);
		fs::create_directories(root / "var/pkg", ec);
		
// Симлинки

		std::pair<fs::path, fs::path>links[] = { 
		{root / "bin", "usr/bin"},
		{root / "lib", "usr/lib"},
		{root / "sbin", "usr/bin"},
		{root / "lib64", "usr/lib"},
		{root / "usr/sbin", "bin"},
		{root / "usr/lib64", "lib"}
		};

		for (const auto& [link_path, target] : links)
			{
				auto status = fs::symlink_status(link_path, ec);
				if (!fs::is_symlink(status))
				{
					fs::remove(link_path, ec);
					fs::create_symlink(target, link_path, ec);
				}
			}
		}
// Этап линковки

	static void atomic_link(const fs::path& target, const fs::path& dst, const fs::path& real_src)
		{
			std::error_code ec;
			fs::create_directories(dst.parent_path(), ec);
			fs::path tmp = dst.string() + ".sprk_tmp";
			fs::remove_all(tmp, ec);
			fs::create_symlink(target, tmp, ec);
				if (ec) {
				fs::copy_file(real_src, tmp, fs::copy_options::overwrite_existing, ec);
					}
			fs::rename(tmp, dst, ec);
		}
	void install_package(const std::string& pkg_name, const std::string& root_dir)
	{
		std::error_code ec;
		fs::path root(root_dir);
		fs::path pkg_dir = root / "var/pkg" / pkg_name;
		fs::path internal_pkg_dir = fs::path("/var/pkg") / pkg_name;
		prepare_root(root);

		std::error_code iter_ec;
		for (const auto& entry: fs::recursive_directory_iterator(pkg_dir, fs::directory_options::skip_permission_denied, iter_ec))
		{
			auto rel = entry.path().lexically_relative(pkg_dir);
			std::string rel_str = rel.generic_string();
				if (rel == ".POST_INSTALL" || rel == ".DEPS" || rel == ".INSTALLED" || rel == "bin" || rel == "sbin" || rel == "lib" || rel == "lib64" || rel == "usr/sbin" || rel == "usr/lib64")
				{
					continue;
				}
				fs::path dst_rel = rel;
			if (rel_str.rfind("sbin/", 0) == 0) dst_rel = fs::path("usr/bin") / rel.filename();
				else if (rel_str.rfind("bin/", 0) == 0) dst_rel = fs::path("usr/bin") / rel.filename();
				else if (rel_str.rfind("usr/sbin/", 0) == 0) dst_rel = fs::path("usr/bin") / rel.filename();
				else if (rel_str.rfind("lib64/", 0) == 0) dst_rel = fs::path("usr/lib") / rel_str.substr(6);
				else if (rel_str.rfind("lib/", 0) == 0) dst_rel = fs::path("usr/lib") / rel_str.substr(4);
				else if (rel_str.rfind("usr/lib64/", 0) == 0) dst_rel = fs::path("usr/lib") / rel_str.substr(10);
			auto status = fs::symlink_status(entry.path(), ec);
			if (fs::is_regular_file(status) || fs::is_symlink(status))
			{
				atomic_link(internal_pkg_dir / rel, root / rel, entry.path());
			}
			else if (fs::is_directory(status))
			{
				if (!fs::is_symlink(fs::symlink_status(root / rel, ec)))
					fs::create_directories(root / rel, ec);
			}
		}
		if (root == "/")
			{
		std::system("ldconfig");
			}
		else
			{
    		std::system(("ldconfig -r " + root.string()).c_str());
			}

		fs::path hook = pkg_dir / ".POST_INSTALL";
		if (fs::exists(hook, ec))
		{
			if (root == "/")
			{
				std::system(("sh " + hook.string()).c_str());
			}
			else
			{
				if (fs::exists(root / "usr/bin/bash", ec) && !fs::exists(root / "usr/bin/sh", ec))
				{
					fs::create_symlink("bash", root / "usr/bin/sh", ec);
				}
				if (fs::exists(root / "bin/sh", ec))
				{
				std::system(("chroot " + root.string() + " /bin/sh /var/pkg/" + pkg_name + "/.POST_INSTALL").c_str());
				}
			}
		}
	}
	void remove_package(const std::string& pkg_name)
	{
		std::error_code ec;
		fs::path pkg_dir = fs::path("/var/pkg") / pkg_name;

		if (!fs::exists(pkg_dir, ec))
			{
			std::cout << "Package not installed!\n";
			return;
			}
		std:: error_code iter_ec;
		for (const auto& entry : fs::recursive_directory_iterator(pkg_dir, fs::directory_options::skip_permission_denied, iter_ec))
			{
				auto rel = entry.path().lexically_relative(pkg_dir);
			std::string rel_str = rel.generic_string();
				if (rel == ".POST_INSTALL" || rel == ".DEPS" || rel == ".INSTALLED" || rel == "bin" || rel == "sbin" || rel == "lib" || rel == "lib64" || rel == "usr/sbin" || rel == "usr/lib64")
				{
					continue;
				}
				auto status = fs::symlink_status(entry.path(), ec);
				if (fs::is_regular_file(status) || fs::is_symlink(status))
				{
					fs::path target = fs::path("/") / rel;
					if (fs::is_symlink(fs::symlink_status(target, ec)) &&
					    fs::read_symlink(target, ec) == pkg_dir / rel)
						{
							fs::remove(target, ec);
						}
				}
			}
		fs::remove_all(pkg_dir, ec);
		std::cout << "Removed " << pkg_name << '\n';
	}
