// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026-2027 toasterbread001 and Sparkle Linux contributors

#include <iostream>
#include <curl/curl.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <archive.h>
#include <archive_entry.h>
#include "install.hpp"
#include <sys/mount.h>
#include <unistd.h>
const std::string SPRK_VERSION = "0.4-rc1";
namespace fs = std::filesystem;
using DepMap = std::unordered_map<std::string, std::vector<std::string>>;

static size_t write_cb(char *ptr, size_t size, size_t nmemb, void *stream)
{
    return fwrite(ptr, size, nmemb, (FILE *)stream);
}

static int copy_data(struct archive *ar, struct archive *aw)
{
    int r;
    const void *buff;
    size_t size;
#if ARCHIVE_VERSION_NUMBER >= 3000000
    int64_t offset;
#else
    off_t offset;
#endif
    for (;;) {
        r = archive_read_data_block(ar, &buff, &size, &offset);
        if (r == ARCHIVE_EOF)
            return ARCHIVE_OK;
        if (r != ARCHIVE_OK)
            return r;
        r = archive_write_data_block(aw, buff, size, offset);
        if (r != ARCHIVE_OK)
            return r;
    }
}

// Download a relative file (e.g. "deps.txt" or "htop.tar.zst") from mirrorlist.txt
bool download_from_mirrors(const std::string& rel_file, const fs::path& dest_path)
{
    std::ifstream file("/etc/sprk/mirrorlist.txt");
    std::string mirror;
    CURLcode result = CURLE_COULDNT_CONNECT;

    fs::create_directories(dest_path.parent_path());

    while (std::getline(file, mirror)) {
        if (mirror.empty()) continue;
        // Strip trailing slash from mirror URL if present
        while (!mirror.empty() && mirror.back() == '/') {
            mirror.pop_back();
        }
		for (int attempt = 0; attempt < 3; ++attempt) {
        CURL *curl = curl_easy_init();
        if (curl) {
            FILE *pagefile = fopen(dest_path.string().c_str(), "wb");
            if (pagefile) {
                std::string full_url = mirror + "/" + rel_file;
                curl_easy_setopt(curl, CURLOPT_URL, full_url.c_str());
                curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
                curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
		curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
		curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
		curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 10L);
		curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
                curl_easy_setopt(curl, CURLOPT_WRITEDATA, pagefile);
		curl_easy_setopt(curl, CURLOPT_USERAGENT, "sprk/0.3");
                result = curl_easy_perform(curl);
                fclose(pagefile);
            }
            curl_easy_cleanup(curl);

            if (result == CURLE_OK && fs::exists(dest_path) && fs::file_size(dest_path) > 0) {
                return true;
            }
            fs::remove(dest_path);
	    if (attempt < 2) sleep(2);
	    }
	}
    }
    return false;
}

// Fetch repo/deps.txt and parse into map: package -> dependencies
DepMap fetch_repo_deps(const std::string& root_dir)
{
    DepMap repo_deps;
    fs::path db_file = fs::path(root_dir) / "var/lib/sprk/deps.db";

    if (!download_from_mirrors("deps.txt", db_file)) {
        std::cout << "Warning: failed to download deps.txt\n";
        return repo_deps;
    }

    std::ifstream in(db_file);
    std::string line;
    while (std::getline(in, line)) {
        auto colon = line.find(':');
        if (colon == std::string::npos) continue;

        std::string pkg = line.substr(0, colon);
        std::istringstream iss(line.substr(colon + 1));
        std::vector<std::string> deps;
        std::string dep;
        while (iss >> dep) {
            deps.push_back(dep);
        }
        repo_deps[pkg] = std::move(deps);
    }
    return repo_deps;
}

// Download and extract single package into root_dir/var/pkg/<pkg_name>
bool download_and_extract(const std::string& pkg_name, const std::string& root_dir)
{
    fs::path pkg_dir = fs::path(root_dir) / "var/pkg" / pkg_name;
    fs::path archive_path = pkg_dir / (pkg_name + ".tar.zst");

    if (!download_from_mirrors(pkg_name + ".tar.zst", archive_path)) {
        std::cout << "Failed to download package: " << pkg_name << '\n';
        std::error_code ec; fs::remove(archive_path, ec); if (fs::is_empty(pkg_dir, ec)) fs::remove(pkg_dir, ec);
        return false;
    }

    struct archive_entry *entry;
    struct archive *a = archive_read_new();
    struct archive *ext = archive_write_disk_new();
    archive_read_support_format_all(a);
    archive_read_support_filter_all(a);
    archive_write_disk_set_options(ext, ARCHIVE_EXTRACT_TIME | ARCHIVE_EXTRACT_PERM | ARCHIVE_EXTRACT_FFLAGS);

    if (archive_read_open_filename(a, archive_path.string().c_str(), 10240) != ARCHIVE_OK) {
        std::cout << "Archive open error: " << archive_error_string(a) << '\n';
        archive_read_free(a);
        archive_write_free(ext);
        std::error_code ec; fs::remove(archive_path, ec); if (fs::is_empty(pkg_dir, ec)) fs::remove(pkg_dir, ec);
        return false;
    }

    for (;;) {
        int r = archive_read_next_header(a, &entry);
        if (r == ARCHIVE_EOF) break;
        if (r != ARCHIVE_OK) break;

        fs::path full_dest = pkg_dir / archive_entry_pathname(entry);
        archive_entry_set_pathname(entry, full_dest.string().c_str());
        const char* hl = archive_entry_hardlink(entry);
        if (hl && *hl) {
            fs::path full_hl = pkg_dir / hl;
            archive_entry_set_hardlink(entry, full_hl.string().c_str());
        }
        archive_write_header(ext, entry);
        copy_data(a, ext);
        archive_write_finish_entry(ext);
    }

    archive_read_close(a);
    archive_read_free(a);
    archive_write_close(ext);
    archive_write_free(ext);
    fs::remove(archive_path);
    return true;
}

