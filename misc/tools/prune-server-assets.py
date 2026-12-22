"""Trim DSH server assets the ULin Hub Qt client never loads.

Kept in parity with misc/docs/Archive/SERVER-ASSETS-TRIM.zh-CN.md:

  * @deepseek-ai/dsh-client-ui-*       (browser UI packages; minimal profile
                                        never mounts the dsh-web-app bundle)
  * @deepseek-ai/libreoffice-kit-win32-x64
                                        (server-side Office conversion)
  * *.d.ts / *.d.mts / *.d.cts / *.map / *.pdb
  * @deepseek-ai/*/src/                (0.3.0 ships TypeScript sources; runtime
                                        entries resolve through lib/)

The script is a dry run unless --apply is given. Before removing a client-ui
package it backs up its host half (package.json + lib/index.js) under
misc/prune-quarantine/client-ui-host-halves/<root-tag>/<package>/ so a missing
module can be restored precisely.

Usage (from the repository root):
  python misc/tools/prune-server-assets.py
  python misc/tools/prune-server-assets.py --apply
  python misc/tools/prune-server-assets.py --apply --tag assets
"""

import argparse
import os
import shutil


HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
QUARANTINE = os.path.join(REPO, "misc", "prune-quarantine", "client-ui-host-halves")

ROOTS = [
    ("assets", os.path.join(REPO, "assets", "storage", "server")),
    ("release", os.path.join(REPO, "x64", "Release", "resources", "server")),
    ("release-package", os.path.join(REPO, "misc", "release-package", "win64", "bin", "resources", "server")),
    ("linux-release", os.path.join(REPO, "x64", "Linux-x64", "release", "resources", "server")),
]

CLIENT_UI_PREFIX = "dsh-client-ui-"
LIBREOFFICE_PACKAGE = "libreoffice-kit-win32-x64"
BACKUP_FILES = ("package.json", os.path.join("lib", "index.js"))


def dir_size(path):
    total = 0
    count = 0
    for base, dirs, files in os.walk(path):
        dirs[:] = [d for d in dirs if d != ".git"]
        for name in files:
            try:
                total += os.path.getsize(os.path.join(base, name))
                count += 1
            except OSError:
                pass
    return total, count


def all_package_dirs(scope_dir):
    if not os.path.isdir(scope_dir):
        return []
    return sorted(
        os.path.join(scope_dir, name)
        for name in os.listdir(scope_dir)
        if os.path.isdir(os.path.join(scope_dir, name))
    )


def package_manifest(path):
    try:
        import json

        with open(os.path.join(path, "package.json"), "r", encoding="utf-8") as handle:
            return json.load(handle)
    except (OSError, ValueError):
        return {}


def backup_host_half(tag, package_dir, package_name):
    dest_root = os.path.join(QUARANTINE, tag, package_name)
    for rel in BACKUP_FILES:
        source = os.path.join(package_dir, rel)
        if not os.path.isfile(source):
            continue
        dest = os.path.join(dest_root, rel)
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        shutil.copy2(source, dest)


def format_mb(size):
    return "%.1f MB" % (size / (1024 * 1024))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--apply", action="store_true", help="actually delete; default is a dry run")
    parser.add_argument("--tag", default="", help="only process one root tag (assets/release/release-package/linux-release)")
    parser.add_argument("--limit", type=int, default=0, help="maximum number of client-ui packages to delete this run")
    args = parser.parse_args()

    if args.tag and args.tag not in dict(ROOTS):
        parser.error("unknown --tag %r; choose from %s" % (args.tag, ", ".join(tag for tag, _ in ROOTS)))

    grand_before = 0
    grand_after = 0
    for tag, server_dir in ROOTS:
        if args.tag and tag != args.tag:
            continue
        node_modules = os.path.join(server_dir, "node_modules")
        scope_dir = os.path.join(node_modules, "@deepseek-ai")
        if not os.path.isdir(scope_dir):
            print("[%s] skip: %s not found" % (tag, scope_dir))
            continue

        before_size, before_count = dir_size(node_modules)
        grand_before += before_size
        print("[%s] %s: %s, %d files" % (tag, node_modules, format_mb(before_size), before_count))

        packages = all_package_dirs(scope_dir)
        ui_packages = [p for p in packages if os.path.basename(p).startswith(CLIENT_UI_PREFIX)]
        if args.limit:
            ui_packages = ui_packages[: args.limit]
        libreoffice = os.path.join(scope_dir, LIBREOFFICE_PACKAGE)
        if not os.path.isdir(libreoffice):
            libreoffice = None

        ui_size = sum(dir_size(p)[0] for p in ui_packages)
        lo_size = dir_size(libreoffice)[0] if libreoffice else 0
        print("  client-ui packages: %d, %s" % (len(ui_packages), format_mb(ui_size)))
        if libreoffice:
            print("  libreoffice-kit-win32-x64: %s" % format_mb(lo_size))

        if not args.apply:
            print("  dry run: rerun with --apply to delete")
            continue

        for package_dir in ui_packages:
            package_name = os.path.basename(package_dir)
            backup_host_half(tag, package_dir, package_name)
            shutil.rmtree(package_dir)
        if libreoffice:
            shutil.rmtree(libreoffice)

        # Dead files: types, source maps and debug symbols.
        dead_files = 0
        dead_size = 0
        for base, dirs, files in os.walk(node_modules):
            for name in files:
                if not (
                    name.endswith((".d.ts", ".d.mts", ".d.cts", ".map"))
                    or name.lower().endswith(".pdb")
                ):
                    continue
                path = os.path.join(base, name)
                try:
                    dead_size += os.path.getsize(path)
                    os.remove(path)
                    dead_files += 1
                except OSError as error:
                    print("  warn: cannot remove %s: %s" % (path, error))
        print("  dead files: %d, %s" % (dead_files, format_mb(dead_size)))

        # @deepseek-ai/*/src is dead at runtime for these packages (main/exports
        # resolve through lib/). Never touch top-level node_modules/*/src: debug
        # and node-fetch use src/ as their real main entry.
        src_dirs = 0
        src_size = 0
        for package_dir in all_package_dirs(scope_dir):
            src_dir = os.path.join(package_dir, "src")
            if not os.path.isdir(src_dir):
                continue
            manifest = package_manifest(package_dir)
            if any(
                isinstance(manifest.get(field), str)
                and ("/src/" in manifest[field] or manifest[field].startswith("src/") or manifest[field].startswith("./src/"))
                for field in ("main", "module")
            ):
                print("  keep src (runtime entry): %s" % os.path.basename(package_dir))
                continue
            size, _ = dir_size(src_dir)
            shutil.rmtree(src_dir)
            src_dirs += 1
            src_size += size
        print("  @deepseek-ai/*/src dirs: %d, %s" % (src_dirs, format_mb(src_size)))

        after_size, after_count = dir_size(node_modules)
        grand_after += after_size
        print("  after: %s, %d files (freed %s)" % (
            format_mb(after_size),
            after_count,
            format_mb(max(0, before_size - after_size)),
        ))

    if args.apply:
        print("done; total %s -> %s" % (format_mb(grand_before), format_mb(grand_after)))
        print("quarantine: %s" % QUARANTINE)
    else:
        print("dry run complete; add --apply to delete")


if __name__ == "__main__":
    main()
