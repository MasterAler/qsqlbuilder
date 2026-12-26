"""Check preloaded managed Qt targets with two offline CMakeDeps installations."""

import os
from pathlib import Path
import platform
import subprocess
from uuid import uuid4


ROOT = Path(__file__).resolve().parents[1]

QT_RECIPE = """
from conan import ConanFile

class FixtureQt(ConanFile):
    name = "qt"
    package_type = "header-library"

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "Qt6")
        for component in ("Core", "Sql"):
            info = self.cpp_info.components[component]
            info.set_property("cmake_target_name", f"Qt6::{component}")
            info.includedirs = []
            info.defines = ["QT_FIXTURE_" + str(self.version).replace(".", "_")]
"""

CONSUMER = """
cmake_minimum_required(VERSION 3.16)
project(ManagedQtPreload LANGUAGES NONE)

set(QT_VERSION_MAJOR 6)
set(QSQLBUILDER_CONAN_QT_PROVIDER conan)
set(QSQLBUILDER_CONAN_QT_VERSION 6.8.3)
set(QSQLBUILDER_CONAN_QT_LINKAGE shared)
set(QSqlBuilder_DIR "${CMAKE_CURRENT_BINARY_DIR}/package")
configure_file("${REPO}/cmake/QSqlBuilderConfig.cmake.in"
    "${QSqlBuilder_DIR}/QSqlBuilderConfig.cmake" @ONLY)
configure_file("${REPO}/cmake/QSqlBuilderConanQt.cmake"
    "${QSqlBuilder_DIR}/QSqlBuilderConanQt.cmake" COPYONLY)
file(WRITE "${QSqlBuilder_DIR}/QSqlBuilderTargets.cmake"
    "add_library(QSqlBuilder::QSqlBuilder INTERFACE IMPORTED)\n")

find_package(Qt6 CONFIG REQUIRED COMPONENTS Core Sql)
if(HIDE_QT_CONFIG)
    unset(Qt6_CONFIG)
endif()
foreach(component IN ITEMS Core Sql)
    get_target_property(before_${component} Qt6::${component} INTERFACE_COMPILE_DEFINITIONS)
endforeach()

find_package(QSqlBuilder CONFIG REQUIRED)
foreach(component IN ITEMS Core Sql)
    get_target_property(after Qt6::${component} INTERFACE_COMPILE_DEFINITIONS)
    if(NOT after STREQUAL before_${component} OR NOT after MATCHES "QT_FIXTURE_6_8_3")
        message(FATAL_ERROR "QSqlBuilder changed the preloaded Qt6::${component}: ${after}")
    endif()
endforeach()
"""


def main():
    work = ROOT / "build" / f"conan-preload-{uuid4().hex[:8]}"
    work.mkdir(parents=True)
    env = {**os.environ, "CONAN_HOME": str(work / "cache")}
    print(f"Conan preload logs: {work}", flush=True)

    def run(name, *command, error=None):
        result = subprocess.run(command, cwd=work, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        log = work / f"{name}.log"
        log.write_bytes(result.stdout)
        output = " ".join(result.stdout.decode(errors="replace").split())
        passed = result.returncode == 0 if error is None else result.returncode != 0 and error in output
        if not passed:
            raise RuntimeError(f"{name}: expected {error or 'success'}, see {log}")
        print(f"{name}: {'rejected' if error else 'passed'}", flush=True)

    profile = work / "profile"
    host_os = "Macos" if platform.system() == "Darwin" else platform.system()
    profile.write_text(f"[settings]\nos={host_os}\nbuild_type=Release\n", encoding="utf-8")
    recipe = work / "conanfile.py"
    recipe.write_text(QT_RECIPE, encoding="utf-8")
    profiles = ["-pr:h", str(profile), "-pr:b", str(profile)]
    for version in ("6.7.2", "6.8.3"):
        run(f"export-{version}", "conan", "export-pkg", str(recipe), f"--version={version}", *profiles, "-nr")
        run(f"install-{version}", "conan", "install", f"--requires=qt/{version}", *profiles,
            "-nr", "-g", "CMakeDeps", "-g", "CMakeToolchain", "-of", version)
    run("install-other-dir", "conan", "install", "--requires=qt/6.8.3", *profiles,
        "-nr", "-g", "CMakeDeps", "-of", "other-dir")

    (work / "CMakeLists.txt").write_text(CONSUMER, encoding="utf-8")
    for name, preload, error in (
        ("wrong-preload", "6.7.2", "preloaded Qt6 config"),
        ("wrong-preload-same-version", "other-dir", "preloaded Qt6 config"),
        ("selected-preload", "6.8.3", None),
        ("unknown-preload", "6.8.3", "cannot verify the preloaded Qt6 targets"),
    ):
        run(name, "cmake", "-S", str(work), "-B", str(work / name),
            "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_TOOLCHAIN_FILE={work / '6.8.3' / 'conan_toolchain.cmake'}",
            f"-DQt6_DIR={work / preload}", f"-DREPO={ROOT}", f"-DHIDE_QT_CONFIG={name == 'unknown-preload'}",
            error=error)


if __name__ == "__main__":
    main()
