"""Install QSqlBuilder from its vcpkg overlay port and run the SQLite consumer against it.

A clean manifest project is assembled from test/consumer: qsqlbuilder comes from the
overlay in ports/qsqlbuilder and Qt 6 from vcpkg, nothing else. The installed package is
checked for the license, the usage file and local paths of the build machine, and the
QSQLITE driver plugin is verified as loadable; then the consumer is built and run through
the vcpkg toolchain against the installed QSqlBuilder::QSqlBuilder target, after checking
that its configure resolved QSqlBuilder, Qt6, Qt6Core and Qt6Sql inside the vcpkg
install tree.
"""

import argparse
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path
from uuid import uuid4

ROOT = Path(__file__).resolve().parents[1]
OVERLAY = ROOT / "ports"
PORT = OVERLAY / "qsqlbuilder"
CONSUMER = ROOT / "test" / "consumer"
DEFAULT_TRIPLET = {"win32": "x64-windows", "linux": "x64-linux", "darwin": "arm64-osx"}[sys.platform]


def read_pin():
    text = (PORT / "portfile.cmake").read_text(encoding="utf-8")
    ref = re.search(r"^\s*REF\s+(\S+)\s*$", text, re.M)
    sha512 = re.search(r"^\s*SHA512\s+([0-9a-f]{128})\s*$", text, re.M)
    if not ref or not re.fullmatch(r"[0-9a-f]{40}", ref[1]):
        raise RuntimeError("portfile.cmake must pin REF to the full commit hash of the source archive")
    if not sha512:
        raise RuntimeError("portfile.cmake must pin the SHA512 of the source archive")
    return ref[1]


def installed_packages(status_file):
    # Feature stanzas of the same package carry no version.
    packages = {}
    for stanza in status_file.read_text(encoding="utf-8").split("\n\n"):
        fields = dict(line.split(": ", 1) for line in stanza.splitlines() if ": " in line)
        if "Version" not in fields:
            continue
        version = fields["Version"]
        if fields.get("Port-Version", "0") != "0":
            version += f"#{fields['Port-Version']}"
        packages[fields["Package"]] = version
    return packages


