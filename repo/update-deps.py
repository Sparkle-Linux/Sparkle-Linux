#!/usr/bin/env python3
import os, re, glob, subprocess, tempfile, shutil

# Core glibc/kernel virtual objects present on every Linux system
BASE_GLIBC = {
    "libc.so", "libm.so", "libpthread.so", "libdl.so",
    "librt.so", "libresolv.so", "libutil.so", "libanl.so",
    "libnss_files.so", "libnss_dns.so", "libgcc_s.so", "libstdc++.so"
}

# Explicit runtime CLI dependencies not linked via ELF DT_NEEDED
RUNTIME_DEPS = {
    "flatpak": ["bubblewrap"],
}

def resolve_pkg_from_so(so_name, so_path):
    # 1. Check if the library belongs to a package installed in /var/pkg
    if so_path and os.path.exists(so_path):
        real = os.path.realpath(so_path)
        if real.startswith("/var/pkg/"):
            parts = real.split("/")
            if len(parts) >= 4:
                return parts[3]

    # 2. Strip .so version suffix (e.g. libfoo-1.2.so.3 -> libfoo-1.2)
    base = so_name.split(".so")[0]
    if base + ".so" in BASE_GLIBC or "ld-linux" in so_name or so_name.startswith("linux-vdso"):
        return None

    # 3. Normalize common library sonames to upstream package names
    if base in ("libssl", "libcrypto"):
        return "openssl"
    if base in ("libncurses", "libncursesw", "libtinfo", "libtinfow", "libpanel", "libmenu", "libform"):
        return "ncurses"
    if base in ("libreadline", "libhistory"):
        return "readline"
    if base in ("libhogweed", "libnettle"):
        return "nettle"
    if base == "libcap":
        return "libcap"
    if base == "libz":
        return "zlib"
    if base == "liblzma":
        return "xz"
    if base == "libbz2":
        return "bzip2"
    if base.startswith("libpcre2"):
        return "pcre2"
    if base.startswith("libpcre"):
        return "pcre"

    # 4. Generic fallback: strip leading "lib" and trailing ABI/version digits (e.g. libglib-2.0 -> glib)
    name = base[3:] if base.startswith("lib") else base
    name = re.sub(r"[-_][0-9]+(\.[0-9]+)*$", "", name)
    return name.lower() if name else None

repo_dir = os.path.dirname(os.path.abspath(__file__))
index_lines = []

for pkg_path in sorted(glob.glob(os.path.join(repo_dir, "*.tar.zst"))):
    pkg_name = os.path.basename(pkg_path).replace(".tar.zst", "")
    tmp = tempfile.mkdtemp()
    try:
        subprocess.run(["tar", "-I", "zstd", "-xf", pkg_path, "-C", tmp], check=True)
        deps = set(RUNTIME_DEPS.get(pkg_name, []))

        # Keep existing manual dependencies from .DEPS
        deps_file = os.path.join(tmp, ".DEPS")
        if os.path.exists(deps_file):
            for token in open(deps_file).read().split():
                if token != pkg_name and "ld-linux" not in token and token != "cap":
                    deps.add(token)

        # Scan all ELF binaries and libraries inside the package
        for root, _, files in os.walk(tmp):
            for f in files:
                fp = os.path.join(root, f)
                if os.path.islink(fp) or not os.path.isfile(fp):
                    continue
                with open(fp, "rb") as bf:
                    if bf.read(4) != b"\x7fELF":
                        continue
                out = subprocess.run(["ldd", fp], capture_output=True, text=True).stdout
                for line in out.splitlines():
                    line = line.strip()
                    if not line:
                        continue
                    parts = line.split()
                    so_name = parts[0]
                    so_path = parts[2] if len(parts) >= 3 and parts[1] == "=>" and parts[2].startswith("/") else None
                    dep_pkg = resolve_pkg_from_so(so_name, so_path)
                    if dep_pkg and dep_pkg != pkg_name:
                        deps.add(dep_pkg)

        deps_sorted = sorted(deps)
        deps_str = " ".join(deps_sorted)
        new_content = deps_str + (chr(10) if deps_str else "")
        old_content = open(deps_file).read() if os.path.exists(deps_file) else None
        if old_content != new_content:
            with open(deps_file, "w") as df:
                df.write(new_content)
            subprocess.run(["tar", "-I", "zstd", "-cf", pkg_path, "-C", tmp, "."], check=True)
        index_lines.append(f"{pkg_name}: {deps_str}" if deps_str else f"{pkg_name}:")
    finally:
        shutil.rmtree(tmp)

with open(os.path.join(repo_dir, "deps.txt"), "w") as idx:
    idx.write(chr(10).join(index_lines) + chr(10))
