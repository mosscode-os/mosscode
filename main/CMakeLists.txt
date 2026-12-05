# Boot: composition root. Starts the services, fills and seals the gate,
# starts the built-in apps.
idf_component_register(SRCS "main.c" "boot.c" "boot_texts.c" "board_papermono.c"
                       INCLUDE_DIRS "."
                       REQUIRES mc_base mc_mem mc_tasks mc_settings mc_lang mc_kbd mc_display mc_notify mc_clock mc_frontlight mc_crash mc_fs mc_power mc_alarm mc_net mc_ota mc_radio mc_nfc mc_ndef mc_mesh mc_mtastic mc_crypto mc_spore mc_gate mc_shell mc_wasm mc_pkg app_hello app_settings app_clock app_notes app_store app_meshcore app_meshtastic app_diag app_reader app_nfc
                                mc_board mc_drv_ioe mc_drv_pm1 mc_drv_ssd1677 mc_drv_ft6336 mc_drv_rx8130 mc_drv_sx1262 mc_drv_st25r3916
                       PRIV_REQUIRES esp_app_format esp_driver_spi esp_driver_gpio esp_driver_ledc esp_timer espcoredump esp_system)
