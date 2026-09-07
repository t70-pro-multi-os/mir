find_package(GTest REQUIRED)

if(QT_VERSION_MAJOR EQUAL 6)
    pkg_check_modules(QTDBUSTEST REQUIRED IMPORTED_TARGET libqtdbustest-qt6)
    pkg_check_modules(QTDBUSMOCK REQUIRED IMPORTED_TARGET libqtdbusmock-qt6-1)
else()
    pkg_check_modules(QTDBUSTEST REQUIRED IMPORTED_TARGET libqtdbustest-1)
    pkg_check_modules(QTDBUSMOCK REQUIRED IMPORTED_TARGET libqtdbusmock-1)
endif()

if(NOT WITH_MIR2)
    # TODO: fix for Mir2
    add_subdirectory(framework)
endif()
add_subdirectory(mirserver)
add_subdirectory(modules)
