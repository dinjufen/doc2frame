get_filename_component(_deck_prefix "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
if(NOT TARGET DeckSDK::DeckSDK)
  add_library(DeckSDK::DeckSDK SHARED IMPORTED)
  set_target_properties(DeckSDK::DeckSDK PROPERTIES
    IMPORTED_IMPLIB "${_deck_prefix}/lib/decksdk.lib"
    IMPORTED_LOCATION "${_deck_prefix}/bin/decksdk.dll"
    INTERFACE_INCLUDE_DIRECTORIES "${_deck_prefix}/include")
endif()
function(decksdk_copy_runtime target)
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "$<TARGET_FILE_DIR:DeckSDK::DeckSDK>" "$<TARGET_FILE_DIR:${target}>"
    VERBATIM)
endfunction()
