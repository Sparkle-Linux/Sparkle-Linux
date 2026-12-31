#include <iostream>
#include <curl/curl.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <memory>
#include <system_error>
#include <stdexcept>
#include <archive.h>
#include <archive_entry.h>
#include "install.hpp"
#include <sys/mount.h>
#include <fcntl.h>
#include <unistd.h>
const std::string SPRK_VERSION = "0.3.2-rc1";
namespace fs = std::filesystem;
using DepMap = std::unordered_map<std::string, std::vector<std::string>>;

static size_t write_cb(char *ptr, size_t size, size_t nmemb, void *stream)
{
    return fwrite(ptr, 1, size * nmemb, static_cast<FILE *>(stream));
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

    fs::create_directories(dest_path.parent_path());

    while (std::getline(file, mirror)) {
        if (mirror.empty()) continue;
        // Strip trailing slash from mirror URL if present
        while (!mirror.empty() && mirror.back() == '/') {
            mirror.pop_back();
        }
		for (int attempt = 0; attempt < 3; ++attempt) {
        CURLcode result = CURLE_COULDNT_CONNECT;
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
                if (fclose(pagefile) != 0) result = CURLE_WRITE_ERROR;
            } else {
                curl_easy_cleanup(curl);
                return false;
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
    if (!in) throw std::runtime_error("Cannot open " + db_file.string());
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
    if (in.bad()) throw std::runtime_error("Cannot read " + db_file.string());
    return repo_deps;
}

static bool valid_package_name(const std::string& name)
{
    return !name.empty() && name != "." && name != ".." &&
           name.find('/') == std::string::npos && name.find('\0') == std::string::npos;
}

static bool valid_entry_path(const fs::path& path)
{
    if (path.empty() || path.is_absolute()) return false;
    for (const auto& component : path) {
        if (component == ".." || component == ".INSTALLED") return false;
    }
    return true;
}

static bool extract_archive(const fs::path& archive_path, const fs::path& pkg_dir)
{
    std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
    std::unique_ptr<archive, decltype(&archive_write_free)> writer(archive_write_disk_new(), archive_write_free);
    auto* a = reader.get();
    auto* ext = writer.get();
    if (!a || !ext) return false;
    archive_read_support_format_all(a);
    archive_read_support_filter_all(a);
    if (archive_write_disk_set_options(ext, ARCHIVE_EXTRACT_TIME | ARCHIVE_EXTRACT_PERM |
            ARCHIVE_EXTRACT_FFLAGS | ARCHIVE_EXTRACT_SECURE_SYMLINKS |
            ARCHIVE_EXTRACT_SECURE_NODOTDOT) != ARCHIVE_OK) return false;
    if (archive_read_open_filename(a, archive_path.c_str(), 10240) != ARCHIVE_OK) {
        std::cerr << "Archive open error: " << archive_error_string(a) << '\n';
        return false;
    }

    // Resolve only the existing staging directory, never a path from the archive.
    const auto base = fs::canonical(pkg_dir);
    archive_entry* entry;
    bool has_payload = false;
    for (;;) {
        int r = archive_read_next_header(a, &entry);
        if (r == ARCHIVE_EOF) break;
        if (r != ARCHIVE_OK) return false;

        const char* name = archive_entry_pathname(entry);
        if (!name) return false;
        const fs::path rel(name);
        if (!valid_entry_path(rel)) return false;
        archive_entry_set_pathname(entry, (base / rel).c_str());
        if (const char* hardlink = archive_entry_hardlink(entry)) {
            if (!valid_entry_path(hardlink)) return false;
            archive_entry_set_hardlink(entry, (base / hardlink).c_str());
        }
        if (archive_write_header(ext, entry) != ARCHIVE_OK ||
            copy_data(a, ext) != ARCHIVE_OK ||
            archive_write_finish_entry(ext) != ARCHIVE_OK) return false;
        const auto path = rel.lexically_normal();
        if (path != ".DEPS" && path != ".POST_INSTALL" &&
            (archive_entry_filetype(entry) == AE_IFREG || archive_entry_filetype(entry) == AE_IFLNK))
            has_payload = true;
    }
    const int read_status = archive_read_close(a);
    const int write_status = archive_write_close(ext);
    if (read_status != ARCHIVE_OK || write_status != ARCHIVE_OK) return false;
    if (has_payload) return true;

    // A metadata-only package must actually bring in a dependency.
    const auto deps = pkg_dir / ".DEPS";
    if (!fs::is_regular_file(fs::symlink_status(deps))) return false;
    std::ifstream in(deps);
    std::string dep;
    while (in >> dep) {
        if (dep != pkg_dir.filename()) return true;
    }
    return false;
}

// Keep downloads and incomplete trees out of the live package namespace.
struct Staging {
    fs::path path;
    explicit Staging(const fs::path& root) {
        const auto dir = root / "var/pkg";
        fs::create_directories(dir);
        auto pattern = (dir / ".sprk-XXXXXX").string();
        if (!mkdtemp(pattern.data()))
            throw std::system_error(errno, std::generic_category(), "Creating package staging area");
        path = pattern;
    }
    ~Staging() {
        std::error_code ec;
        fs::remove_all(path, ec);
        if (ec) std::cerr << "Could not remove staging directory " << path << ": " << ec.message() << '\n';
    }
};

// A back-edge ends recursion only. Both -I and -S must resolve the entire
// requested closure before exposing links, running hooks or writing markers.
struct InstallBatch {
    const fs::path root;
    const DepMap& repo;
    Staging stage;
    std::unordered_set<std::string> visited;
    std::vector<std::string> pending;

    InstallBatch(const std::string& dir, const DepMap& deps)
        : root(dir), repo(deps), stage(root) {}

    void resolve(const std::string& pkg) {
        if (!valid_package_name(pkg)) throw std::runtime_error("Invalid package name: " + pkg);
        if (!visited.insert(pkg).second) return;
        const auto current = root / "var/pkg" / pkg;
        const auto state = fs::symlink_status(current);
        if (fs::exists(state)) {
            if (fs::is_directory(state) && fs::is_regular_file(fs::symlink_status(current / ".INSTALLED")))
                return;
            throw std::runtime_error("Unregistered package directory: " + current.string());
        }

        auto it = repo.find(pkg);
        if (it != repo.end()) {
            for (const auto& dep : it->second) resolve(dep);
        }
        const auto archive = stage.path / (pkg + ".tar.zst");
        const auto payload = stage.path / "payload" / pkg;
        if (!download_from_mirrors(pkg + ".tar.zst", archive))
            throw std::runtime_error("Failed to download package: " + pkg);
        fs::create_directories(payload);
        if (!extract_archive(archive, payload))
            throw std::runtime_error("Failed to extract package: " + pkg);

        const auto deps = payload / ".DEPS";
        if (fs::exists(fs::symlink_status(deps))) {
            if (!fs::is_regular_file(fs::symlink_status(deps)))
                throw std::runtime_error("Invalid .DEPS for " + pkg);
            std::ifstream in(deps);
            std::string dep;
            while (in >> dep) resolve(dep);
            if (!in.eof() || in.bad()) throw std::runtime_error("Cannot read " + deps.string());
        }
        if (!fs::exists(fs::symlink_status(payload / ".POST_INSTALL"))) fs::remove(archive);
        pending.push_back(pkg);
    }

    void install(const std::vector<std::string>& packages) {
        for (const auto& pkg : packages) resolve(pkg);
        if (pending.empty()) return;
        std::size_t activated = 0;
        try {
            for (const auto& pkg : pending) {
                const auto dst = root / "var/pkg" / pkg;
                // Refuse even an empty directory created while we were downloading.
                if (renameat2(AT_FDCWD, (stage.path / "payload" / pkg).c_str(),
                              AT_FDCWD, dst.c_str(), RENAME_NOREPLACE) != 0)
                    throw std::system_error(errno, std::generic_category(), "Cannot activate " + pkg);
                ++activated;
            }
            install_packages(pending, root.string(), stage.path.string());
        } catch (...) {
            // These trees were absent before this attempt. Move them back to
            // staging so no previous marker or script leaks into the retry.
            while (activated) {
                const auto& pkg = pending[--activated];
                std::error_code ec;
                fs::rename(root / "var/pkg" / pkg, stage.path / "payload" / pkg, ec);
                if (ec) std::cerr << "Cleanup failed for " << pkg << ": " << ec.message() << '\n';
            }
            throw;
        }
    }
};

// Bootstrap a root directory (-S /mnt/sparkle [pkgs...])
bool strap_package(const std::string& target_root, const std::vector<std::string>& pkgs)
{
    fs::path root(target_root);
    std::cout << "Bootstrapping Sparkle Linux into " << root << "...\n";

    const std::vector<std::string> base_dirs = {
        "usr/bin", "usr/lib", "usr/include", "usr/share",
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

    if (fs::exists("/etc/sprk/mirrorlist.txt") &&
        !fs::exists(fs::symlink_status(root / "etc/sprk/mirrorlist.txt"))) {
        fs::copy_file("/etc/sprk/mirrorlist.txt",
                      root / "etc/sprk/mirrorlist.txt",
                      fs::copy_options::overwrite_existing);
    }
    const fs::path dev = root / "dev";
    const fs::path proc = root / "proc";
    if (mount("/dev", dev.c_str(), nullptr, MS_BIND | MS_REC, nullptr) != 0) {
        std::perror("Cannot mount /dev");
        return false;
    }
    bool ok = mount("proc", proc.c_str(), "proc", 0, nullptr) == 0;
    if (!ok) {
        std::perror("Cannot mount /proc");
    } else {
        try {
            const DepMap repo_deps = fetch_repo_deps(target_root);
            InstallBatch(target_root, repo_deps).install(pkgs);
        } catch (const std::exception& e) {
            std::cerr << "Bootstrap failed: " << e.what() << '\n';
            ok = false;
        }
        if (umount(proc.c_str()) != 0) {
            std::perror("Cannot unmount /proc");
            ok = false;
        }
    }
    if (umount2(dev.c_str(), MNT_DETACH) != 0) {
        std::perror("Cannot unmount /dev");
        ok = false;
    }
    if (ok) std::cout << "Bootstrap complete!\n";
    return ok;
}

static int run(int argc, char *argv[])
{
    if (argc == 2 && (std::string(argv[1]) == "-v" || std::string(argv[1]) == "--version")) {
        std::cout << "sprk version " << SPRK_VERSION << " made by toasterbread001\n";
        std::cout << "Github repo: https://github.com/Sparkle-Linux/Sparkle-Linux\n";
        return 0;
    }
    if (argc < 3) {
        std::cout << "Usage: sprk -I <pkg...> | -R <pkg> | -S <root_dir> [pkg...] | -v\n";
        return 1;
    }

    std::string flag = argv[1];
    std::string arg2 = argv[2];
    int exit_code = 0;
    if (flag == "-R") {
        if (!valid_package_name(arg2)) throw std::runtime_error("Invalid package name");
        remove_package(arg2);
    } else if (flag == "-S") {
        std::vector<std::string> strap_pkgs;
        for (int i = 3; i < argc; ++i) {
            strap_pkgs.push_back(argv[i]);
        }
        if (strap_pkgs.empty()) {
            strap_pkgs = {"sprk", "bash", "fish"};
        }
        if (!strap_package(arg2, strap_pkgs)) exit_code = 1;
    } else if (flag == "-I") {
        DepMap repo_deps = fetch_repo_deps("/");
        for (int i = 2; i < argc; ++i)
            InstallBatch("/", repo_deps).install({argv[i]});
    } else {
        std::cout << "Unknown flag: " << flag << '\n';
        exit_code = 1;
    }

    return exit_code;
}

int main(int argc, char *argv[])
{
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        std::cerr << "Failed to initialize curl\n";
        return 1;
    }
    int exit_code = 1;
    try {
        exit_code = run(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << "sprk: " << e.what() << '\n';
    }
    curl_global_cleanup();
    return exit_code;
}
