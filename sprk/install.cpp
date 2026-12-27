#include "install.hpp"
#include <system_error>
#include <filesystem>
#include <iostream>
#include <cstdlib>
#include <utility>
void install_package(const std::string& pkg_name, const std::string& root_dir) {

namespace fs = std::filesystem;

    fs::path root(root_dir);
    fs::path pkg_dir = root / "var/pkg" / pkg_name;
    fs::path internal_pkg_dir = fs::path("/var/pkg") / pkg_name;

	fs::create_directories(root / "usr/bin");
	fs::create_directories(root / "usr/lib");

    std::pair<fs::path, fs::path> links[] = {
		{root / "bin", "usr/bin"},
		{root / "sbin", "usr/bin"},
		{root / "lib", "usr/lib"},
		{root / "lib64", "usr/lib"},
		{root / "usr/sbin", "bin"}
	};
	for (const auto& [link_path, target] : links) {
    	std::error_code ec;
    	if (fs::symlink_status(link_path, ec).type() == fs::file_type::not_found) {
        fs::create_symlink(target, link_path, ec);
    }
}

    for (const auto& entry : fs::recursive_directory_iterator(pkg_dir)) {
        auto rel = fs::relative(entry.path(), pkg_dir);

        // Skip package metadata files so they are not linked into /
        if (rel == ".POST_INSTALL" || rel == ".DEPS") continue;

	if (rel == "bin" || rel == "sbin" || rel == "lib" || rel == "lib64" || rel == "usr/sbin") {
		continue;
	}

        // Where the symlink or directory will be created on the host filesystem
        fs::path dst = root / rel;

        // Target path inside the bootstrapped system (without root_dir prefix)
        fs::path link_target = internal_pkg_dir / rel;

        if (entry.is_symlink()) {
            fs::create_directories(dst.parent_path());
	    std::error_code ec;
	    fs::path real_target = fs::read_symlink(entry.path(), ec);
	    fs::remove(dst, ec);
	    fs::create_symlink(real_target, dst, ec);
        } else if (entry.is_regular_file()) {
		fs::create_directories(dst.parent_path());
		std::error_code ec;
		fs::remove(dst, ec);
		fs::create_symlink(link_target, dst, ec);
	} else if (entry.is_directory()) {
            fs::create_directories(dst);
        }
    }

    // Run post-install hook once after all files are linked
    fs::path hook = pkg_dir / ".POST_INSTALL";
    if (fs::exists(hook)) {
        if (root == "/") {
            std::system(("sh " + hook.string()).c_str());
        } else {
            std::system(("chroot " + root.string() + " /bin/sh /var/pkg/" + pkg_name + "/.POST_INSTALL").c_str());
        }
    }
}

void remove_package(const std::string& pkg_name)
	{
		std::error_code ec;
		std::filesystem::path pkg_dir = "/var/pkg/" + pkg_name;
		if (!std::filesystem::exists(pkg_dir))
		{
 		       	std::cout << "Package not installed!\n";
		        return;
    		}
	
    for (const auto& entry : std::filesystem::recursive_directory_iterator(pkg_dir))
    {
        if (entry.is_symlink() || entry.is_regular_file())
        {
            auto rel = std::filesystem::relative(entry.path(), pkg_dir);
	if (rel == ".POST_INSTALL" || rel == ".DEPS" ||
            rel == "bin" || rel == "sbin" || rel == "lib" || rel == "lib64" || rel == "usr/sbin") {
            continue;        	
	}
            auto target = std::filesystem::path("/") / rel;
            if (std::filesystem::is_symlink(target, ec))
                std::filesystem::remove(target, ec);
        }
    }

    std::filesystem::remove_all(pkg_dir, ec);
    std::cout << "Removed " << pkg_name << '\n';
}

