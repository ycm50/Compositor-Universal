# Fails the build when the algorithm layer starts depending on something that is not
# portable, or silently changes behaviour per platform. Run by the `core_purity` target.
#
# Allowed in core/: Qt Core (containers, JSON, file I/O), Qt Gui (QImage, QPainter,
# QTransform, QColor), the C++ standard library, and the project's own C kernels.

if(NOT CORE_DIR)
  message(FATAL_ERROR "CORE_DIR is not set")
endif()

file(GLOB_RECURSE CORE_SOURCES
  "${CORE_DIR}/*.h" "${CORE_DIR}/*.hpp" "${CORE_DIR}/*.cpp" "${CORE_DIR}/*.c")

# Plain substring checks: a hit is a violation, whatever the context.
set(FORBIDDEN_SUBSTRINGS
  "QtWidgets"
  "QtQml"
  "QtQuick"
  "QWidget"
  "QPixmap"
  "QMainWindow"
  "QGuiApplication"
  "QApplication"
  "QDialog"
  "Q_OS_"
  "Q_OS "
  "__APPLE__"
  "__linux__"
  "_MSC_VER"
  "_WIN32"
  "<windows.h>"
  "<unistd.h>"
)

set(VIOLATIONS "")
foreach(source IN LISTS CORE_SOURCES)
  file(READ "${source}" text)
  foreach(pattern IN LISTS FORBIDDEN_SUBSTRINGS)
    string(FIND "${text}" "${pattern}" hit)
    if(NOT hit EQUAL -1)
      file(RELATIVE_PATH shown "${CORE_DIR}" "${source}")
      list(APPEND VIOLATIONS "${shown}: forbidden '${pattern}'")
    endif()
  endforeach()
endforeach()

if(VIOLATIONS)
  list(REMOVE_DUPLICATES VIOLATIONS)
  string(REPLACE ";" "\n  " detail "${VIOLATIONS}")
  message(FATAL_ERROR
    "core/ must stay portable (Qt Core + Qt Gui + the C standard library only):\n  ${detail}")
endif()

list(LENGTH CORE_SOURCES count)
message(STATUS "core/ purity: ${count} files clean")
