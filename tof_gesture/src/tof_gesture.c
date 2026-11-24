#include "tof_gesture.h"

#include <errno.h>
#include <string.h>

#define GRID TOF_GESTURE_GRID_SIZE
#define ZONES TOF_GESTURE_ZONE_COUNT
#define Q8 TOF_GESTURE_Q8_ONE
#define VALID_STATUS_1 5U
#define VALID_STATUS_2 9U

static bool rearm_delay_elapsed(uint32_t now, uint32_t last_event_ms,
                                uint16_t rearm_ms)
{
    return (int32_t)(now - last_event_ms) >= (int32_t)rearm_ms;
}

static int32_t abs_i32(int32_t value)
{
    return value < 0 ? -value : value;
}

static bool status_is_valid(uint8_t status)
{
    return status == VALID_STATUS_1 || status == VALID_STATUS_2;
}

void tof_gesture_default_config(tof_gesture_config_t *config)
{
    if (config == NULL) {
        return;
    }

    *config = (tof_gesture_config_t) {
        .min_distance_mm = 30U,
        .max_distance_mm = 300U,
        .swipe_min_cells_q8 = (uint16_t)(Q8 * 3 / 2),
        .pull_min_delta_mm = 70U,
        .pull_max_xy_cells_q8 = (uint16_t)(Q8 * 2),
        .max_gesture_time_ms = 900U,
        .tracking_lost_ms = 80U,
        .tracking_idle_ms = 200U,
        .rearm_ms = 600U,
        .min_hand_area = 2U,
        .x_direction = 1,
        .y_direction = 1
    };
}

int tof_gesture_init(
    tof_gesture_t *ctx,
    const tof_gesture_config_t *config)
{
    if (ctx == NULL) {
        return -EINVAL;
    }

    memset(ctx, 0, sizeof(*ctx));
    if (config == NULL) {
        tof_gesture_default_config(&ctx->config);
    } else {
        ctx->config = *config;
    }

    if (ctx->config.min_distance_mm == 0U ||
        ctx->config.min_distance_mm >= ctx->config.max_distance_mm ||
        ctx->config.swipe_min_cells_q8 == 0U ||
        ctx->config.pull_min_delta_mm == 0U ||
        ctx->config.pull_max_xy_cells_q8 == 0U ||
        ctx->config.max_gesture_time_ms == 0U ||
        ctx->config.tracking_lost_ms == 0U ||
        ctx->config.tracking_idle_ms == 0U ||
        ctx->config.min_hand_area == 0U ||
        ctx->config.min_hand_area > ZONES ||
        ctx->config.x_direction == 0 ||
        ctx->config.y_direction == 0) {
        return -EINVAL;
    }

    ctx->config.x_direction =
        ctx->config.x_direction < 0 ? -1 : 1;
    ctx->config.y_direction =
        ctx->config.y_direction < 0 ? -1 : 1;
    return 0;
}

static bool find_hand(
    const tof_gesture_t *ctx,
    const tof_gesture_frame_t *frame,
    tof_hand_features_t *features)
{
    uint8_t mask[ZONES] = {0};
    uint8_t visited[ZONES] = {0};
    uint8_t queue[ZONES];
    uint8_t best_component[ZONES];
    uint8_t best_area = 0U;

    memset(features, 0, sizeof(*features));

    for (uint8_t i = 0U; i < ZONES; i++) {
        uint16_t current = frame->distance_mm[i];

        if (!status_is_valid(frame->target_status[i]) ||
            current == 0U ||
            current < ctx->config.min_distance_mm ||
            current > ctx->config.max_distance_mm) {
            continue;
        }

        mask[i] = 1U;
    }

    for (uint8_t start = 0U; start < ZONES; start++) {
        if (mask[start] == 0U || visited[start] != 0U) {
            continue;
        }

        uint8_t head = 0U;
        uint8_t tail = 0U;
        queue[tail++] = start;
        visited[start] = 1U;

        while (head < tail) {
            uint8_t index = queue[head++];
            int row = index / GRID;
            int col = index % GRID;

            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    if (dx == 0 && dy == 0) {
                        continue;
                    }

                    int nx = col + dx;
                    int ny = row + dy;
                    if (nx < 0 || nx >= GRID || ny < 0 || ny >= GRID) {
                        continue;
                    }

                    uint8_t next = (uint8_t)(ny * GRID + nx);
                    if (mask[next] != 0U && visited[next] == 0U) {
                        visited[next] = 1U;
                        queue[tail++] = next;
                    }
                }
            }
        }

        if (tail > best_area) {
            best_area = tail;
            memcpy(best_component, queue, best_area);
        }
    }

    if (best_area < ctx->config.min_hand_area) {
        return false;
    }

    uint32_t weight_sum = 0U;
    uint32_t x_sum = 0U;
    uint32_t y_sum = 0U;
    uint32_t z_sum = 0U;

    for (uint8_t i = 0U; i < best_area; i++) {
        uint8_t index = best_component[i];
        weight_sum++;
        x_sum += index % GRID;
        y_sum += index / GRID;
        z_sum += frame->distance_mm[index];
    }

    if (weight_sum == 0U) {
        return false;
    }

    features->detected = true;
    features->area = best_area;
    features->x_q8 = (int16_t)((x_sum * Q8) / weight_sum);
    features->y_q8 = (int16_t)((y_sum * Q8) / weight_sum);
    features->distance_mm = (uint16_t)(z_sum / weight_sum);
    features->confidence = best_area >= 6U ?
        100U : (uint8_t)((uint16_t)best_area * 100U / 6U);
    return true;
}

