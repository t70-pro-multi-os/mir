# Treating lomiri-shell-application as a header-only library with Qt objects
# in them turns out not to be so straightforward since we need to make sure
# that moc runs (once!) on them and that we register the QML types where needed.
# I've resorted to building an object library with the mocs here and linking it
# into qtmirserver (which pretty much everything else depends on). The QML types
# are then registered as foreign types where needed.

file(GLOB LOMIRI_SHELL_APPLICATION_HEADERS CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/lomiri/shell/application/*.h
)

add_library(lomiri-shell-application OBJECT ${LOMIRI_SHELL_APPLICATION_HEADERS})

target_include_directories(lomiri-shell-application PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

target_link_libraries(lomiri-shell-application PUBLIC
    Qt::Core
    Qt::Gui
    Qt::Quick
)

configure_file(lomiri-shell-application.pc.in
    ${CMAKE_CURRENT_BINARY_DIR}/lomiri-shell-application.pc
    @ONLY
)

install(
    DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/lomiri
    DESTINATION ${CMAKE_INSTALL_FULL_INCLUDEDIR}/lomiri-shell-api
)

install(
    FILES ${CMAKE_CURRENT_BINARY_DIR}/lomiri-shell-application.pc
    DESTINATION ${CMAKE_INSTALL_DATADIR}/pkgconfig
)
