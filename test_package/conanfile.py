from pathlib import Path

from conan import ConanFile
from conan.tools.build import can_run
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.env import VirtualRunEnv


class QSqlBuilderTestPackage(ConanFile):
    settings = "os", "arch", "compiler", "build_type"
    test_type = "explicit"

    def requirements(self):
        self.requires(self.tested_reference_str)

    def layout(self):
        cmake_layout(self)

    def generate(self):
        CMakeDeps(self).generate()
        tc = CMakeToolchain(self)
        tc.user_presets_path = False
        tc.variables["QSQLBUILDER_CONSUMER_MODE"] = "installed"
        tc.generate()

    def build(self):
        consumer = Path(self.recipe_folder).parent / "test" / "consumer"
        cmake = CMake(self)
        cmake.configure(build_script_folder=consumer.as_posix())
        cmake.build()

    def test(self):
        if can_run(self):
            with VirtualRunEnv(self).vars().apply():
                CMake(self).ctest(cli_args=["--output-on-failure"])
