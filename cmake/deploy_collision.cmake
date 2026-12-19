# Unpacks assets/collision/verra-collision.tar.xz beside the runtime as collision/verra-collision.bin, the
# structures on the landscape world/structure_collision.h reads (docs/structure-collision.md). Run by the
# aoc_collision target:  cmake -DARCHIVE=<tar.xz> -DDEST=<runtime>/collision -P cmake/deploy_collision.cmake
#
# The archive is kept in Git LFS. A clone without git-lfs holds a small pointer file instead, which
# is reported and skipped: the server then has the landscape alone, as before.
# The archive's SHA-256 is stamped beside the file, so an unchanged archive is not unpacked again.

if(NOT ARCHIVE OR NOT DEST)
    message(FATAL_ERROR "deploy_collision.cmake needs -DARCHIVE=<tar.xz> and -DDEST=<directory>")
endif()
if(NOT EXISTS "${ARCHIVE}")
    message(STATUS "collision: ${ARCHIVE} not found; no structure collision is deployed")
    return()
endif()

# "version https://git-lfs" -- the first line of an LFS pointer.
file(READ "${ARCHIVE}" head LIMIT 23 HEX)
if(head STREQUAL "76657273696f6e2068747470733a2f2f6769742d6c6673")
    message(WARNING "collision: ${ARCHIVE} is a Git LFS pointer, not the collision. Run `git lfs install` once "
                    "and `git lfs pull`, then build again (docs/structure-collision.md).")
    return()
endif()

file(SHA256 "${ARCHIVE}" hash)
set(stamp "${DEST}/verra-collision.tar.xz.sha256")
if(EXISTS "${stamp}" AND EXISTS "${DEST}/verra-collision.bin")
    file(READ "${stamp}" deployed)
    if(deployed STREQUAL hash)
        return()
    endif()
endif()

file(MAKE_DIRECTORY "${DEST}")
file(ARCHIVE_EXTRACT INPUT "${ARCHIVE}" DESTINATION "${DEST}")
if(NOT EXISTS "${DEST}/verra-collision.bin")
    message(FATAL_ERROR "collision: ${ARCHIVE} holds no verra-collision.bin")
endif()
file(WRITE "${stamp}" "${hash}")
message(STATUS "collision: verra-collision.bin unpacked into ${DEST}")
