if(CONFIG_SOFLE_SCREEN_SYSTEM OR CONFIG_SOFLE_SCREEN_TYPING OR CONFIG_SOFLE_STATUS_RELAY)
  zephyr_library_named(sofle_display)
  zephyr_library_include_directories(${APPLICATION_SOURCE_DIR}/include)

  if(CONFIG_SOFLE_SCREEN_SYSTEM OR CONFIG_SOFLE_SCREEN_TYPING)
    zephyr_library_sources(src/util.c src/bolt.c)
  endif()

  # Moitié gauche
  zephyr_library_sources_ifdef(CONFIG_SOFLE_SCREEN_SYSTEM src/system_screen.c)
  zephyr_library_sources_ifdef(CONFIG_SOFLE_STATUS_RELAY src/status_relay.c)

  # Moitié droite
  zephyr_library_sources_ifdef(CONFIG_SOFLE_SCREEN_TYPING
    src/typing_screen.c
    src/behavior_sofle_status.c
  )
endif()
