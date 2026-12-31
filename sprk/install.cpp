#include "install.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <iterator>
#include <fcntl.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unistd.h>
#include <utility>

namespace fs = std::filesystem;

static void prepare_root(const fs::path& root)
{
    fs::create_directories(root / "usr/lib");
    fs::create_directories(root / "usr/bin");
    fs::create_directories(root / "var/pkg");

    const std::pair<fs::path, fs::path> links[] = {
        {root / "bin", "usr/bin"}, {root / "lib", "usr/lib"},
        {root / "sbin", "usr/bin"}, {root / "lib64", "usr/lib"},
        {root / "usr/sbin", "bin"}, {root / "usr/lib64", "lib"}
    };
    for (const auto& [path, target] : links) {
        if (!fs::exists(fs::symlink_status(path))) {
            fs::create_symlink(target, path);
        } else if (!fs::is_directory(path)) {
            throw std::runtime_error("Expected a directory at " + path.string());
        }
    }
}

static bool skip_entry(const fs::path& rel)
{
    return rel == ".POST_INSTALL" || rel == ".DEPS" || rel == ".INSTALLED" ||
           rel == "bin" || rel == "sbin" || rel == "lib" || rel == "lib64" ||
           rel == "usr/sbin" || rel == "usr/lib64";
}

// Keep replaced entries in the same directory until this install succeeds.
// Linux renameat2 exchanges the new link and the previous file atomically.
struct LinkChanges {
    struct Entry { fs::path dst, backup; };
    std::vector<Entry> entries;
    bool committed = false;

    void place(const fs::path& target, const fs::path& dst, const fs::path& src = {}) {
        fs::create_directories(dst.parent_path());
        const auto status = fs::symlink_status(dst);
        const bool replace = fs::exists(status);
        if (replace && !fs::is_symlink(status) && !fs::is_regular_file(status))
            throw std::runtime_error("Cannot install package link at " + dst.string());
        auto tmp = (dst.parent_path() / (".sprk-link-" + std::to_string(entries.size()))).string();
        if (tmp == dst) throw std::runtime_error("Temporary link conflicts with " + dst.string());
        std::error_code ec;
        fs::create_symlink(target, tmp, ec);
        int fd = -1;
        if (ec) {
            if (src.empty() || fs::is_symlink(src) || ec == std::errc::file_exists)
                throw fs::filesystem_error("Cannot create package link", target, tmp, ec);
            // Reserve our own file before copying. A failed copy may leave partial data.
            tmp = (dst.parent_path() / ".sprk-copy-XXXXXX").string();
            fd = mkstemp(tmp.data());
            if (fd == -1)
                throw std::system_error(errno, std::generic_category(), "Cannot create temporary copy");
        }
        try {
            if (fd != -1) {
                if (close(fd) != 0)
                    throw std::system_error(errno, std::generic_category(), "Cannot close temporary copy");
                fs::copy_file(src, tmp, fs::copy_options::overwrite_existing);
            }
            entries.push_back({dst, replace ? fs::path(tmp) : fs::path{}});
            if (renameat2(AT_FDCWD, tmp.c_str(), AT_FDCWD, dst.c_str(),
                          replace ? RENAME_EXCHANGE : RENAME_NOREPLACE) != 0) {
                const int error = errno;
                entries.pop_back();
                throw std::system_error(error, std::generic_category(), "Cannot install package link " + dst.string());
            }
        } catch (...) {
            if (unlink(tmp.c_str()) != 0)
                std::cerr << "Cannot remove temporary file " << tmp << '\n';
            throw;
        }
    }

    ~LinkChanges() {
        for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
            std::error_code ec;
            if (committed) {
                if (!it->backup.empty()) fs::remove(it->backup, ec);
            } else if (it->backup.empty()) {
                fs::remove(it->dst, ec);
            } else {
                fs::rename(it->backup, it->dst, ec);
            }
            if (ec) std::cerr << "Cannot clean up " << it->dst << ": " << ec.message() << '\n';
        }
    }
};