// Recursively resolve dependencies and install packages
bool install_recursive(const std::string& pkg_name,
                       const DepMap& repo_deps,
                       std::unordered_set<std::string>& visited,
                       const std::string& root_dir)
{
    if (visited.count(pkg_name)) return true;
    visited.insert(pkg_name);

    fs::path pkg_dir = fs::path(root_dir) / "var/pkg" / pkg_name;
    if (fs::exists(pkg_dir / ".INSTALLED")) return true;

    // 1. Resolve dependencies listed in repo/deps.txt
    auto it = repo_deps.find(pkg_name);
    if (it != repo_deps.end()) {
        for (const auto& dep : it->second) {
                install_recursive(dep, repo_deps, visited, root_dir);
            }
        }

    // 2. Download and unpack package
    std::cout << "Installing " << pkg_name << "...\n";
    if (!download_and_extract(pkg_name, root_dir)) {
        return false;
    }

    // 3. Fallback: read local .DEPS file inside unpacked package
    fs::path local_deps = pkg_dir / ".DEPS";
    if (fs::exists(local_deps)) {
        std::ifstream df(local_deps);
        std::string dep;
        while (df >> dep) {
            if (!dep.empty()) {
                install_recursive(dep, repo_deps, visited, root_dir);
            }
        }
    }

    // 4. Create symlinks and run post-install hook
    install_package(pkg_name, root_dir);
    std::ofstream(pkg_dir / ".INSTALLED");
    return true;
}

// Bootstrap a root directory (-S /mnt/sparkle [pkgs...])
void strap_package(const std::string& target_root, const std::vector<std::string>& pkgs)
{
    fs::path root(target_root);
    std::cout << "Bootstrapping Sparkle Linux into " << root << "...\n";

    const std::vector<std::string> base_dirs = {
        "usr/bin", "usr/sbin", "usr/lib", "usr/include", "usr/share",
        "etc/sprk", "var/pkg", "var/lib/sprk",
        "boot", "dev", "home", "mnt", "opt", "proc", "root", "run", "sys", "tmp"
    };
    for (const auto& d : base_dirs) {
        fs::create_directories(root / d);
    }

    auto make_link = [](const fs::path& target, const fs::path& link) {
        if (!fs::exists(link) && !fs::is_symlink(link)) {
            fs::create_symlink(target, link);
        }
    };
    make_link("usr/bin", root / "bin");
    make_link("usr/bin", root / "sbin");
    make_link("usr/lib", root / "lib");
    make_link("usr/lib", root / "lib64");

    if (fs::exists("/etc/sprk/mirrorlist.txt")) {
        fs::copy_file("/etc/sprk/mirrorlist.txt",
                      root / "etc/sprk/mirrorlist.txt",
                      fs::copy_options::overwrite_existing);
    }
 // mounting /dev /proc
	mount("/dev", (root / "dev").string().c_str(), nullptr, MS_BIND | MS_REC, nullptr);
	mount ("proc", (root / "proc").string().c_str(), "proc", 0, nullptr);

    DepMap repo_deps = fetch_repo_deps(target_root);
    std::unordered_set<std::string> visited;
    for (const auto& pkg : pkgs) {
        install_recursive(pkg, repo_deps, visited, target_root);
    }

    if (fs::exists(root / "bin/sh") && fs::exists(root / "var/pkg")) {
    for (const auto& entry : fs::directory_iterator(root / "var/pkg")) {
        fs::path hook = entry.path() / ".POST_INSTALL";
        if (fs::exists(hook)) {
            std::string cmd = "chroot " + root.string() + " /bin/sh /var/pkg/" +      
		    	entry.path().filename().string() + "/.POST_INSTALL";
            std::system(cmd.c_str());
        }
    }
}

    umount((root / "proc").string().c_str());
    umount2((root / "dev").string().c_str(), MNT_DETACH);
    std::cout << "Bootstrap complete!\n";
}

int main(int argc, char *argv[])
{
        if (argc == 2 && (std::string(argv[1]) == "-v" || std::string(argv[1]) == "--version")) {
        std::cout << "sprk version " << SPRK_VERSION << " made by toasterbread001 and open source community\n";
        std::cout << "Github repo: https://github.com/Sparkle-Linux/Sparkle-Linux\n";
        std::cout << "License: GPL-3.0-or-later\n";
        return 0;
    }
	if (argc < 3) {
        std::cout << "Usage: sprk -I <pkg...> | -R <pkg> | -S <root_dir> [pkg...] | -v\n";
        return 1;
    }

    curl_global_init(CURL_GLOBAL_DEFAULT);
    std::string flag = argv[1];
    std::string arg2 = argv[2];
    int exit_code = 0;
	if (flag == "-R") {
        remove_package(arg2);
    } else if (flag == "-S") {
        std::vector<std::string> strap_pkgs;
        for (int i = 3; i < argc; ++i) {
            strap_pkgs.push_back(argv[i]);
        }
        if (strap_pkgs.empty()) {
            strap_pkgs = {"sprk", "bash", "fish"};
        }
        strap_package(arg2, strap_pkgs);
    } else if (flag == "-I") {
        DepMap repo_deps = fetch_repo_deps("/");
        std::unordered_set<std::string> visited;
        for (int i = 2; i < argc; ++i) {
            if (!install_recursive(argv[i], repo_deps, visited, "/")) {
                exit_code = 1;
                break;
            }
	}
    } else {
        std::cout << "Unknown flag: " << flag << '\n';
        exit_code = 1;
    }

    curl_global_cleanup();
    return exit_code;
}