static void start_tracking(
    tof_gesture_t *ctx,
    const tof_hand_features_t *features,
    uint32_t timestamp)
{
    ctx->tracking = true;
    ctx->track_start_ms = timestamp;
    ctx->last_detection_ms = timestamp;
    ctx->last_motion_ms = timestamp;

    ctx->start_x_q8 = features->x_q8;
    ctx->start_y_q8 = features->y_q8;
    ctx->last_x_q8 = features->x_q8;
    ctx->last_y_q8 = features->y_q8;
    ctx->peak_x_q8 = 0;
    ctx->peak_y_q8 = 0;
    ctx->motion_x_q8 = features->x_q8;
    ctx->motion_y_q8 = features->y_q8;
    ctx->start_z_mm = features->distance_mm;
    ctx->max_z_mm = features->distance_mm;
    ctx->motion_z_mm = features->distance_mm;
}

static void update_tracking(
    tof_gesture_t *ctx,
    const tof_hand_features_t *features,
    uint32_t timestamp)
{
    ctx->last_detection_ms = timestamp;
    ctx->last_x_q8 = features->x_q8;
    ctx->last_y_q8 = features->y_q8;

    int32_t dx = ((int32_t)features->x_q8 - ctx->start_x_q8) *
        ctx->config.x_direction;
    int32_t dy = ((int32_t)features->y_q8 - ctx->start_y_q8) *
        ctx->config.y_direction;

    if (abs_i32(dx) > abs_i32(ctx->peak_x_q8)) {
        ctx->peak_x_q8 = (int16_t)dx;
    }
    if (abs_i32(dy) > abs_i32(ctx->peak_y_q8)) {
        ctx->peak_y_q8 = (int16_t)dy;
    }

    if (features->distance_mm > ctx->max_z_mm) {
        ctx->max_z_mm = features->distance_mm;
    }

    if (abs_i32((int32_t)features->x_q8 - ctx->motion_x_q8) >= Q8 / 3 ||
        abs_i32((int32_t)features->y_q8 - ctx->motion_y_q8) >= Q8 / 3 ||
        abs_i32((int32_t)features->distance_mm - ctx->motion_z_mm) >= 25) {
        ctx->last_motion_ms = timestamp;
        ctx->motion_x_q8 = features->x_q8;
        ctx->motion_y_q8 = features->y_q8;
        ctx->motion_z_mm = features->distance_mm;
    }
}

static tof_gesture_event_t classify_track(const tof_gesture_t *ctx)
{
    uint32_t duration = ctx->last_motion_ms - ctx->track_start_ms;
    uint32_t peak_x = (uint32_t)abs_i32(ctx->peak_x_q8);
    uint32_t peak_y = (uint32_t)abs_i32(ctx->peak_y_q8);
    uint32_t planar_peak = peak_x > peak_y ? peak_x : peak_y;
    uint16_t pull_mm = ctx->max_z_mm - ctx->start_z_mm;

    if (duration == 0U || duration > ctx->config.max_gesture_time_ms) {
        return TOF_GESTURE_NONE;
    }

    if (pull_mm >= ctx->config.pull_min_delta_mm &&
        planar_peak <= ctx->config.pull_max_xy_cells_q8) {
        return TOF_GESTURE_PULL;
    }

    if (peak_x >= ctx->config.swipe_min_cells_q8 &&
        peak_x * 2U > peak_y * 3U) {
        return ctx->peak_x_q8 < 0 ?
            TOF_GESTURE_LEFT : TOF_GESTURE_RIGHT;
    }

    if (peak_y >= ctx->config.swipe_min_cells_q8 &&
        peak_y * 2U > peak_x * 3U) {
        return ctx->peak_y_q8 < 0 ?
            TOF_GESTURE_UP : TOF_GESTURE_DOWN;
    }

    return TOF_GESTURE_NONE;
}

static tof_gesture_event_t finish_tracking(
    tof_gesture_t *ctx,
    uint32_t timestamp)
{
    tof_gesture_event_t event = classify_track(ctx);
    ctx->tracking = false;

    if (event != TOF_GESTURE_NONE) {
        ctx->last_event_ms = timestamp;
        ctx->has_last_event = true;
        ctx->awaiting_rearm = true;
        ctx->awaiting_pull_reset = event == TOF_GESTURE_PULL;
        ctx->rearm_candidate_valid = false;
        ctx->rearm_stable_frames = 0U;
        ctx->rearm_lost_frames = 0U;
    }

    return event;
}

