# Makes DATA, the folder of what the programs read from beside them (app/program_files.h), out of
# CHECKOUT and FONT_BUNDLE: each file a link to its original, or a copy where none can be made.
foreach(entry "fonts;${CHECKOUT}/dependencies/fonts"
        "hyphenation;${CHECKOUT}/dependencies/hyphenation"
        "starters;${CHECKOUT}/examples/starters" "font-bundle;${FONT_BUNDLE}")
    list(GET entry 0 name)
    list(GET entry 1 from)
    file(REMOVE_RECURSE "${DATA}/${name}")
    file(GLOB_RECURSE files RELATIVE "${from}" "${from}/*")
    foreach(file IN LISTS files)
        cmake_path(GET file PARENT_PATH folder)
        file(MAKE_DIRECTORY "${DATA}/${name}/${folder}")
        file(CREATE_LINK "${from}/${file}" "${DATA}/${name}/${file}" COPY_ON_ERROR)
    endforeach()
endforeach()
