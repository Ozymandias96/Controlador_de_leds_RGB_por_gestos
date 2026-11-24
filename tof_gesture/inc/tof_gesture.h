#ifndef TOF_GESTURE_H
#define TOF_GESTURE_H

#include <stdbool.h>
#include <stdint.h>

#define TOF_GESTURE_ZONE_COUNT 64U
#define TOF_GESTURE_GRID_SIZE 8U
#define TOF_GESTURE_Q8_ONE 256
#define TOF_GESTURE_REARM_STABLE_FRAMES 4U
#define TOF_GESTURE_REARM_LOST_FRAMES 3U

typedef enum {
    TOF_GESTURE_NONE = 0,
    TOF_GESTURE_LEFT,
    TOF_GESTURE_RIGHT,
    TOF_GESTURE_UP,
    TOF_GESTURE_DOWN,
    TOF_GESTURE_PULL
} tof_gesture_event_t;

typedef struct {
    uint16_t distance_mm[TOF_GESTURE_ZONE_COUNT];
    uint8_t target_status[TOF_GESTURE_ZONE_COUNT];
    uint32_t timestamp_ms;
} tof_gesture_frame_t;

typedef struct {
    uint16_t min_distance_mm;
    uint16_t max_distance_mm;
    uint16_t swipe_min_cells_q8;
    uint16_t pull_min_delta_mm;
    uint16_t pull_max_xy_cells_q8;
    uint16_t max_gesture_time_ms;
    uint16_t tracking_lost_ms;
    uint16_t tracking_idle_ms;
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

    bool tracking;
    bool awaiting_rearm;
    bool awaiting_pull_reset;
    bool rearm_candidate_valid;
    uint8_t rearm_stable_frames;
    uint8_t rearm_lost_frames;
    int16_t rearm_x_q8;
    int16_t rearm_y_q8;
    uint16_t rearm_distance_mm;
    uint32_t track_start_ms;
    uint32_t last_detection_ms;
    uint32_t last_motion_ms;

    int16_t start_x_q8;
    int16_t start_y_q8;
    int16_t last_x_q8;
    int16_t last_y_q8;
    int16_t peak_x_q8;
    int16_t peak_y_q8;
    int16_t motion_x_q8;
    int16_t motion_y_q8;
    uint16_t start_z_mm;
    uint16_t max_z_mm;
    uint16_t motion_z_mm;

    bool has_last_event;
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

const char *tof_gesture_event_name(tof_gesture_event_t event);

#endif
