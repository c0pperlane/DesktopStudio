# Windows build of caelestia-shell's QML plugin (Caelestia, Caelestia.Config, .Settings, .State,
# .I18n, .Components, .Services, .Models, .Blobs, .Images, .Multimedia, .Shaders).
#
# Sources: third_party/caelestia-plugin (vendored upstream plugin, GPL-3, see its PATCHES.md).
# Linux-only translation units are replaced by the files in win/ (same class names and QML API):
#   qalculator (libqalculate), Services: cava/aubio/pipewire audio, cpu, gpu, memory,
#   networkusage, storage, sensorslib (temperatures: win/services/sensorswin.hpp), sessionmanager (logind D-Bus).
# Every module is a static QML module linked into QmlHostCore (no plugin DLLs), like
# src/modules/*. All shaders are compiled with HLSL + GLSL + MSL (upstream builds NOHLSL NOMSL).

set(CP ${QMLHOST_SOURCE_DIR}/third_party/caelestia-plugin)
set(CPS ${CP}/src/Caelestia)
set(CW ${CMAKE_CURRENT_SOURCE_DIR}/win)

find_package(Qt6 REQUIRED COMPONENTS Concurrent Sql Multimedia ShaderTools)

# Node macros expand to Q_OBJECT; automoc can't see it otherwise (upstream src/Caelestia/CMakeLists.txt).
list(APPEND CMAKE_AUTOMOC_MACRO_NAMES
	SETTINGS_NODE SETTINGS_NODE_NO_CTOR SETTINGS_LIST_TYPE SETTINGS_SINGLETON_DECL
	CONFIG_NODE CONFIG_NODE_NO_CTOR CONFIG_LIST_TYPE
	STATE_NODE_NO_CTOR
)