tof_gesture_event_t tof_gesture_process(
    tof_gesture_t *ctx,
    const tof_gesture_frame_t *frame,
    tof_hand_features_t *features)
{
    tof_hand_features_t local_features;
    tof_hand_features_t *out =
        features != NULL ? features : &local_features;

    memset(out, 0, sizeof(*out));
    if (ctx == NULL || frame == NULL) {
        return TOF_GESTURE_NONE;
    }

    bool detected = find_hand(ctx, frame, out);
    uint32_t now = frame->timestamp_ms;

    if (ctx->awaiting_rearm) {
        if (!rearm_delay_elapsed(now, ctx->last_event_ms,
                                 ctx->config.rearm_ms)) {
            ctx->rearm_candidate_valid = false;
            ctx->rearm_stable_frames = 0U;
            ctx->rearm_lost_frames = 0U;
            return TOF_GESTURE_NONE;
        }

        if (!detected) {
            ctx->rearm_candidate_valid = false;
            ctx->rearm_stable_frames = 0U;
            if (ctx->rearm_lost_frames < TOF_GESTURE_REARM_LOST_FRAMES) {
                ctx->rearm_lost_frames++;
            }

            if (ctx->rearm_lost_frames >= TOF_GESTURE_REARM_LOST_FRAMES) {
                ctx->awaiting_rearm = false;
                ctx->awaiting_pull_reset = false;
            }
            return TOF_GESTURE_NONE;
        }

        ctx->rearm_lost_frames = 0U;
        if (ctx->awaiting_pull_reset &&
            abs_i32((int32_t)out->distance_mm - ctx->start_z_mm) > 25) {
            ctx->rearm_candidate_valid = false;
            ctx->rearm_stable_frames = 0U;
            return TOF_GESTURE_NONE;
        }

        if (!ctx->rearm_candidate_valid) {
            ctx->rearm_candidate_valid = true;
            ctx->rearm_stable_frames = 1U;
            ctx->rearm_x_q8 = out->x_q8;
            ctx->rearm_y_q8 = out->y_q8;
            ctx->rearm_distance_mm = out->distance_mm;
        } else if (abs_i32((int32_t)out->x_q8 - ctx->rearm_x_q8) <= Q8 / 2 &&
                   abs_i32((int32_t)out->y_q8 - ctx->rearm_y_q8) <= Q8 / 2 &&
                   abs_i32((int32_t)out->distance_mm -
                           ctx->rearm_distance_mm) <= 15) {
            if (ctx->rearm_stable_frames <
                TOF_GESTURE_REARM_STABLE_FRAMES) {
                ctx->rearm_stable_frames++;
            }
        } else {
            ctx->rearm_stable_frames = 1U;
            ctx->rearm_x_q8 = out->x_q8;
            ctx->rearm_y_q8 = out->y_q8;
            ctx->rearm_distance_mm = out->distance_mm;
        }

        if (ctx->rearm_stable_frames >= TOF_GESTURE_REARM_STABLE_FRAMES) {
            ctx->awaiting_rearm = false;
            ctx->awaiting_pull_reset = false;
            ctx->rearm_candidate_valid = false;
            ctx->rearm_stable_frames = 0U;
        }
        return TOF_GESTURE_NONE;
    }

    if (detected) {
        if (!ctx->tracking) {
            if (ctx->has_last_event &&
                !rearm_delay_elapsed(now, ctx->last_event_ms,
                                     ctx->config.rearm_ms)) {
                return TOF_GESTURE_NONE;
            }
            start_tracking(ctx, out, now);
            return TOF_GESTURE_NONE;
        }

        update_tracking(ctx, out, now);
        tof_gesture_event_t event = classify_track(ctx);
        if (event != TOF_GESTURE_NONE) {
            return finish_tracking(ctx, now);
        }

        if ((uint32_t)(now - ctx->last_motion_ms) >=
            ctx->config.tracking_idle_ms) {
            return finish_tracking(ctx, now);
        }
        return TOF_GESTURE_NONE;
    }

    if (!ctx->tracking ||
        (uint32_t)(now - ctx->last_detection_ms) <
            ctx->config.tracking_lost_ms) {
        return TOF_GESTURE_NONE;
    }

    return finish_tracking(ctx, now);
}

const char *tof_gesture_event_name(tof_gesture_event_t event)
{
    switch (event) {
    case TOF_GESTURE_LEFT:  return "LEFT";
    case TOF_GESTURE_RIGHT: return "RIGHT";
    case TOF_GESTURE_UP:    return "UP";
    case TOF_GESTURE_DOWN:  return "DOWN";
    case TOF_GESTURE_PULL:  return "PULL";
    default:                return "none";
    }
}
