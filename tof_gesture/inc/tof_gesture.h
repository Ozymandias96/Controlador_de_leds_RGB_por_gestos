#ifndef TOF_GESTURE_H
#define TOF_GESTURE_H

#include <stdbool.h>
#include <stdint.h>

#define TOF_GESTURE_ZONE_COUNT 64U
#define TOF_GESTURE_GRID_SIZE 8U
#define TOF_GESTURE_Q8_ONE 256
#define TOF_GESTURE_REARM_STABLE_FRAMES 4U
#define TOF_GESTURE_REARM_LOST_FRAMES 3U
#define TOF_GESTURE_APPROACH_STABLE_FRAMES 2U
#define TOF_GESTURE_BASELINE_MIN_MM 200U
#define TOF_GESTURE_BASELINE_MAX_MM 300U
#define TOF_GESTURE_APPROACH_MM 50U

typedef enum {
    TOF_GESTURE_NONE = 0,
    TOF_GESTURE_LEFT,
    TOF_GESTURE_RIGHT,
    TOF_GESTURE_UP,
    TOF_GESTURE_DOWN,
    TOF_GESTURE_UP_LEFT,
    TOF_GESTURE_UP_RIGHT,
    TOF_GESTURE_DOWN_LEFT,
    TOF_GESTURE_DOWN_RIGHT,
    TOF_GESTURE_CENTER
} tof_gesture_event_t;

typedef struct {
    uint16_t distance_mm[TOF_GESTURE_ZONE_COUNT];
    uint8_t target_status[TOF_GESTURE_ZONE_COUNT];
    uint32_t timestamp_ms;
} tof_gesture_frame_t;

typedef struct {
    uint16_t min_distance_mm;
    uint16_t max_distance_mm;
    uint16_t baseline_min_distance_mm;
    uint16_t baseline_max_distance_mm;
    uint16_t approach_distance_mm;
    uint16_t rearm_ms;
    uint8_t min_hand_area;
    int8_t x_direction;
    int8_t y_direction;
} tof_gesture_config_t;

typedef struct {
    bool detected;
    uint8_t area;
    int16_t x_q8;
    int16_t y_q8;
    uint16_t distance_mm;
    uint8_t confidence;
} tof_hand_features_t;

typedef struct {
    tof_gesture_config_t config;

    bool armed;
    bool awaiting_rearm;
    bool candidate_valid;
    uint8_t stable_frames;
    uint8_t lost_frames;
    uint8_t approach_frames;
    tof_gesture_event_t candidate_quadrant;
    tof_gesture_event_t approach_quadrant;
    int16_t candidate_x_q8;
    int16_t candidate_y_q8;
    uint16_t candidate_distance_mm;
    uint16_t baseline_distance_mm;

    uint32_t last_event_ms;
} tof_gesture_t;

void tof_gesture_default_config(tof_gesture_config_t *config);

int tof_gesture_init(
    tof_gesture_t *ctx,
    const tof_gesture_config_t *config);

tof_gesture_event_t tof_gesture_process(
    tof_gesture_t *ctx,
    const tof_gesture_frame_t *frame,
    tof_hand_features_t *features);

tof_gesture_event_t tof_gesture_get_quadrant(
    const tof_gesture_t *ctx,
    const tof_hand_features_t *features);

bool tof_gesture_in_reference_range(
    const tof_gesture_t *ctx,
    const tof_hand_features_t *features);

const char *tof_gesture_event_name(tof_gesture_event_t event);

#endif
