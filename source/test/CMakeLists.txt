INCLUDE_DIRECTORIES (
    ${STAR_EXTERN_INCLUDES}
    ${STAR_CORE_INCLUDES}
    ${STAR_BASE_INCLUDES}
    ${STAR_PLATFORM_INCLUDES}
    ${STAR_GAME_INCLUDES}
  )

# Add top-level test directory so  gtest-all.cc can find its own include file
INCLUDE_DIRECTORIES (.)

SET (star_core_tests_SOURCES
      gtest/gtest-all.cc

      core_tests_main.cpp

      algorithm_test.cpp
      block_allocator_test.cpp
      blocks_along_line_test.cpp
      asset_path_test.cpp
      btree_database_test.cpp
      btree_test.cpp
      byte_array_test.cpp
      clock_test.cpp
      color_test.cpp
      image_test.cpp
      container_test.cpp
      encode_test.cpp
      file_test.cpp
      fixed_frame_clock_test.cpp
      hash_test.cpp
      host_address_test.cpp
      ref_ptr_test.cpp
      json_test.cpp
      flat_hash_test.cpp
      formatted_json_test.cpp
      line_test.cpp
      lua_test.cpp
      lua_json_test.cpp
      math_test.cpp
      multi_table_test.cpp
      net_states_test.cpp
      ordered_map_test.cpp
      ordered_set_test.cpp
      performance_scheduler_test.cpp
      periodic_test.cpp
      poly_test.cpp
      random_test.cpp
      rect_test.cpp
      serialization_test.cpp
      static_vector_test.cpp
      small_vector_test.cpp
      sha_test.cpp
      shell_parse.cpp
      spatial_hash_test.cpp
      string_test.cpp
      text_entry_test.cpp
      strong_typedef_test.cpp
      thread_test.cpp
      worker_pool_test.cpp
      variant_test.cpp
      vlq_test.cpp
    )
ADD_EXECUTABLE (core_tests
  $<TARGET_OBJECTS:star_extern> $<TARGET_OBJECTS:star_core>
  ${star_core_tests_SOURCES})
TARGET_LINK_LIBRARIES (core_tests ${STAR_EXT_LIBS})
ADD_TEST (NAME core_tests WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY} COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/core_tests)

SET (star_game_tests_SOURCES
      gtest/gtest-all.cc

      game_tests_main.cpp

      StarTestUniverse.cpp
      assets_test.cpp
      function_test.cpp
      item_test.cpp
      mod_storage_test.cpp
      path_query_view_test.cpp
      performance_quest_fixture_test.cpp
      player_storage_test.cpp
      render_snapshot_test.cpp
      root_test.cpp
      server_test.cpp
      spawn_test.cpp
      stat_test.cpp
      tile_array_test.cpp
      world_geometry_test.cpp
      universe_connection_test.cpp
      weather_domain_test.cpp
      weather_test.cpp
    )
ADD_EXECUTABLE (game_tests
  $<TARGET_OBJECTS:star_extern> $<TARGET_OBJECTS:star_core> $<TARGET_OBJECTS:star_base> $<TARGET_OBJECTS:star_game>
  ${star_game_tests_SOURCES})
TARGET_INCLUDE_DIRECTORIES(game_tests PRIVATE ../rendering)
TARGET_LINK_LIBRARIES (game_tests ${STAR_EXT_LIBS})
ADD_TEST (NAME game_tests WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY} COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/game_tests)

SET_TESTS_PROPERTIES(core_tests PROPERTIES
                     LABELS "NoAssets")

IF(STAR_BUILD_GUI)
  ADD_EXECUTABLE (text_input_owner_test EXCLUDE_FROM_ALL
    $<TARGET_OBJECTS:star_extern> $<TARGET_OBJECTS:star_core> $<TARGET_OBJECTS:star_application>
    text_input_owner_test.cpp)
  TARGET_INCLUDE_DIRECTORIES (text_input_owner_test PRIVATE ../application)
  TARGET_LINK_LIBRARIES (text_input_owner_test ${STAR_EXT_LIBS} ${STAR_EXT_GUI_LIBS})
  IF(STAR_SYSTEM_WINDOWS)
    TARGET_LINK_LIBRARIES (text_input_owner_test PowrProf Imm32)
  ENDIF()

  ADD_EXECUTABLE (fixed_frame_input_test EXCLUDE_FROM_ALL
    $<TARGET_OBJECTS:star_extern> $<TARGET_OBJECTS:star_core> $<TARGET_OBJECTS:star_application>
    fixed_frame_input_test.cpp)
  TARGET_INCLUDE_DIRECTORIES (fixed_frame_input_test PRIVATE ../application)
  TARGET_LINK_LIBRARIES (fixed_frame_input_test ${STAR_EXT_LIBS} ${STAR_EXT_GUI_LIBS})
  IF(STAR_SYSTEM_WINDOWS)
    TARGET_LINK_LIBRARIES (fixed_frame_input_test PowrProf)

    ADD_EXECUTABLE (fixed_frame_resume_test EXCLUDE_FROM_ALL
      $<TARGET_OBJECTS:star_extern> $<TARGET_OBJECTS:star_core> $<TARGET_OBJECTS:star_application>
      fixed_frame_resume_test.cpp)
    TARGET_INCLUDE_DIRECTORIES (fixed_frame_resume_test PRIVATE ../application)
    TARGET_LINK_LIBRARIES (fixed_frame_resume_test ${STAR_EXT_LIBS} ${STAR_EXT_GUI_LIBS})
  ENDIF()

  ADD_EXECUTABLE (renderer_upload_test EXCLUDE_FROM_ALL
    $<TARGET_OBJECTS:star_extern> $<TARGET_OBJECTS:star_core>
    ../application/StarRenderer.cpp ../application/StarRenderer_opengl.cpp
    renderer_upload_test.cpp)
  TARGET_INCLUDE_DIRECTORIES (renderer_upload_test PRIVATE ../application)
  TARGET_LINK_LIBRARIES (renderer_upload_test ${STAR_EXT_LIBS} ${STAR_EXT_GUI_LIBS})
ENDIF()
