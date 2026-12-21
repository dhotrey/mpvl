# Only the build uses the network. Every download is versioned and hash checked.
set(deps "${CMAKE_BINARY_DIR}/deps")
file(MAKE_DIRECTORY "${deps}/mpv")
function(fetch name url sha)
  set(dest "${deps}/${name}")
  if(EXISTS "${dest}")
    file(SHA256 "${dest}" actual)
    if(actual STREQUAL sha)
      return()
    endif()
  endif()
  message(STATUS "Fetching ${name}")
  file(DOWNLOAD "${url}" "${dest}" EXPECTED_HASH "SHA256=${sha}" TLS_VERIFY ON TIMEOUT 120)
endfunction()

fetch(argtable.tar.gz
  https://github.com/argtable/argtable3/releases/download/v3.3.1/argtable-v3.3.1-amalgamation.tar.gz
  00eb041bedd84a7e1912e5f8a95d8408350874dca7b46d6ed110bfac44342663)
file(ARCHIVE_EXTRACT INPUT "${deps}/argtable.tar.gz" DESTINATION "${deps}"
     PATTERNS dist/argtable3.c dist/argtable3.h dist/LICENSE)
add_library(argtable STATIC "${deps}/dist/argtable3.c")
set_target_properties(argtable PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(argtable SYSTEM PUBLIC "${deps}/dist")

fetch(toml.hpp https://raw.githubusercontent.com/marzer/tomlplusplus/v3.4.0/toml.hpp
  6b5172ad4dd6519aec67b919181fa7a38a2234131e5b2afa232dfe444819783e)
fetch(mpv/client.h https://raw.githubusercontent.com/mpv-player/mpv/v0.41.0/include/mpv/client.h
  3c073236a09cb456c6e80587d5523c8771c32fb22ca014e0f99cc3d43905b75c)

find_path(BOOST_HEADERS boost/algorithm/string.hpp REQUIRED)
find_library(SQLITE_LIB NAMES sqlite3 libsqlite3.so.0 REQUIRED)
find_path(SQLITE_HEADERS sqlite3.h)
if(NOT SQLITE_HEADERS)
  # Some distributions ship libsqlite3 without its development headers.
  fetch(sqlite.zip https://www.sqlite.org/2025/sqlite-amalgamation-3500400.zip
    1d3049dd0f830a025a53105fc79fd2ab9431aea99e137809d064d8ee8356b032)
  file(ARCHIVE_EXTRACT INPUT "${deps}/sqlite.zip" DESTINATION "${deps}"
       PATTERNS sqlite-amalgamation-3500400/sqlite3.h)
  set(SQLITE_HEADERS "${deps}/sqlite-amalgamation-3500400")
endif()
