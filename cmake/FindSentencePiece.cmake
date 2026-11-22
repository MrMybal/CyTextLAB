find_path(SentencePiece_INCLUDE_DIR NAMES sentencepiece_processor.h
    HINTS "${SentencePiece_ROOT}" ENV SentencePiece_ROOT PATH_SUFFIXES include include/sentencepiece)
find_library(SentencePiece_LIBRARY NAMES sentencepiece sentencepiece-static
    HINTS "${SentencePiece_ROOT}" ENV SentencePiece_ROOT PATH_SUFFIXES lib lib64)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(SentencePiece NAME_MISMATCHED
    REQUIRED_VARS SentencePiece_INCLUDE_DIR SentencePiece_LIBRARY)

if(SentencePiece_FOUND AND NOT TARGET SentencePiece::SentencePiece)
    add_library(SentencePiece::SentencePiece UNKNOWN IMPORTED)
    set_target_properties(SentencePiece::SentencePiece PROPERTIES
        IMPORTED_LOCATION "${SentencePiece_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${SentencePiece_INCLUDE_DIR}")
endif()
mark_as_advanced(SentencePiece_INCLUDE_DIR SentencePiece_LIBRARY)