static void link_package(const std::string& pkg_name, const fs::path& root, LinkChanges& changes)
{
    const fs::path pkg_dir = root / "var/pkg" / pkg_name;
    const fs::path internal_pkg_dir = fs::path("/var/pkg") / pkg_name;

    for (const auto& entry : fs::recursive_directory_iterator(pkg_dir)) {
        // fs::relative resolves aliases such as cc -> gcc before computing their name.
        const fs::path rel = entry.path().lexically_relative(pkg_dir);
        if (skip_entry(rel)) continue;
        const auto status = entry.symlink_status();
        if (fs::is_regular_file(status) || fs::is_symlink(status)) {
            changes.place(internal_pkg_dir / rel, root / rel, entry.path());
        } else if (fs::is_directory(status)) {
            fs::create_directories(root / rel);
        }
    }
}

static std::string quote(const fs::path& path)
{
    std::string result = "'";
    for (char c : path.string()) {
        if (c == '\'') result += "'\\''";
        else result += c;
    }
    return result + "'";
}

// Keep a receipt only until the batch commits. Compare the exact compressed
// bytes so that a changed package (including its hook) never reuses a receipt.
static bool same_archive(const fs::path& old, const fs::path& current)
{
    if (!fs::is_regular_file(fs::symlink_status(old)) ||
        fs::file_size(old) != fs::file_size(current)) return false;
    std::ifstream a(old, std::ios::binary), b(current, std::ios::binary);
    if (!a || !b) throw std::runtime_error("Cannot read hook receipt");
    using It = std::istreambuf_iterator<char>;
    return std::equal(It(a), It(), It(b), It());
}

void install_packages(const std::vector<std::string>& packages, const std::string& root_dir,
                      const std::string& staging)
{
    const fs::path root(root_dir);
    prepare_root(root);
    LinkChanges changes;
    for (const auto& pkg : packages) link_package(pkg, root, changes);

    const std::string cache = root == "/" ? "ldconfig" : "ldconfig -r " + quote(root);
    if (std::system(cache.c_str()) != 0)
        throw std::runtime_error("ldconfig failed for " + root_dir);

    const auto receipts = root / "var/lib/sprk/hooks";
    for (const auto& pkg : packages) {
        const fs::path hook = fs::path("/var/pkg") / pkg / ".POST_INSTALL";
        const auto status = fs::symlink_status(root / hook.relative_path());
        if (!fs::exists(status)) continue;
        if (!fs::is_regular_file(status)) throw std::runtime_error("Invalid hook for " + pkg);
        const auto archive = fs::path(staging) / (pkg + ".tar.zst");
        const auto receipt = receipts / pkg;
        std::string cmd = "sh " + quote(hook);
        if (root != "/") {
            // Absolute links inside the staged root must resolve inside the chroot.
            if (!fs::exists(fs::symlink_status(root / "usr/bin/sh")) &&
                 fs::exists(fs::symlink_status(root / "usr/bin/bash")))
                changes.place("bash", root / "usr/bin/sh");
            cmd = "chroot " + quote(root) + " /bin/sh " + quote(hook);
        }
        if (same_archive(receipt, archive)) continue;
        fs::create_directories(receipts);
        fs::remove(receipt);
        if (std::system(cmd.c_str()) != 0)
            throw std::runtime_error("Post-install hook failed for " + pkg);
        // var/lib and var/pkg may be on separate filesystems.
        fs::copy_file(archive, receipt);
    }
    for (const auto& pkg : packages) {
        const auto marker = root / "var/pkg" / pkg / ".INSTALLED";
        std::ofstream out(marker);
        out.close();
        if (!out) throw std::runtime_error("Cannot mark " + pkg + " as installed");
    }
    changes.committed = true;
    for (const auto& pkg : packages) {
        std::error_code ec;
        fs::remove(receipts / pkg, ec);
        if (ec) std::cerr << "Cannot clear hook receipt for " << pkg << ": " << ec.message() << '\n';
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
