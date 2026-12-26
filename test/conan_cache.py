"""Verify external Qt selection and package reuse with a fresh Conan cache."""

import argparse
import json
import os
from pathlib import Path
import subprocess
from uuid import uuid4


ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("qt5", type=Path, help="host profile for an installed shared Qt 5.15 SDK")
    parser.add_argument("qt6", type=Path, help="host profile for an installed shared Qt 6 SDK")
    parser.add_argument("relocated_qt5", type=Path, help="Qt 5 profile with paths to an identical SDK at a new location")
    parser.add_argument("--build-profile", type=Path, required=True)
    args = parser.parse_args()

    work = ROOT / "build" / f"conan-cache-{uuid4().hex[:8]}"
    work.mkdir(parents=True)
    env = {**os.environ, "CONAN_HOME": str(work / "cache")}
    print(f"Conan logs and graphs: {work}", flush=True)

    def run(name, command, profile, *extra, error=None):
        graph = work / f"{name}.json"
        log = work / f"{name}.log"
        with log.open("wb") as stream:
            result = subprocess.run(
                ["conan", *command, "-pr:h", str(profile.resolve()), "-pr:b", str(args.build_profile.resolve()),
                 "--no-remote", "--format=json", "--out-file", str(graph), *extra],
                cwd=ROOT, env=env, stdout=stream, stderr=subprocess.STDOUT,
            )
        if error is not None:
            if result.returncode == 0 or error not in log.read_text(encoding="utf-8", errors="replace"):
                raise RuntimeError(f"{name}: expected '{error}', see {log}")
            print(f"{name}: rejected", flush=True)
            return None
        if result.returncode:
            raise RuntimeError(f"{name} failed, see {log}")
        nodes = list(json.loads(graph.read_text(encoding="utf-8"))["graph"]["nodes"].values())
        if any(node.get("name") == "qt" for node in nodes):
            raise RuntimeError(f"{name}: external Qt appeared as a Conan dependency")
        node = next(node for node in nodes if node.get("name") == "qsqlbuilder")
        print(f"{name}: {node['package_id']} ({node['binary']})", flush=True)
        return node

    qt5 = run("qt5", ["create", "."], args.qt5, "--build=missing")
    reference = qt5["ref"].split("#")[0]
    install = ["install", "--requires", reference, "-of", str(work / "install")]
    test = ["test", "test_package", reference]
    run("qt6-before-build", install, args.qt6, "--build=never", error="Missing prebuilt package")
    qt6 = run("qt6", ["create", "."], args.qt6, "--build=missing")
    again = run("qt5-again", test, args.qt5, "--build=never")
    moved = run("qt5-relocated", test, args.relocated_qt5, "--build=never")
    if qt5["package_id"] == qt6["package_id"] or any(
        node["binary"] != "Cache" or (node["package_id"], node["prev"]) != (qt5["package_id"], qt5["prev"])
        for node in (again, moved)
    ):
        raise RuntimeError("Qt 5 and 6 must have distinct IDs, and both Qt 5 tests must reuse the original binary")

    abi_tag = ["-o:h", "qsqlbuilder/*:qt_abi_tag=custom-abi"]
    run("qt5-custom-abi-before-build", install, args.qt5, *abi_tag, "--build=never", error="Missing prebuilt package")
    custom = run("qt5-custom-abi", ["create", "."], args.qt5, *abi_tag, "--build=missing")
    if custom["package_id"] == qt5["package_id"]:
        raise RuntimeError("A different Qt ABI tag must select a different binary")

    missing = f"tools.cmake.cmaketoolchain:extra_variables={{'QSQLBUILDER_QT_SDK_DIR': '{(work / 'missing').as_posix()}'}}"
    run("missing-sdk", install, args.qt5, "-c:h", missing, "--build=never", error="Selected external Qt SDK is missing")
    run("wrong-linkage", ["create", "."], args.qt5, "-o:h", "qsqlbuilder/*:qt_linkage=static",
        "--build=missing", error="expected STATIC_LIBRARY")
    run("wrong-version", ["create", "."], args.qt5, "-o:h", "qsqlbuilder/*:qt_version=5.15.99",
        "--build=missing", error="that exactly matches")


if __name__ == "__main__":
    main()
