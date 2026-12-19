# Unpacks assets/terrain/verra-heights.tar.xz beside the runtime as terrain/verra-heights.bin, the
# landscape heights world/terrain_heights.h reads (docs/terrain-heights.md). Run by the aoc_terrain
# target:  cmake -DARCHIVE=<tar.xz> -DDEST=<runtime>/terrain -P cmake/deploy_terrain.cmake
# With -DNAME=node-platform-heights, the node towns' own heights (world/platform_heights.h) the same
# way: node-platform-heights.tar.xz to terrain/node-platform-heights.bin.
#
# The archive is kept in Git LFS. A clone without git-lfs holds a small pointer file instead, which
# is reported and skipped: the server then runs as before, creatures keeping their own height.
# The archive's SHA-256 is stamped beside the heights, so an unchanged archive is not unpacked again.

if(NOT ARCHIVE OR NOT DEST)
    message(FATAL_ERROR "deploy_terrain.cmake needs -DARCHIVE=<tar.xz> and -DDEST=<directory>")
endif()
if(NOT NAME)
    set(NAME verra-heights)
endif()
if(NOT EXISTS "${ARCHIVE}")
    message(STATUS "terrain: ${ARCHIVE} not found; no landscape heights are deployed")
    return()
endif()

# "version https://git-lfs" -- the first line of an LFS pointer.
file(READ "${ARCHIVE}" head LIMIT 23 HEX)
if(head STREQUAL "76657273696f6e2068747470733a2f2f6769742d6c6673")
    message(WARNING "terrain: ${ARCHIVE} is a Git LFS pointer, not the heights. Run `git lfs install` once and "
                    "`git lfs pull`, then build again (docs/terrain-heights.md).")
    return()
endif()

file(SHA256 "${ARCHIVE}" hash)
set(stamp "${DEST}/${NAME}.tar.xz.sha256")
if(EXISTS "${stamp}" AND EXISTS "${DEST}/${NAME}.bin")
    file(READ "${stamp}" deployed)
    if(deployed STREQUAL hash)
        return()
    endif()
endif()

file(MAKE_DIRECTORY "${DEST}")
file(ARCHIVE_EXTRACT INPUT "${ARCHIVE}" DESTINATION "${DEST}")
if(NOT EXISTS "${DEST}/${NAME}.bin")
    message(FATAL_ERROR "terrain: ${ARCHIVE} holds no ${NAME}.bin")
endif()
file(WRITE "${stamp}" "${hash}")
message(STATUS "terrain: ${NAME}.bin unpacked into ${DEST}")
