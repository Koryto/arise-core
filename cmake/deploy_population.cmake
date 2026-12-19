# Unpacks assets/populations/world.tar.xz as config/monsters/populations/world.json, the world's
# population the server loads (docs/monster-population.md). Run by the aoc_world_population target:
#   cmake -DARCHIVE=<tar.xz> -DDEST=<directory> -DSTAMP=<file> [-DPOPULATION_FILE=<name>] -P cmake/deploy_population.cmake
#
# POPULATION_FILE is the population file the archive holds: world.json unless named. The node layouts' own population
# (assets/populations/node-layouts.tar.xz -> node-layouts.json, design generator) is unpacked
# the same way.
#
# world.json is generated (tools/import_population.py ... --archive assets/populations/world.tar.xz)
# and some 70 MB, so the repository keeps it packed in Git LFS, as it keeps the landscape heights
# (cmake/deploy_terrain.cmake). It is unpacked where it always lay -- beside the other population
# files in the source tree, which every test and tool reads, and which aoc_monster_blueprints copies
# beside aoc_server -- and is not tracked there (.gitignore).
#
# Only when the archive changes: its SHA-256 is stamped in the build tree, so an unchanged archive is
# not unpacked again and a world.json edited by hand (a region switched off) stays as edited until
# the archive itself changes. A clone without git-lfs holds a pointer file: reported, and nothing is
# unpacked; the server then refuses to start without its world population, and says so.

if(NOT ARCHIVE OR NOT DEST OR NOT STAMP)
    message(FATAL_ERROR "deploy_population.cmake needs -DARCHIVE=<tar.xz> -DDEST=<directory> -DSTAMP=<file>")
endif()
if(NOT POPULATION_FILE)
    set(POPULATION_FILE "world.json")
endif()
if(NOT EXISTS "${ARCHIVE}")
    message(STATUS "population: ${ARCHIVE} not found; ${POPULATION_FILE} is not unpacked")
    return()
endif()

# "version https://git-lfs" -- the first line of an LFS pointer.
file(READ "${ARCHIVE}" head LIMIT 23 HEX)
if(head STREQUAL "76657273696f6e2068747470733a2f2f6769742d6c6673")
    message(WARNING "population: ${ARCHIVE} is a Git LFS pointer, not the population. Run `git lfs install` once "
                    "and `git lfs pull`, then build again (docs/monster-population.md).")
    return()
endif()

file(SHA256 "${ARCHIVE}" hash)
if(EXISTS "${STAMP}" AND EXISTS "${DEST}/${POPULATION_FILE}")
    file(READ "${STAMP}" deployed)
    if(deployed STREQUAL hash)
        return()
    endif()
endif()

file(MAKE_DIRECTORY "${DEST}")
# Dated now, not 1970 as the archive has it, so the copy beside aoc_server is seen as new.
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
    file(ARCHIVE_EXTRACT INPUT "${ARCHIVE}" DESTINATION "${DEST}" TOUCH)
else()
    file(ARCHIVE_EXTRACT INPUT "${ARCHIVE}" DESTINATION "${DEST}")
endif()
if(NOT EXISTS "${DEST}/${POPULATION_FILE}")
    message(FATAL_ERROR "population: ${ARCHIVE} holds no ${POPULATION_FILE}")
endif()
file(WRITE "${STAMP}" "${hash}")
message(STATUS "population: ${POPULATION_FILE} unpacked into ${DEST}")