def local_paths(text, needles):
    hits = []
    for needle in needles:
        for form in {needle, needle.replace("\\", "/"), needle.replace("/", "\\")}:
            if form in text:
                hits.append(form)
    if os.name == "nt":
        hits += re.findall(r"(?<![A-Za-z])[A-Za-z]:[\\/][^\"\s\n]*", text)
    return sorted(set(hits))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--vcpkg-root", type=Path, required=True,
                        help="a vcpkg checkout with its bootstrapped vcpkg executable")
    parser.add_argument("--triplet", default=DEFAULT_TRIPLET,
                        help=f"target triplet (default: {DEFAULT_TRIPLET})")
    args = parser.parse_args()

    vcpkg_root = args.vcpkg_root.resolve()
    vcpkg = vcpkg_root / ("vcpkg.exe" if os.name == "nt" else "vcpkg")
    toolchain = vcpkg_root / "scripts" / "buildsystems" / "vcpkg.cmake"
    if not vcpkg.is_file() or not toolchain.is_file():
        parser.error(f"{vcpkg_root} is not a bootstrapped vcpkg checkout")
    triplet = args.triplet

    started = time.monotonic()
    work = ROOT / "build" / f"vcpkg-overlay-{uuid4().hex[:8]}"
    app = work / "app"
    installed = work / "vcpkg_installed"
    build = work / "build"
    logs = work / "logs"
    for directory in (app, logs):
        directory.mkdir(parents=True)
    print(f"Work directory: {work}", flush=True)

    def run(name, command, cwd=None, env=None):
        log = logs / f"{name}.log"
        clock = time.monotonic()
        with log.open("wb") as stream:
            result = subprocess.run([str(part) for part in command], cwd=cwd, env=env,
                                    stdout=stream, stderr=subprocess.STDOUT)
        print(f"{name}: {'ok' if result.returncode == 0 else 'FAILED'} "
              f"in {time.monotonic() - clock:.0f} s, log {log}", flush=True)
        if result.returncode:
            raise RuntimeError(f"{name} failed with exit code {result.returncode}, see {log}")
        return log.read_text(encoding="utf-8", errors="replace").replace("\r", "")

    # The pin names a commit; the port's version must be the one the CMake project of that
    # commit declares, which the installed package reports.
    ref = read_pin()
    port = json.loads((PORT / "vcpkg.json").read_text(encoding="utf-8"))

    # vcpkg applies the default features of a transitive port unless the top-level manifest
    # names the port, so the manifest repeats the port's own Qt request (qtbase with Core and
    # Sql, no defaults). An application does the same with the Qt modules it needs.
    manifest = {
        "name": "qsqlbuilder-overlay-smoke",
        "version": "0.0.0",
        "dependencies": ["qsqlbuilder", *port["dependencies"]],
    }
    configuration = {"overlay-ports": [OVERLAY.as_posix()]}
    (app / "vcpkg.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    (app / "vcpkg-configuration.json").write_text(json.dumps(configuration, indent=2) + "\n", encoding="utf-8")
    for name in ("CMakeLists.txt", "main.cpp"):
        (app / name).write_bytes((CONSUMER / name).read_bytes())

    # 1. Install from the overlay. Binary caches in VCPKG_BINARY_SOURCES apply as usual.
    log = run("install", [vcpkg, "install", "--triplet", triplet,
                          "--x-manifest-root", app, "--x-install-root", installed])
    built = re.findall(r"^Building (\S+?):" + triplet, log, re.M)
    restored = re.search(r"^Restored (\d+) package\(s\)", log, re.M)
    print(f"Built {len(built)} package(s): {', '.join(built) or 'none'}; "
          f"restored {restored[1] if restored else 0} from a binary cache", flush=True)

    # 2. What was installed: the recorded configuration.
    commit = subprocess.run(["git", "-C", str(vcpkg_root), "rev-parse", "HEAD"],
                            capture_output=True, text=True).stdout.strip() or "unknown"
    packages = installed_packages(installed / "vcpkg" / "status")
    if packages.get("qsqlbuilder") != port["version"] + ("#" + str(port["port-version"]) if port.get("port-version") else ""):
        raise RuntimeError(f"qsqlbuilder {port['version']} is not installed, got {packages.get('qsqlbuilder')}")
    print(f"vcpkg {commit}: " + ", ".join(f"{name} {version}" for name, version in sorted(packages.items())), flush=True)

    # 3. The installed package: license, usage, relocatable CMake package, header boundary.
    prefix = installed / triplet
    share = prefix / "share" / "qsqlbuilder"
    for relative in ("copyright", "usage", "QSqlBuilderConfig.cmake",
                     "QSqlBuilderConfigVersion.cmake", "QSqlBuilderTargets.cmake"):
        if not (share / relative).is_file():
            raise RuntimeError(f"{share / relative} is missing from the installed package")
    if "MIT License" not in (share / "copyright").read_text(encoding="utf-8"):
        raise RuntimeError(f"{share / 'copyright'} does not carry the MIT license")
    if not list((prefix / "lib").glob("*QSqlBuilder.*")):
        raise RuntimeError(f"the static library is missing from {prefix / 'lib'}")
    if not (prefix / "include" / "QSqlBuilder" / "QSqlBuilder.h").is_file():
        raise RuntimeError("the public headers are missing from the installed package")
    if (prefix / "debug" / "include").exists():
        raise RuntimeError("the debug tree carries a second copy of the headers")
    package_version = re.search(r"set\(PACKAGE_VERSION \"([^\"]+)\"\)",
                                (share / "QSqlBuilderConfigVersion.cmake").read_text(encoding="utf-8"))
    if not package_version or package_version[1] != port["version"]:
        raise RuntimeError(f"the installed CMake package reports version "
                           f"{package_version and package_version[1]}, the port declares {port['version']}")
    hits = local_paths("".join(path.read_text(encoding="utf-8") for path in share.glob("*.cmake")),
                       [str(vcpkg_root), str(work), "buildtrees"])
    if hits:
        raise RuntimeError(f"the installed CMake package embeds local paths: {hits}")

    # 4. The consumer against the installed package through the vcpkg toolchain.
    run("configure", ["cmake", "-S", app, "-B", build, f"-DCMAKE_TOOLCHAIN_FILE={toolchain.as_posix()}",
                      f"-DVCPKG_TARGET_TRIPLET={triplet}", f"-DVCPKG_INSTALLED_DIR={installed.as_posix()}",
                      "-DQSQLBUILDER_CONSUMER_MODE=installed", "-DCMAKE_BUILD_TYPE=Release"])
    cache = (build / "CMakeCache.txt").read_text(encoding="utf-8", errors="replace")
    # What the consumer's own configure resolved: the QSqlBuilder package and the Qt6,
    # Core and Sql configs it pulls in must all come from the selected vcpkg triplet.
    # The imported libraries follow their config files (_IMPORT_PREFIX is relative to
    # those), so an unrelated Qt SDK on the machine shows up here.
    resolved = {}
    for name in ("QSqlBuilder", "Qt6", "Qt6Core", "Qt6Sql"):
        found = re.search(rf"^{name}_DIR:[^=]*=(.*)$", cache, re.M)
        directory = found and Path(found[1].strip()).resolve()
        if not directory or prefix.resolve() not in directory.parents:
            raise RuntimeError(f"the consumer resolved {name} at "
                               f"{found and found[1].strip() or 'nothing'}, outside {prefix}")
        resolved[name] = directory.relative_to(prefix.resolve()).as_posix()
    print("Resolved under the vcpkg install tree: "
          + ", ".join(f"{name} <- {path}" for name, path in resolved.items()), flush=True)
    run("build", ["cmake", "--build", build, "--config", "Release", "--parallel"])

    # 5. The runtime plugin. QSQLITE ships with qtbase and stays in the Qt plugin
    #    directory; a static Qt would need the application to import it.
    plugins = prefix / "Qt6" / "plugins"
    drivers = [path for path in (plugins / "sqldrivers").glob("*qsqlite*")
               if path.suffix.lower() in (".dll", ".so", ".dylib")]
    if not drivers:
        raise RuntimeError(f"no loadable QSQLITE driver under {plugins / 'sqldrivers'}: a static Qt "
                           "triplet links the driver into the application with Q_IMPORT_PLUGIN, "
                           "which this smoke test does not cover")
    env = {**os.environ, "QT_PLUGIN_PATH": str(plugins)}
    # --no-tests=error: a consumer project that lost its test must fail here (ctest 3.26+).
    run("test", ["ctest", "--test-dir", build, "-C", "Release", "--output-on-failure", "--no-tests=error"],
        env=env)

    print(f"QSqlBuilder {port['version']} from {ref} installed with {', '.join(f'{n} {v}' for n, v in sorted(packages.items()) if n in ('qtbase', 'qsqlbuilder'))} "
          f"on {triplet}; license, usage, relocatable CMake package, headers, {drivers[0].name} "
          f"and the consumer passed in {time.monotonic() - started:.0f} s", flush=True)


if __name__ == "__main__":
    try:
        main()
    except RuntimeError as error:
        sys.exit(f"error: {error}")
