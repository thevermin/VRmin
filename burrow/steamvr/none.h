// What a SteamVR server asks for and has no use here, and what it is answered. (tests/none.sh tries it on Linux)
#include <stddef.h>
#include <string.h>
// Sound: a PulseAudio that answers and has no devices (the sound of the game and of the Mac is not SteamVR's here)
static void *thing(void) { static char something[256]; return something; }
static void *l_pa_api(void) {   // (pa_mainloop_api: its data and then functions, that here do nothing)
    static void *api[24];
    for (int i = 1; i < 24; i++) api[i] = (void *)thing;
    return api;
}
static int ready(void) { return 4; }   // (PA_CONTEXT_READY)
static const char *l_pa_strerror(int e) { (void)e; return ""; }
static void (*g_pa_state)(void *, void *);
static void *g_pa_state_data;
static void l_pa_set_state_callback(void *c, void (*call)(void *, void *), void *data) { (void)c; g_pa_state = call; g_pa_state_data = data; }
static int l_pa_connect(void *c) { if (g_pa_state) g_pa_state(c, g_pa_state_data); return 0; }
static void *l_pa_server(void *c, void (*call)(void *, const void *, void *), void *data) {
    const char *info[32];   // (pa_server_info: names, all empty)
    for (int i = 0; i < 32; i++) info[i] = "";
    if (call) call(c, info, data);
    return thing();
}
static void *l_pa_one(void *c, const void *which, void (*call)(void *, const void *, int, void *), void *data) { (void)which; if (call) call(c, NULL, 1, data); return thing(); }   // (1: there are no more)
// D-Bus: there is none
static int l_no_bus(void) { return -2; }
#define NONE \
    {"pa_threaded_mainloop_new", (void *)thing}, {"pa_threaded_mainloop_get_api", (void *)l_pa_api}, \
    {"pa_context_new", (void *)thing}, {"pa_context_get_state", (void *)ready}, \
    {"pa_context_set_state_callback", (void *)l_pa_set_state_callback}, {"pa_context_connect", (void *)l_pa_connect}, \
    {"pa_context_get_server_info", (void *)l_pa_server}, {"pa_strerror", (void *)l_pa_strerror}, \
    {"pa_context_subscribe", (void *)thing}, {"pa_context_get_sink_info_by_index", (void *)l_pa_one}, \
    {"pa_context_get_sink_info_by_name", (void *)l_pa_one}, {"pa_context_get_source_info_by_index", (void *)l_pa_one}, \
    {"pa_context_get_source_info_by_name", (void *)l_pa_one}, {"sd_bus_default_system", (void *)l_no_bus},
