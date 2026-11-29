add_executable(draworever-live-server main.cpp)
target_link_libraries(draworever-live-server Qt${QT_MAJOR_VERSION}::Core Qt${QT_MAJOR_VERSION}::Network)
install(TARGETS draworever-live-server ${INSTALL_TARGETS_DEFAULT_ARGS})
