# #####################################
# ## ez_select_linux_window_system(<VAR_NAME_USE_WAYLAND>)
# ##
# ## Sets the variable to ON if windows should be created with Wayland, or OFF for X11.
# ##
# ## This is controlled by the cache variable EZ_LINUX_WINDOW_SYSTEM. With "Auto" the window system of the current desktop session is used.
# ## If CMake doesn't run inside a desktop session (e.g. through SSH), the build folder keeps what was detected before. The default is X11.
# #####################################
function(ez_select_linux_window_system VAR_NAME_USE_WAYLAND)
	set(EZ_LINUX_WINDOW_SYSTEM "Auto" CACHE STRING "The window system that the engine and editor are built for: Auto (use what is currently running), X11 or Wayland")
	set_property(CACHE EZ_LINUX_WINDOW_SYSTEM PROPERTY STRINGS Auto X11 Wayland)

	string(TOLOWER "${EZ_LINUX_WINDOW_SYSTEM}" REQUESTED)

	if(REQUESTED STREQUAL "x11" OR REQUESTED STREQUAL "wayland")
		set(SELECTED "${REQUESTED}")
		set(REASON "set by EZ_LINUX_WINDOW_SYSTEM")
	elseif(REQUESTED STREQUAL "auto")
		string(TOLOWER "$ENV{XDG_SESSION_TYPE}" SESSION_TYPE)

		if(SESSION_TYPE STREQUAL "x11" OR SESSION_TYPE STREQUAL "wayland")
			set(SELECTED "${SESSION_TYPE}")
		elseif(NOT "$ENV{WAYLAND_DISPLAY}" STREQUAL "")
			# Has to be checked first, DISPLAY is usually set on Wayland as well (XWayland).
			set(SELECTED "wayland")
		elseif(NOT "$ENV{DISPLAY}" STREQUAL "")
			set(SELECTED "x11")
		endif()

		if(SELECTED)
			set(REASON "detected, use -DEZ_LINUX_WINDOW_SYSTEM=X11 or Wayland to override")
			set(EZ_DETECTED_LINUX_WINDOW_SYSTEM "${SELECTED}" CACHE INTERNAL "The last window system that was detected")
		elseif(EZ_DETECTED_LINUX_WINDOW_SYSTEM)
			set(SELECTED "${EZ_DETECTED_LINUX_WINDOW_SYSTEM}")
			set(REASON "no desktop session found, using the previously detected one")
		else()
			set(SELECTED "x11")
			set(REASON "no desktop session found, using the default")
		endif()
	else()
		message(FATAL_ERROR "EZ_LINUX_WINDOW_SYSTEM is set to '${EZ_LINUX_WINDOW_SYSTEM}', but has to be 'Auto', 'X11' or 'Wayland'.")
	endif()

	if(SELECTED STREQUAL "wayland")
		message(STATUS "Window system: Wayland (${REASON})")
		set(${VAR_NAME_USE_WAYLAND} ON PARENT_SCOPE)
	else()
		message(STATUS "Window system: X11 (${REASON})")
		set(${VAR_NAME_USE_WAYLAND} OFF PARENT_SCOPE)
	endif()
endfunction()

# #####################################
# ## ez_link_target_wayland(<target> [<protocol xml files>])
# ##
# ## Links the target against libwayland-client and compiles the client code for the given protocols into it.
# ## The files are relative to the root folder of wayland-protocols, e.g. "stable/linux-dmabuf/linux-dmabuf-v1.xml".
# ## The header for this example is called "wayland-linux-dmabuf-v1-client-protocol.h".
# #####################################
function(ez_link_target_wayland TARGET_NAME)
	find_package(PkgConfig REQUIRED)
	pkg_check_modules(EZ_WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client>=1.18)
	pkg_check_modules(EZ_WAYLAND_PROTOCOLS REQUIRED wayland-protocols>=1.24)
	pkg_get_variable(EZ_WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
	find_program(EZ_WAYLAND_SCANNER NAMES wayland-scanner REQUIRED)
	mark_as_advanced(EZ_WAYLAND_SCANNER)

	set(OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/WaylandProtocols")
	file(MAKE_DIRECTORY "${OUTPUT_DIR}")

	foreach(PROTOCOL_FILE ${ARGN})
		get_filename_component(PROTOCOL_NAME "${PROTOCOL_FILE}" NAME_WE)
		set(PROTOCOL_XML "${EZ_WAYLAND_PROTOCOLS_DIR}/${PROTOCOL_FILE}")
		set(PROTOCOL_HEADER "${OUTPUT_DIR}/wayland-${PROTOCOL_NAME}-client-protocol.h")
		set(PROTOCOL_CODE "${OUTPUT_DIR}/wayland-${PROTOCOL_NAME}-protocol.c")

		add_custom_command(OUTPUT "${PROTOCOL_HEADER}"
			COMMAND "${EZ_WAYLAND_SCANNER}" client-header "${PROTOCOL_XML}" "${PROTOCOL_HEADER}"
			DEPENDS "${PROTOCOL_XML}"
			VERBATIM)
		add_custom_command(OUTPUT "${PROTOCOL_CODE}"
			COMMAND "${EZ_WAYLAND_SCANNER}" private-code "${PROTOCOL_XML}" "${PROTOCOL_CODE}"
			DEPENDS "${PROTOCOL_XML}"
			VERBATIM)

		set_source_files_properties("${PROTOCOL_CODE}" PROPERTIES SKIP_PRECOMPILE_HEADERS ON SKIP_UNITY_BUILD_INCLUSION ON)
		target_sources(${TARGET_NAME} PRIVATE "${PROTOCOL_HEADER}" "${PROTOCOL_CODE}")
	endforeach()

	target_include_directories(${TARGET_NAME} PRIVATE "${OUTPUT_DIR}")
	target_link_libraries(${TARGET_NAME} PRIVATE PkgConfig::EZ_WAYLAND_CLIENT)
endfunction()
