#!/usr/bin/env python3
import os, re, glob, subprocess, tempfile, shutil

BASE_GLIBC = {
    "libc.so", "libm.so", "libpthread.so", "libdl.so",
    "librt.so", "libresolv.so", "libutil.so", "libanl.so",
    "libnss_files.so", "libnss_dns.so", "libgcc_s.so", "libstdc++.so"
}

RUNTIME_DEPS = {
    "flatpak": ["bubblewrap"],
}

SONAME_MAP = {
    "libssl": "openssl", "libcrypto": "openssl",
    "libncurses": "ncurses", "libncursesw": "ncurses", "libtinfo": "ncurses",
    "libtinfow": "ncurses", "libpanel": "ncurses", "libpanelw": "ncurses",
    "libmenu": "ncurses", "libmenuw": "ncurses", "libform": "ncurses", "libformw": "ncurses",
    "libreadline": "readline", "libhistory": "readline",
    "libhogweed": "nettle", "libnettle": "nettle",
    "libcap": "libcap", "libarchive": "libarchive", "libz": "zlib", "liblzma": "xz", "libbz2": "bzip2",
    "libblkid": "util-linux", "libfdisk": "util-linux", "libmount": "util-linux",
    "libsmartcols": "util-linux", "libuuid": "util-linux",
    "libbfd": "binutils", "libctf": "binutils", "libctf-nobfd": "binutils",
    "libgprofng": "binutils", "libopcodes": "binutils", "libsframe": "binutils",
    "libgio-2.0": "glib", "libgmodule-2.0": "glib", "libgobject-2.0": "glib", "libgthread-2.0": "glib",
    "libwayland-client": "wayland", "libwayland-cursor": "wayland",
    "libwayland-server": "wayland", "libwayland-egl": "wayland",
    "libicudata": "icu", "libicuuc": "icu", "libicui18n": "icu", "libicuio": "icu",
    "libmagic": "file",
    "libudev": "systemd", "libsystemd": "systemd",
    "libcrypt": "libxcrypt",
    "libbrotlicommon": "brotli", "libbrotlidec": "brotli", "libbrotlienc": "brotli",
    "libgpg-error": "libgpg-error", "libassuan": "libassuan", "libgpgme": "gpgme",
    "libffi": "libffi", "libgmp": "gmp", "libmpfr": "mpfr", "libmpc": "mpc", "libisl": "isl",
    "libgnutls": "gnutls", "libp11-kit": "p11-kit", "libtasn1": "libtasn1",
    "libidn2": "libidn2", "libunistring": "libunistring", "libpsl": "libpsl",
    "libmnl": "libmnl", "libxtables": "iptables", "libseccomp": "libseccomp",
    "libtirpc": "libtirpc", "libelf": "elfutils", "libdw": "elfutils",
    "libgdbm": "gdbm", "libgdbm_compat": "gdbm",
    "libfuse3": "fuse3", "libxml2": "libxml2", "libxmlb": "libxmlb",
    "libpng16": "libpng", "libjpeg": "libjpeg-turbo", "libturbojpeg": "libjpeg-turbo",
    "libgdk_pixbuf-2.0": "gdk-pixbuf", "libjson-glib-1.0": "json-glib",
    "libpolkit-agent-1": "polkit", "libpolkit-gobject-1": "polkit",
    "libappstream": "appstream", "libostree-1": "ostree", "libglycin-1": "glycin",
    "libproc2": "procps-ng", "libonig": "oniguruma", "libpugixml": "pugixml",
    "libfyaml": "libfyaml", "libfl": "flex",
    "libX11": "libx11", "libX11-xcb": "libx11", "libXau": "libxau",
    "libXdmcp": "libxdmcp", "libXext": "libxext", "libXrender": "libxrender",
    "libxcb": "libxcb", "libxcb-render": "libxcb", "libxcb-shm": "libxcb",
    "libxkbcommon": "libxkbcommon",
}

repo_dir = os.path.dirname(os.path.abspath(__file__))
recipes_dir = os.path.join(repo_dir, "..", "recipes")
VALID_PKGS = set(os.listdir(recipes_dir)) if os.path.isdir(recipes_dir) else set()

def normalize_dep(name):
    if not name:
        return None
    if name in SONAME_MAP:
        return SONAME_MAP[name]
    if "lib" + name in SONAME_MAP:
        return SONAME_MAP["lib" + name]
    return name

def resolve_pkg_from_so(so_name, so_path):
    if so_path and os.path.exists(so_path):
        real = os.path.realpath(so_path)
        if real.startswith("/var/pkg/"):
            parts = real.split("/")
            if len(parts) >= 4:
                return parts[3]

    base = so_name.split(".so")[0]
    if base + ".so" in BASE_GLIBC or "ld-linux" in so_name or so_name.startswith(("linux-vdso", "linux-gate")):
        return None
    if not base.startswith("lib"):
        return None
    if base in SONAME_MAP:
        return SONAME_MAP[base]
    if base.startswith("libpcre2"):
        return "pcre2"
    if base.startswith("libpcre"):
        return "pcre"

    name = base[3:]
    name = re.sub(r"[-_][0-9]+(\.[0-9]+)*$", "", name)
    return normalize_dep(name.lower()) if name else None

index_lines = []

for pkg_path in sorted(glob.glob(os.path.join(repo_dir, "*.tar.zst"))): 
    pkg_name = os.path.basename(pkg_path).replace(".tar.zst", "")
    tmp = tempfile.mkdtemp()
    try:
        subprocess.run(["tar", "-I", "zstd", "-xf", pkg_path, "-C", tmp], check=True)
        deps = set(RUNTIME_DEPS.get(pkg_name, []))

        deps_file = os.path.join(tmp, ".DEPS")
        if os.path.exists(deps_file):
            for token in open(deps_file).read().split():
                mapped = normalize_dep(token)
                if mapped and mapped != pkg_name and (not VALID_PKGS or mapped in VALID_PKGS):
                    deps.add(mapped)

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
                    if "=>" not in line:
                        continue
                    parts = line.split()
                    so_name = parts[0]
                    so_path = parts[2] if len(parts) >= 3 and parts[2].startswith("/") else None
                    dep_pkg = resolve_pkg_from_so(so_name, so_path)
                    if dep_pkg and dep_pkg != pkg_name and (not VALID_PKGS or dep_pkg in VALID_PKGS):
                        deps.add(dep_pkg)

        deps_sorted = sorted(deps)
        deps_str = " ".join(deps_sorted)
        new_content = deps_str + ("\n" if deps_str else "")
        old_content = open(deps_file).read() if os.path.exists(deps_file) else None
        if old_content != new_content:
            with open(deps_file, "w") as df:
                df.write(new_content)
            subprocess.run(["tar", "-I", "zstd", "-cf", pkg_path, "-C", tmp, "."], check=True)
        index_lines.append(f"{pkg_name}: {deps_str}" if deps_str else f"{pkg_name}:")
    finally:
        shutil.rmtree(tmp)

with open(os.path.join(repo_dir, "deps.txt"), "w") as idx:
    idx.write("\n".join(index_lines) + "\n")
