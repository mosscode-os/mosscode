#include "mc_test.h"

int mc_test_failures;

int main(void)
{
    RUN(test_base);
    RUN(test_json);
    RUN(test_crypto);
    RUN(test_spore);
    RUN(test_sem);
    RUN(test_caps);
    RUN(test_mem);
    RUN(test_mem_realloc);
    RUN(test_settings);
    RUN(test_text_fmt);
    RUN(test_plural);
    RUN(test_lang);
    RUN(test_kbd_parse);
    RUN(test_kbd);
    RUN(test_clock);
    RUN(test_frontlight);
    RUN(test_crash);
    RUN(test_tasks);
    RUN(test_display_gray);
    RUN(test_display);
    RUN(test_display_lvgl);
    RUN(test_lang_font);
    RUN(test_gate);
    RUN(test_gate_nfc);
    RUN(test_ndef);
    RUN(test_nfc);
    RUN(test_app_hello);
#ifdef MC_TEST_WASM
    RUN(test_wasm);
#endif
    RUN(test_fs);
    RUN(test_fs_app);
    RUN(test_gate_fs_writer);
    RUN(test_pkg);
    RUN(test_store);
    RUN(test_net);
    RUN(test_ota);
    RUN(test_fs_cleanup);
    RUN(test_notify);
    RUN(test_shell);
    RUN(test_shell_app_ui);
    RUN(test_shell_canvas);
    RUN(test_shell_pause);
    RUN(test_shell_stop_timeout);
    RUN(test_shell_lang);
    RUN(test_shell_keyboard);
#ifdef MC_TEST_WASM
    RUN(test_wasm_lifecycle);
#endif

    RUN(test_display_async); /* changes how the display refreshes */
    RUN(test_alarm);
    RUN(test_mesh);
    RUN(test_mesh_service);
    RUN(test_mtastic_wire);
    RUN(test_mtastic_service);
    RUN(test_power);         /* last: starts the power task */

    if (mc_test_failures) {
        printf("%d check(s) failed\n", mc_test_failures);
        return 1;
    }
    printf("all tests passed\n");
    return 0;
}