# Upstream exposes each module's headers as <prefix>/x.hpp through a symlink. Symlinks need
# privileges on Windows, so generate one forwarding header per file instead.
set(CAEL_INCLUDE ${CMAKE_CURRENT_BINARY_DIR}/include)
function(caelestia_prefix prefix dir)
	file(GLOB headers RELATIVE ${dir} ${dir}/*.hpp)
	foreach(h IN LISTS headers)
		set(fwd ${CAEL_INCLUDE}/${prefix}/${h})
		set(content "#pragma once\n#include \"${dir}/${h}\"\n")
		if (EXISTS ${fwd})
			file(READ ${fwd} old)
		else()
			set(old "")
		endif()
		if (NOT old STREQUAL content)
			file(WRITE ${fwd} "${content}")
		endif()
	endforeach()
endfunction()
caelestia_prefix(core ${CPS})
caelestia_prefix(config ${CPS}/Config)
caelestia_prefix(settings ${CPS}/Settings)
caelestia_prefix(state ${CPS}/State)
caelestia_prefix(i18n ${CPS}/I18n)

add_library(caelestia-common INTERFACE)
target_include_directories(caelestia-common INTERFACE ${CW}/include ${CAEL_INCLUDE} ${CP}/include)
target_compile_definitions(caelestia-common INTERFACE
	QT_NO_CAST_FROM_ASCII QT_NO_CAST_TO_ASCII QT_NO_CAST_FROM_BYTEARRAY
	CAELESTIA_VERSION="1.0.0-ds" UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
if (MSVC)
	# MSVC: upstream code relies on GCC/Clang leniency in a few places.
	target_compile_options(caelestia-common INTERFACE /wd4100 /wd4458 /wd4456 /wd4457 /wd4245 /wd4305 /wd4834)
endif()

# caelestia_module(<target> URI <uri> SOURCES ... [QML_FILES ...] [SINGLETONS ...]
#                  [LIBS ...] [DEPS <uris>])
function(caelestia_module target)
	cmake_parse_arguments(PARSE_ARGV 1 arg "" "URI" "SOURCES;QML_FILES;SINGLETONS;LIBS;DEPS")
	foreach(file IN LISTS arg_SINGLETONS)
		set_source_files_properties(${file} PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
	endforeach()
	foreach(file IN LISTS arg_SINGLETONS arg_QML_FILES)
		get_filename_component(alias ${file} NAME)
		set_source_files_properties(${file} PROPERTIES QT_RESOURCE_ALIAS ${alias})
	endforeach()
	qt_add_library(${target} STATIC)
	set(extra)
	if (arg_QML_FILES OR arg_SINGLETONS)
		list(APPEND extra QML_FILES ${arg_QML_FILES} ${arg_SINGLETONS})
	endif()
	if (arg_DEPS)
		list(APPEND extra DEPENDENCIES ${arg_DEPS})
	endif()
	qt_add_qml_module(${target}
		URI ${arg_URI}
		VERSION 1.0
		SOURCES ${arg_SOURCES}
		${extra}
	)
	target_precompile_headers(${target} PRIVATE
		<qobject.h> <qqmlintegration.h> <qstring.h> <qqmlengine.h> <qloggingcategory.h>
		<qvariant.h> <qtimer.h> <qdir.h> <qlist.h> <qstringlist.h> <qpointer.h>)
	# qmltyperegistrar includes headers by file name: add every source dir (upstream: same dir).
	set(dirs)
	foreach(src IN LISTS arg_SOURCES)
		get_filename_component(d ${src} DIRECTORY)
		list(APPEND dirs ${d})
	endforeach()
	list(REMOVE_DUPLICATES dirs)
	target_include_directories(${target} PRIVATE ${dirs})
	target_link_libraries(${target} PUBLIC caelestia-common Qt::Core Qt::Qml ${arg_LIBS})
	target_link_libraries(quickshell PRIVATE ${target}plugin)
endfunction()

# ---- rgbcx (BC texture compression, header + one TU) ----------------------------------
add_library(caelestia-rgbcx STATIC ${CP}/3rdparty/rgbcx/rgbcx.cpp)
target_include_directories(caelestia-rgbcx SYSTEM PUBLIC ${CP}/3rdparty/rgbcx)
if (MSVC)
	target_compile_options(caelestia-rgbcx PRIVATE /w)
endif()

# ---- Caelestia (core) -------------------------------------------------------------------
caelestia_module(caelestia-core URI Caelestia
	SOURCES
		${CPS}/cutils.cpp ${CPS}/cutils.hpp
		${CW}/qalculator.cpp ${CPS}/qalculator.hpp
		${CPS}/requests.cpp ${CPS}/requests.hpp
		${CPS}/toaster.cpp ${CPS}/toaster.hpp
		${CPS}/circularbuffer.cpp ${CPS}/circularbuffer.hpp
	LIBS Qt::Gui Qt::Quick Qt::Concurrent Qt::Network
)

# ---- Caelestia.Settings -----------------------------------------------------------------
caelestia_module(caelestia-settings URI Caelestia.Settings
	SOURCES
		${CPS}/Settings/common.cpp ${CPS}/Settings/schema.cpp ${CPS}/Settings/codecs.cpp
		${CPS}/Settings/quarantine.cpp ${CPS}/Settings/node.cpp ${CPS}/Settings/objectnode.cpp
		${CPS}/Settings/listnode.cpp ${CPS}/Settings/rootnode.cpp ${CPS}/Settings/settingsfile.cpp
		${CPS}/Settings/changebatcher.cpp
		${CPS}/Settings/common.hpp ${CPS}/Settings/schema.hpp ${CPS}/Settings/codecs.hpp
		${CPS}/Settings/quarantine.hpp ${CPS}/Settings/node.hpp ${CPS}/Settings/objectnode.hpp
		${CPS}/Settings/listnode.hpp ${CPS}/Settings/rootnode.hpp ${CPS}/Settings/settingsfile.hpp
		${CPS}/Settings/changebatcher.hpp ${CPS}/Settings/macros.hpp ${CPS}/Settings/singleton.hpp
		${CPS}/Settings/layerregistry.hpp
)

# ---- Caelestia.Components ---------------------------------------------------------------
caelestia_module(caelestia-components URI Caelestia.Components
	SOURCES
		${CPS}/Components/animatedrepeater.cpp ${CPS}/Components/lazylistview.cpp
		${CPS}/Components/wavyline.cpp ${CPS}/Components/buttonrow.cpp
		${CPS}/Components/circularindicatormanager.cpp ${CPS}/Components/linearindicatormanager.cpp
		${CPS}/Components/sparklineitem.cpp ${CPS}/Components/visualiserbars.cpp
		${CPS}/Components/roundedmask.cpp
		${CPS}/Components/animatedrepeater.hpp ${CPS}/Components/lazylistview.hpp
		${CPS}/Components/wavyline.hpp ${CPS}/Components/buttonrow.hpp
		${CPS}/Components/circularindicatormanager.hpp ${CPS}/Components/linearindicatormanager.hpp
		${CPS}/Components/sparklineitem.hpp ${CPS}/Components/visualiserbars.hpp
		${CPS}/Components/roundedmask.hpp
	LIBS Qt::Gui Qt::Quick Qt::QuickPrivate caelestia-core
	DEPS Caelestia
)
qt_add_shaders(caelestia-components "caelestia_components_shaders"
	BATCHABLE OPTIMIZED
	GLSL "300es,330" HLSL 50 MSL 12
	PREFIX "/"
	BASE ${CPS}/Components
	FILES ${CPS}/Components/shaders/roundedmask.frag ${CPS}/Components/shaders/roundedmask.vert
)

# ---- Caelestia.Config -------------------------------------------------------------------
set(cfg ${CPS}/Config)
caelestia_module(caelestia-config URI Caelestia.Config
	SOURCES
		${cfg}/common.cpp ${cfg}/rootnodes.cpp ${cfg}/configattached.cpp ${cfg}/appearanceconfig.cpp
		${cfg}/borderconfig.cpp ${cfg}/font.cpp ${cfg}/fontbuilder.cpp ${cfg}/tokensattached.cpp
		${cfg}/anim.cpp
		${cfg}/common.hpp ${cfg}/rootnodes.hpp ${cfg}/configattached.hpp ${cfg}/appearanceconfig.hpp
		${cfg}/borderconfig.hpp ${cfg}/font.hpp ${cfg}/fontbuilder.hpp ${cfg}/tokensattached.hpp
		${cfg}/anim.hpp
		${cfg}/enums.hpp ${cfg}/backgroundconfig.hpp ${cfg}/barconfig.hpp ${cfg}/dashboardconfig.hpp
		${cfg}/generalconfig.hpp ${cfg}/launcherconfig.hpp ${cfg}/lockconfig.hpp ${cfg}/nexusconfig.hpp
		${cfg}/notifsconfig.hpp ${cfg}/osdconfig.hpp ${cfg}/serviceconfig.hpp ${cfg}/sessionconfig.hpp
		${cfg}/sidebarconfig.hpp ${cfg}/userpaths.hpp ${cfg}/utilitiesconfig.hpp ${cfg}/tokens.hpp
	LIBS Qt::Gui Qt::Quick Qt::QuickControls2 caelestia-core caelestia-settings
	DEPS Caelestia.Settings
)

# ---- Caelestia.State --------------------------------------------------------------------
caelestia_module(caelestia-state URI Caelestia.State
	SOURCES ${CPS}/State/common.cpp ${CPS}/State/rootnodes.cpp ${CPS}/State/common.hpp ${CPS}/State/rootnodes.hpp
	LIBS caelestia-settings
	DEPS Caelestia.Settings
)

# ---- Caelestia.Models -------------------------------------------------------------------
caelestia_module(caelestia-models URI Caelestia.Models
	SOURCES
		${CPS}/Models/filesystemmodel.cpp ${CPS}/Models/appdb.cpp
		${CPS}/Models/filesystemmodel.hpp ${CPS}/Models/appdb.hpp
	LIBS Qt::Gui Qt::Multimedia Qt::Concurrent Qt::Sql
)

# ---- Caelestia.Services (Linux-only parts replaced from win/) ------------------------------
set(svc ${CPS}/Services)
caelestia_module(caelestia-services URI Caelestia.Services
	SOURCES
		# win/ first: its cavaprovider/beattracker/sessionmanager headers shadow upstream's
		${CW}/services/cpu.cpp ${CW}/services/gpu.cpp ${CW}/services/memory.cpp
		${CW}/services/networkusage.cpp ${CW}/services/storage.cpp ${CW}/services/sensorslib.cpp ${CW}/services/sensorswin.hpp
		${CW}/services/sessionmanager.cpp ${CW}/services/sessionmanager.hpp
		${CW}/services/cavaprovider.cpp ${CW}/services/cavaprovider.hpp
		${CW}/services/beattracker.cpp ${CW}/services/beattracker.hpp
		${CW}/services/dsaudiofeed.cpp ${CW}/services/dsaudiofeed.hpp
		${svc}/service.cpp ${svc}/service.hpp ${svc}/serviceref.cpp ${svc}/serviceref.hpp
		${svc}/tickingservice.cpp ${svc}/tickingservice.hpp
		${svc}/diskinfo.cpp ${svc}/diskinfo.hpp
		${svc}/lyriccandidate.cpp ${svc}/lyriccandidate.hpp ${svc}/lyrics.cpp ${svc}/lyrics.hpp
		${svc}/hyprdevices.cpp ${svc}/hyprdevices.hpp ${svc}/hyprextras.cpp ${svc}/hyprextras.hpp
		${svc}/cpu.hpp ${svc}/gpu.hpp ${svc}/memory.hpp ${svc}/networkusage.hpp ${svc}/storage.hpp
		${svc}/sensorslib.hpp
	LIBS Qt::Concurrent Qt::Network caelestia-core caelestia-config
		pdh iphlpapi powrprof dxgi advapi32 user32 gdi32 ole32 oleaut32 wbemuuid qmlhost-mod-support
	DEPS Caelestia Caelestia.Config
)
target_include_directories(caelestia-services PRIVATE ${svc} ${CW}/services ${QMLHOST_SOURCE_DIR}/src)

# ---- Caelestia.Blobs --------------------------------------------------------------------
set(blb ${CPS}/Blobs)
caelestia_module(caelestia-blobs URI Caelestia.Blobs
	SOURCES
		${blb}/blobgroup.cpp ${blb}/blobshape.cpp ${blb}/blobrect.cpp ${blb}/blobinvertedrect.cpp
		${blb}/blobmaterial.cpp
		${blb}/blobgroup.hpp ${blb}/blobshape.hpp ${blb}/blobrect.hpp ${blb}/blobinvertedrect.hpp
		${blb}/blobmaterial.hpp
	LIBS Qt::Gui Qt::Quick Qt::QuickPrivate
)
qt_add_shaders(caelestia-blobs "caelestia_blob_shaders"
	BATCHABLE OPTIMIZED
	GLSL "300es,330" HLSL 50 MSL 12
	PREFIX "/"
	BASE ${blb}
	FILES ${blb}/shaders/blob.frag ${blb}/shaders/blob.vert
)

# ---- Caelestia.Images -------------------------------------------------------------------
caelestia_module(caelestia-images URI Caelestia.Images
	SOURCES ${CPS}/Images/imageanalyser.cpp ${CPS}/Images/imageanalyser.hpp
	LIBS Qt::Gui Qt::Quick Qt::Concurrent
)

# ---- Caelestia.I18n ---------------------------------------------------------------------
caelestia_module(caelestia-i18n URI Caelestia.I18n
	SOURCES
		${CPS}/I18n/translator.cpp ${CPS}/I18n/pluralrules.cpp
		${CPS}/I18n/translator.hpp ${CPS}/I18n/pluralrules.hpp
	SINGLETONS ${CPS}/I18n/Tr.qml ${CPS}/I18n/Units.qml
	LIBS caelestia-config
	DEPS Caelestia Caelestia.Config
)

# ---- Caelestia.Multimedia ---------------------------------------------------------------
set(mm ${CPS}/Multimedia)
caelestia_module(caelestia-multimedia URI Caelestia.Multimedia
	SOURCES
		${mm}/visualsource.cpp ${mm}/imagecache.cpp ${mm}/imagecacheworker.cpp ${mm}/ktxencoder.cpp
		${mm}/visualsource.hpp ${mm}/imagecache.hpp ${mm}/imagecacheworker.hpp ${mm}/ktxencoder.hpp
	QML_FILES ${mm}/Visual.qml
	LIBS Qt::Quick Qt::Multimedia Qt::Concurrent Qt::Sql caelestia-rgbcx
)

# ---- Caelestia.Shaders ------------------------------------------------------------------
set(shd ${CPS}/Shaders)
caelestia_module(caelestia-shaders URI Caelestia.Shaders
	SOURCES ${shd}/shaders.hpp
	LIBS Qt::Gui caelestia-config
)
set(shader_files passthrough.vert crossfade.frag chromatic-bloom.frag colour-distance.frag crosshatch.frag
	crosswarp.frag directional.frag directional-wipe.frag fade-colour.frag glitch.frag
	glitch-displace.frag heat-melt.frag ink-splash.frag inkwell-drop.frag iris.frag morph.frag
	parametric-glitch.frag perlin.frag pixelate.frag pixelfade-wave.frag plasma-flow.frag
	polka-dots-curtain.frag puzzle-right.frag random-squares.frag smoke.frag soft-warp-fade.frag
	voronoi-shatter.frag zoom-blur-pull.frag)
list(TRANSFORM shader_files PREPEND ${shd}/)
qt_add_shaders(caelestia-shaders "caelestia_transition_shaders"
	BATCHABLE OPTIMIZED
	GLSL "300es,330" HLSL 50 MSL 12
	PREFIX "/shaders"
	BASE ${shd}
	FILES ${shader_files}
)

# ---- compat overlay (QmlHost --apply-compat; see src/host/compatoverlay.cpp) ----------------
qt_add_resources(quickshell "caelestia_overlay"
	PREFIX "/qmlhost/overlays"
	BASE ${CMAKE_CURRENT_SOURCE_DIR}/overlay
	FILES ${CMAKE_CURRENT_SOURCE_DIR}/overlay/overlay.json
)
set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/overlay/overlay.json PROPERTIES QT_RESOURCE_ALIAS caelestia.json)
