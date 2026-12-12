idf_component_register(SRCS "main.c" "board.c" "display.c" "touch.c" "audio.c" "net.c" "wifi.c" "devcon.c" "diag.c"
                            "settings.c" "host.c" "spectrum.c" "proto.c" "status.c"
                            "api.c" "jpg.c" "img.c" "icons.c" "lvmem.c" "lradio.c" "store.c" "wallpic.c" "camstream.c"
                            "ui.c" "ui_theme.c" "ui_saver.c" "ui_play.c" "ui_favs.c" "ui_radio.c" "ui_music.c"
                            "ui_library.c" "ui_wall.c" "ui_canvas.c" "ui_studio.c" "ui_cams.c" "ui_more.c" "ui_home.c" "ui_alert.c" "ui_walls.c"
                       INCLUDE_DIRS "."
                       EMBED_FILES "fonts/Montserrat-Regular.ttf" "fonts/Montserrat-Bold.ttf" "c5/c5-hosted-2.12.13.bin")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
# display.c needs the DSI driver's DMA channel (see ring_init)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=dw_gdma_new_channel")
