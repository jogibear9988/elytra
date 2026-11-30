if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    include("${FIREFLY_SOURCE_DIR}/mite/cmake/IcuData.cmake")
    elytra_use_full_icu_data("${CMAKE_SOURCE_DIR}")
endif()
