project(ProjectApolloMultiplayer)

set(INCLUDE_DIRS
    ${NASSP_SOURCE_ROOT}/src_aux
    ${NASSP_SOURCE_ROOT}/src_csm
    ${NASSP_SOURCE_ROOT}/src_mfd
    ${NASSP_SOURCE_ROOT}/src_launch
    ${NASSP_SOURCE_ROOT}/src_lm
    ${NASSP_SOURCE_ROOT}/src_rtccmfd
    ${NASSP_SOURCE_ROOT}/src_saturn
    ${NASSP_SOURCE_ROOT}/src_sys
    ${NASSP_SOURCE_ROOT}/src_mp
    ${ORBITERSDK_DIR}/include
    ${ORBITERSDK_DIR}/lib/zeromq/include
    ${ORBITERSDK_DIR}/lib/cppmq
    ${ORBITERSDK_DIR}/lib/flatbuffers/include
)
set(SOURCES
    ${NASSP_SOURCE_ROOT}/src_mp/MPConnector.cpp
    ${NASSP_SOURCE_ROOT}/src_mp/MPDskyConnector.cpp
    ${NASSP_SOURCE_ROOT}/src_mp/Multiplayer.cpp
    ${NASSP_SOURCE_ROOT}/src_mp/MultiplayerButtons.cpp
    ${NASSP_SOURCE_ROOT}/src_mp/MultiplayerMFD.cpp
    ${NASSP_SOURCE_ROOT}/src_sys/connector.cpp
)

link_directories(${ORBITERSDK_DIR}/lib)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${FINAL_INSTALL_DIR}/Modules/Plugin)
# Workaround for buildbot appending build config name to output path
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${FINAL_INSTALL_DIR}/Modules/Plugin)

add_library(${PROJECT_NAME} SHARED ${SOURCES})
target_sources(ProjectApolloMultiplayer PRIVATE ${NASSP_SOURCE_ROOT}/src_mp/MPResources.rc)
target_include_directories(${PROJECT_NAME} PRIVATE ${INCLUDE_DIRS})
target_link_libraries(${PROJECT_NAME} PRIVATE
    User32
    Orbiter
    Orbitersdk
    WinMM
    WS2_32
    libzmq-v145-mt-s-4_3_5
)