/*
 * mc_mesh_echo: a MeshCore node without a screen on the simulator radio, as
 * a partner for the simulator. Announces itself every few seconds and
 * answers every direct message with "Echo: <text>" (and a ping with its battery).
 *   mc_mesh_echo [NAME] [SECONDS]   (default "Echo", runs until stopped)
 * The environment variable MC_SIM_RADIO_PORT chooses the "air", as in mc_sim.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mc_clock.h"
#include "mc_lock.h"
#include "mc_mesh.h"
#include "mc_radio.h"
#include "mc_settings.h"
#include "mc_tasks.h"
#include "sim_radio.h"

static mc_lock_t s_lock = MC_LOCK_INIT;
static mc_mesh_message_t s_pending;
static bool s_have;

/* From the mesh task: only note it (sending from here would deadlock). */
static void on_message(void *ctx, const mc_mesh_message_t *m)
{
    (void)ctx;
    if (m->state != MC_MESH_MSG_IN) {
        return;
    }
    printf("%s %s: %s\n", m->channel != MC_MESH_DIRECT ? "[Kanal]" : "[direkt]", m->peer, m->text);
    fflush(stdout);
    if (m->channel == MC_MESH_DIRECT) {
        mc_lock(&s_lock);
        s_pending = *m;
        s_have = true;
        mc_unlock(&s_lock);
    }
}

/* A full battery, for answers to a ping. */
static uint16_t battery_mv(void)
{
    return 4120;
}

int main(int argc, char **argv)
{
    const char *name = argc > 1 ? argv[1] : "Echo";
    int seconds = argc > 2 ? atoi(argv[2]) : 0;
    mc_clock_init();
    mc_settings_init();
    static mc_radio_backend_t radio;
    if (!sim_radio_backend(&radio) || mc_radio_init(&radio) != MC_OK) {
        fprintf(stderr, "no simulator radio\n");
        return 1;
    }
    mc_mesh_config_t cfg = {.owner_app = NULL, .default_name = name, .battery_mv = battery_mv};
    if (mc_mesh_init(&cfg) != MC_OK) {
        return 1;
    }
    mc_mesh_set_listener(on_message, NULL);
    /* standing on a hill north-east of the demo's own position, and saying so */
    mc_mesh_prefs_t prefs;
    mc_mesh_get_prefs(&prefs);
    prefs.lat_e6 = 52548000;
    prefs.lon_e6 = 13452000;
    prefs.share_position = true;
    mc_mesh_set_prefs(&prefs);
    for (int64_t t = 0; seconds == 0 || t < (int64_t)seconds * 1000; t += 100) {
        if (t % 5000 == 0) {
            mc_mesh_advert();
        }
        mc_lock(&s_lock);
        bool have = s_have;
        mc_mesh_message_t m = s_pending;
        s_have = false;
        mc_unlock(&s_lock);
        if (have) {
            char reply[MC_MESH_TEXT_MAX + 1] = "Echo: ";
            strncat(reply, m.text, sizeof(reply) - strlen(reply) - 1); /* cut if too long */
            mc_mesh_send(m.key, reply);
        }
        mc_tasks_sleep_ms(100);
    }
    return 0;
}
