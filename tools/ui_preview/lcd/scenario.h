/* Scenario model for the LCD preview: loads tools/ui_preview/scenarios/*.json (format in scenarios/FORMAT.md)
 * and answers the stand-ins. Everything lives in memory; actions only change this copy. */
#ifndef PREVIEW_SCENARIO_H
#define PREVIEW_SCENARIO_H
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    SC_IDLE, SC_HEATING, SC_HOLDING, SC_PAUSED, SC_HELD_BACK, SC_COOLING, SC_FINISHED, SC_FINISHED_SHORT, SC_FAULT, SC_AUTOTUNE
} sc_state_t;

typedef struct {
    double start_c, rate_c_per_min, min_c, max_c, wobble_c, duty, current_a;
} sc_temp_t;

typedef struct {
    char name[48];
    bool setup_complete;
    int zones;
    char zone_names[3][24];
    bool tc_lost[3];
    bool safety_down;
    bool has_trip;
    char trip_reason[8], trip_text[64];
    int trip_zone;
    sc_state_t state;
    char profile[32];
    int segment, segments;
    bool seg_is_hold;
    double setpoint_c, final_c;
    double elapsed0_s, remaining0_s;   /* values at the time the state was last entered */
    double t_state;                    /* scenario clock when the state was entered */
    int held_back_zone;
    char short_reason[96];
    int weld_mask; /* run.weld_mask: zone bits of a heater relay found stuck on (WELD-REPORT notice) */
    int release_reason, release_mask; bool after_reboot; bool deferred; /* run.deferred set: the firing is put off, the finish time is a measured guess (G4SAG-R2) */   /* weak-release reason code (WZR_*) and zone mask; after_reboot: the idle page after a restart shows the stored reason */
    double cost; bool has_cost;
    sc_temp_t temps[3];
    bool has_cooling; double cool_rate, safe_open_c;
    bool has_autotune; char at_phase[24]; double at_progress; char at_text[96];
    bool update_available; char update_version[24];
    bool has_elements; char el_state[16]; int el_zone, el_percent, el_counted, el_needed, el_stage, el_zones; char el_use[12];   /* AGEFW-2: the element ageing result; none = the line is absent */
    /* clock */
    double t;           /* scenario seconds */
    double speed;       /* 0 = paused, 1, 60 */
    bool unit_f;
} scenario_t;

extern scenario_t g_sc;

bool scenario_load(const char *path);
void scenario_advance_ms(double real_ms);          /* advances the clock by real_ms * speed */
double scenario_temp_c(int zone, bool *valid);     /* curve value at the current clock */
double scenario_elapsed_s(void);
double scenario_remaining_s(void);
bool scenario_running(void);                        /* clock-adds states */
void scenario_set_state(sc_state_t s);              /* in-memory action */
#endif
