/*
 * mc_mt_echo: a Meshtastic node without a screen on the simulator radio, as
 * a partner for the simulator. When it hears a new node it announces itself
 * (NodeInfo, position, battery) and greets on the primary channel; it answers
 * every direct message with "Echo: <text>" and traceroutes by itself.
 *   mc_mt_echo [LONG NAME] [SECONDS]   (default "Moos-Echo", runs until stopped)
 * The environment variable MC_SIM_RADIO_PORT chooses the "air", as in mc_sim.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mc_clock.h"
#include "mc_lock.h"
#include "mc_mtastic.h"
#include "mc_radio.h"
#include "mc_settings.h"
#include "mc_tasks.h"
#include "sim_radio.h"

static mc_lock_t s_lock = MC_LOCK_INIT;
static mc_mt_message_t s_pending;
static bool s_have;

/* From the service's task: only note it (calling the service here would deadlock). */
static void on_message(void *ctx, const mc_mt_message_t *m)
{
    (void)ctx;
    if (m->state != MC_MT_MSG_IN || !(m->flags & MC_MT_MSGF_UNREAD)) {
        return;
    }
    printf("%s %s: %s\n", m->channel == MC_MT_DIRECT ? "[direkt]" : "[Kanal]", m->peer_name, m->text);
    fflush(stdout);
    if (m->channel == MC_MT_DIRECT) {
        mc_lock(&s_lock);
        s_pending = *m;
        s_have = true;
        mc_unlock(&s_lock);
    }
}

static uint8_t battery_percent(void)
{
    return 87;
}

static uint16_t battery_mv(void)
{
    return 4020;
}

int main(int argc, char **argv)
{
    const char *name = argc > 1 ? argv[1] : "Moos-Echo";
    int seconds = argc > 2 ? atoi(argv[2]) : 0;
    mc_clock_init();
    mc_settings_init();
    static mc_radio_backend_t radio;
    if (!sim_radio_backend(&radio) || mc_radio_init(&radio) != MC_OK) {
        fprintf(stderr, "no simulator radio\n");
        return 1;
    }
    mc_mt_config_t cfg = {.owner_app = NULL, .battery_percent = battery_percent, .battery_mv = battery_mv};
    if (mc_mt_init(&cfg) != MC_OK) {
        return 1;
    }
    mc_mt_set_listener(on_message, NULL);
    /* on a hill north-east of the demo's own position, and saying so */
    mc_mt_prefs_t prefs;
    mc_mt_get_prefs(&prefs);
    snprintf(prefs.long_name, sizeof(prefs.long_name), "%s", name);
    snprintf(prefs.short_name, sizeof(prefs.short_name), "ECHO");
    prefs.lat_e7 = 525480000;
    prefs.lon_e7 = 134520000;
    prefs.alt_m = 68;
    prefs.share_position = true;
    prefs.nodeinfo_hours = 0;
    mc_mt_set_prefs(&prefs);
    size_t known = 0;
    for (int64_t t = 0; seconds == 0 || t < (int64_t)seconds * 1000; t += 100) {
        size_t n = mc_mt_node_count();
        if (n > known) { /* someone new: say who we are, and hello */
            known = n;
            mc_mt_node_t node;
            mc_mt_announce();
            if (mc_mt_node_get(0, &node) == MC_OK) {
                char hello[MC_MT_TEXT_MAX + 1];
                snprintf(hello, sizeof(hello), "Moin %s, willkommen im Moos-Mesh!", node.short_name);
                mc_mt_send_channel(0, hello);
            }
        }
        mc_lock(&s_lock);
        bool have = s_have;
        mc_mt_message_t m = s_pending;
        s_have = false;
        mc_unlock(&s_lock);
        if (have) {
            char reply[MC_MT_TEXT_MAX + 1] = "Echo: ";
            strncat(reply, m.text, sizeof(reply) - strlen(reply) - 1);
            mc_mt_mark_read(MC_MT_DIRECT, m.peer);
            mc_mt_send_direct(m.peer, reply);
        }
        mc_tasks_sleep_ms(100);
    }
    return 0;
}
