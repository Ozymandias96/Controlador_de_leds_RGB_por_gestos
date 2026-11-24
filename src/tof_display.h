#ifndef TOF_DISPLAY_H
#define TOF_DISPLAY_H

#include <stdbool.h>
#include <stdint.h>

#include "vl53l7cx_api.h"
#include "tof_gesture.h"

#define TOF_MAX_DISTANCE_MM 500

int tof_display_init(void);
int tof_display_update(const VL53L7CX_ResultsData *results,
                       uint32_t fps_tenths,
                       uint32_t frame_count,
                       tof_gesture_event_t gesture,
                       tof_gesture_event_t live_quadrant,
                       bool target_in_range,
                       const char *color_name,
                       uint8_t brightness,
                       bool led_enabled);

#endif
