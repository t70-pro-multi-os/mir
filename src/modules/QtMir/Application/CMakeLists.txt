include(UseLttngGenTp)

file(GLOB QMLMIRPLUGIN_SRC CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/*.h
    ${CMAKE_CURRENT_SOURCE_DIR}/lal/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/lal/*.h
)

# plugin.cpp needs to go into the plugin library
list(REMOVE_ITEM QMLMIRPLUGIN_SRC ${CMAKE_CURRENT_SOURCE_DIR}/plugin.cpp)

# Make the backing library static, we don't want to ship it separately
add_library(qtmirapplicationplugin MODULE)
qt_add_qml_module(qtmirapplication STATIC
    URI QtMir.Application
    VERSION 0.1
    PLUGIN_TARGET qtmirapplicationplugin
    SOURCES ${QMLMIRPLUGIN_SRC}
)

if(QT_VERSION_MAJOR EQUAL 5)
    target_sources(qtmirapplicationplugin PRIVATE plugin.cpp)
endif()

set_target_properties(qtmirapplication PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_lttng_tracepoints(qtmirapplication tracepoints.tp)

target_include_directories(qtmirapplication PUBLIC ${CMAKE_SOURCE_DIR}/src/modules)

target_link_libraries(qtmirapplication PUBLIC
    qtmirserver
    PkgConfig::GLIB
    PkgConfig::GSETTINGS_QT
    PkgConfig::LOMIRI_APP_LAUNCH
    PkgConfig::MIRSERVER
    Qt::Core
    Qt::DBus
    Qt::GuiPrivate
    Qt::Qml
    Qt::QmlPrivate
    Qt::Quick
    Qt::QuickPrivate
)

if(NOT WITH_MIR2)
    target_link_libraries(qtmirapplication PRIVATE PkgConfig::MIRRENDERERGLDEV)
endif()

install(TARGETS qtmirapplicationplugin DESTINATION ${QML_MODULE_INSTALL_DIR}/QtMir/Application)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/qmldir DESTINATION ${QML_MODULE_INSTALL_DIR}/QtMir/Application)
if(QT_VERSION_MAJOR EQUAL 6)
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/qtmirapplication.qmltypes DESTINATION ${QML_MODULE_INSTALL_DIR}/QtMir/Application)
endif()
install(FILES com.canonical.qtmir.gschema.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/glib-2.0/schemas)
