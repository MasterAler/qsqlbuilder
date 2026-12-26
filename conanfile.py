import re
from pathlib import Path
from shutil import copy2

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.build import check_min_cppstd
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import load

required_conan_version = ">=2.34"


class QSqlBuilderRecipe(ConanFile):
    name = "qsqlbuilder"
    package_type = "static-library"
    license = "MIT"
    url = "https://github.com/MasterAler/qsqlbuilder"
    description = "Small fluent SQL query builder for Qt/C++"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "qt_provider": ["external", "conan"],
        "qt_version": ["ANY"],
        "qt_linkage": ["shared", "static"],
        "qt_abi_tag": ["ANY"],
    }
    default_options = {
        "qt_provider": "external",
        "qt_version": "",
        "qt_linkage": "shared",
        "qt_abi_tag": "",
    }

    def set_version(self):
        project = load(self, Path(self.recipe_folder) / "CMakeLists.txt")
        version = re.search(r"project\(QSqlBuilder\s+VERSION\s+(\d+\.\d+\.\d+)", project)[1]
        if self.version is not None and str(self.version) != version:
            raise ConanInvalidConfiguration(f"QSqlBuilder's CMake version is {version}")
        self.version = version

    def export_sources(self):
        source_root = Path(self.recipe_folder)
        export_root = Path(self.export_sources_folder)
        patterns = (
            "CMakeLists.txt", "LICENSE", "cmake/*.cmake", "cmake/*.cmake.in",
            "include/QSqlBuilder/**/*.h", "sqlbuilder/CMakeLists.txt", "sqlbuilder/*.cpp", "sqlbuilder/*.h",
        )
        for pattern in patterns:
            for source in source_root.glob(pattern):
                destination = export_root / source.relative_to(source_root)
                destination.parent.mkdir(parents=True, exist_ok=True)
                copy2(source, destination)

    @property
    def _qt_major(self):
        return str(self.options.qt_version)[0]

    def configure(self):
        version = str(self.options.qt_version)
        if not re.fullmatch(r"(?:5\.15|6\.\d+)\.\d+", version):
            raise ConanInvalidConfiguration("Set qsqlbuilder/*:qt_version to an exact Qt 5.15.x or 6.x.y version")
        if self.options.qt_provider == "conan":
            self.options.rm_safe("qt_abi_tag")

    def requirements(self):
        if self.options.qt_provider == "conan":
            self.requires(
                f"qt/{self.options.qt_version}",
                transitive_headers=True,
                transitive_libs=True,
                package_id_mode="full_mode",
            )

    def _external_config_dir(self):
        qt = f"Qt{self._qt_major}"
        conf = "tools.cmake.cmaketoolchain:extra_variables"
        variables = self.conf.get(conf, default={}, check_type=dict)
        directory = variables.get("QSQLBUILDER_QT_SDK_DIR")
        if not isinstance(directory, str) or not Path(directory).is_absolute():
            raise ConanInvalidConfiguration(
                f"Set QSQLBUILDER_QT_SDK_DIR in {conf} to the absolute directory containing {qt}Config.cmake"
            )
        directory = Path(directory)
        for component in ("", "Core", "Sql"):
            package = qt + component
            component_dir = directory.parent / package if component else directory
            config = component_dir / f"{package}Config.cmake"
            if not config.is_file():
                raise ConanInvalidConfiguration(f"Selected external Qt SDK is missing {config}")
        return directory.resolve().as_posix()

    def validate(self):
        if self.settings.compiler.get_safe("cppstd"):
            check_min_cppstd(self, 17)
        if self.options.qt_provider == "external":
            self._external_config_dir()
        else:
            qt = self.dependencies["qt"]
            if str(qt.ref.version) != str(self.options.qt_version):
                raise ConanInvalidConfiguration("Conan-managed Qt must resolve to the exact requested version")
            if bool(qt.options.shared) != (self.options.qt_linkage == "shared"):
                raise ConanInvalidConfiguration("qsqlbuilder/*:qt_linkage must match the qt/*:shared option")

    def layout(self):
        cmake_layout(self)

    def generate(self):
        tc = CMakeToolchain(self)
        tc.variables["QSQLBUILDER_QT_MAJOR"] = self._qt_major
        tc.variables["QSQLBUILDER_BUILD_TESTS"] = False
        tc.variables["QSQLBUILDER_BUILD_INTEGRATION_TESTS"] = False
        tc.variables["QSQLBUILDER_CONAN_QT_PROVIDER"] = str(self.options.qt_provider)
        tc.variables["QSQLBUILDER_CONAN_QT_VERSION"] = str(self.options.qt_version)
        tc.variables["QSQLBUILDER_CONAN_QT_LINKAGE"] = str(self.options.qt_linkage)
        tc.variables["CMAKE_INSTALL_LIBDIR"] = "lib"
        tc.variables["CMAKE_POSITION_INDEPENDENT_CODE"] = str(self.settings.os) != "Windows"
        if self.options.qt_provider == "external":
            tc.variables["QSQLBUILDER_CONAN_QT_CONFIG_DIR"] = self._external_config_dir()
            tc.variables["CMAKE_TRY_COMPILE_CONFIGURATION"] = str(self.settings.build_type)
        else:
            CMakeDeps(self).generate()
            tc.variables["QSQLBUILDER_CONAN_QT_CONFIG_DIR"] = Path(self.generators_folder).as_posix()
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        CMake(self).install()

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "QSqlBuilder")
        self.cpp_info.set_property("cmake_find_mode", "none")
        self.cpp_info.builddirs = ["lib/cmake/QSqlBuilder"]
