target_sources(
  obs-studio
  PRIVATE
    docks/OBSDock.cpp
    docks/OBSDock.hpp
    docks/AppearanceDialog.cpp
    docks/AppearanceDialog.hpp
    docks/BackgroundLibrary.cpp
    docks/BackgroundLibrary.hpp
    docks/BackgroundSearch.cpp
    docks/BackgroundSearch.hpp
    docks/BibleCatalog.cpp
    docks/BibleCatalog.hpp
    docks/BibleDock.cpp
    docks/BibleDock.hpp
    docks/GuidedTour.cpp
    docks/GuidedTour.hpp
    docks/LanguageDialog.cpp
    docks/LanguageDialog.hpp
    docks/MigrationDialog.cpp
    docks/MigrationDialog.hpp
    docks/OnlineBible.cpp
    docks/PptxRender.cpp
    docks/PptxRender.hpp
    docks/OnlineBible.hpp
    docks/ScreensDialog.cpp
    docks/ScreensDialog.hpp
    docks/WorshipDrag.cpp
    docks/WorshipDrag.hpp
    docks/LiveToolsDock.cpp
    docks/LiveToolsDock.hpp
    docks/PresentationCatalogData.cpp
    docks/PresentationCatalogData.hpp
    docks/PresentationCatalogDock.cpp
    docks/PresentationCatalogDock.hpp
    docks/PresentationDock.cpp
    docks/PresentationDock.hpp
    docks/SongEditor.cpp
    docks/SongEditor.hpp
    docks/SongLibrary.cpp
    docks/SongLibrary.hpp
    docks/SongsDock.cpp
    docks/ServiceDock.cpp
    docks/ServiceDock.hpp
    docks/SongsDock.hpp
    docks/WorshipTranslator.cpp
    docks/WorshipTranslator.hpp
    docks/WorshipVersion.hpp
    docks/WorshipOutput.cpp
    docks/WorshipDocument.cpp
    docks/WorshipDocument.hpp
    docks/WorshipLive.cpp
    docks/WorshipLive.hpp
    docks/WorshipLayout.cpp
    docks/WorshipLayout.hpp
    docks/WorshipOutput.hpp
    docks/WorshipRemote.cpp
    docks/WorshipRemote.hpp
    docks/WorshipRender.cpp
    docks/WorshipRender.hpp
    docks/SlideShowDriver.hpp
    docks/WorshipSelfTest.cpp
    docks/WorshipSelfTest.hpp
    docks/YouTubeConnect.cpp
    docks/YouTubeConnect.hpp
)

# PowerPoint files are read inside the app (QZipReader is private API).
# Qt 6.9+ has a CorePrivate package; older Qt (Ubuntu 24.04) defines the
# target together with Core.
find_package(Qt6 REQUIRED COMPONENTS Core)
if(NOT TARGET Qt6::CorePrivate)
  find_package(Qt6 REQUIRED COMPONENTS CorePrivate)
endif()
target_link_libraries(obs-studio PRIVATE Qt::CorePrivate)
# In Qt 6.4 QZipReader is still part of QtGui.
if(Qt6Gui_VERSION VERSION_LESS 6.5 AND TARGET Qt6::GuiPrivate)
  target_link_libraries(obs-studio PRIVATE Qt6::GuiPrivate)
endif()

# App key of the YouVersion Platform (online Bibles), from the CI secret.
if(DEFINED ENV{WORSHIPSTUDIO_YOUVERSION_KEY} AND NOT "$ENV{WORSHIPSTUDIO_YOUVERSION_KEY}" STREQUAL "")
  target_compile_definitions(obs-studio PRIVATE "WORSHIPSTUDIO_YOUVERSION_KEY=\"$ENV{WORSHIPSTUDIO_YOUVERSION_KEY}\"")
endif()

# API key of Pexels (free backgrounds search), from the CI secret.
if(DEFINED ENV{WORSHIPSTUDIO_PEXELS_KEY} AND NOT "$ENV{WORSHIPSTUDIO_PEXELS_KEY}" STREQUAL "")
  target_compile_definitions(obs-studio PRIVATE "WORSHIPSTUDIO_PEXELS_KEY=\"$ENV{WORSHIPSTUDIO_PEXELS_KEY}\"")
endif()

# Phone remote: QR code with the address of the control page.
set(CMAKE_FIND_PACKAGE_PREFER_CONFIG ON)
find_package(qrcodegencpp REQUIRED)
set(CMAKE_FIND_PACKAGE_PREFER_CONFIG OFF)
target_link_libraries(obs-studio PRIVATE qrcodegencpp::qrcodegencpp)

# "Pase original": en macOS lo maneja PowerPoint (SlideShowDriver.mm, en
# os-macos.cmake); en los demas sistemas queda el camino de imagenes.
if(NOT APPLE)
  target_sources(obs-studio PRIVATE docks/SlideShowDriver.cpp)
endif()
