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
        .baseline_min_distance_mm = TOF_GESTURE_BASELINE_MIN_MM,
        .baseline_max_distance_mm = TOF_GESTURE_BASELINE_MAX_MM,
        .approach_distance_mm = TOF_GESTURE_APPROACH_MM,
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
        ctx->config.baseline_min_distance_mm <= ctx->config.min_distance_mm ||
        ctx->config.baseline_min_distance_mm >=
            ctx->config.baseline_max_distance_mm ||
        ctx->config.baseline_max_distance_mm > ctx->config.max_distance_mm ||
        ctx->config.approach_distance_mm == 0U ||
        ctx->config.approach_distance_mm >=
            ctx->config.baseline_min_distance_mm -
                ctx->config.min_distance_mm ||
        ctx->config.rearm_ms == 0U ||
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

static uint8_t coordinate_region(int16_t coordinate_q8)
{
    if (coordinate_q8 < 3 * Q8) {
        return 0U;
    }
    if (coordinate_q8 < 5 * Q8) {
        return 1U;
    }
    return 2U;
}

tof_gesture_event_t tof_gesture_get_quadrant(
    const tof_gesture_t *ctx,
    const tof_hand_features_t *features)
{
    if (ctx == NULL || features == NULL || !features->detected) {
        return TOF_GESTURE_NONE;
    }

    uint8_t column = coordinate_region(features->x_q8);
    uint8_t row = coordinate_region(features->y_q8);

    if (ctx->config.x_direction < 0) {
        column = 2U - column;
    }
    if (ctx->config.y_direction < 0) {
        row = 2U - row;
    }

    switch (row * 3U + column) {
    case 0U: return TOF_GESTURE_UP_LEFT;
    case 1U: return TOF_GESTURE_UP;
    case 2U: return TOF_GESTURE_UP_RIGHT;
    case 3U: return TOF_GESTURE_LEFT;
    case 4U: return TOF_GESTURE_CENTER;
    case 5U: return TOF_GESTURE_RIGHT;
    case 6U: return TOF_GESTURE_DOWN_LEFT;
    case 7U: return TOF_GESTURE_DOWN;
    case 8U: return TOF_GESTURE_DOWN_RIGHT;
    default: return TOF_GESTURE_NONE;
    }
}

static bool distance_in_baseline(const tof_gesture_t *ctx, uint16_t distance)
{
    return distance >= ctx->config.baseline_min_distance_mm &&
           distance <= ctx->config.baseline_max_distance_mm;
}

bool tof_gesture_in_reference_range(
    const tof_gesture_t *ctx,
    const tof_hand_features_t *features)
{
    return ctx != NULL && features != NULL && features->detected &&
           distance_in_baseline(ctx, features->distance_mm);
}

static void reset_candidate(tof_gesture_t *ctx)
{
    ctx->candidate_valid = false;
    ctx->stable_frames = 0U;
}

static void reset_approach(tof_gesture_t *ctx)
{
    ctx->approach_frames = 0U;
}

static void update_baseline_candidate(
    tof_gesture_t *ctx,
    const tof_hand_features_t *features,
    tof_gesture_event_t quadrant)
{
    if (!ctx->candidate_valid) {
        ctx->candidate_valid = true;
        ctx->stable_frames = 1U;
        ctx->candidate_quadrant = quadrant;
        ctx->candidate_x_q8 = features->x_q8;
        ctx->candidate_y_q8 = features->y_q8;
        ctx->candidate_distance_mm = features->distance_mm;
        return;
    }

    bool stable = quadrant == ctx->candidate_quadrant &&
        abs_i32((int32_t)features->x_q8 - ctx->candidate_x_q8) <= Q8 / 2 &&
        abs_i32((int32_t)features->y_q8 - ctx->candidate_y_q8) <= Q8 / 2 &&
        abs_i32((int32_t)features->distance_mm -
                ctx->candidate_distance_mm) <= 15;

    if (!stable) {
        ctx->stable_frames = 1U;
        ctx->candidate_quadrant = quadrant;
        ctx->candidate_x_q8 = features->x_q8;
        ctx->candidate_y_q8 = features->y_q8;
        ctx->candidate_distance_mm = features->distance_mm;
        return;
    }

    if (ctx->stable_frames < TOF_GESTURE_REARM_STABLE_FRAMES) {
        ctx->stable_frames++;
    }
    ctx->candidate_x_q8 =
        (int16_t)(((int32_t)ctx->candidate_x_q8 + features->x_q8) / 2);
    ctx->candidate_y_q8 =
        (int16_t)(((int32_t)ctx->candidate_y_q8 + features->y_q8) / 2);
    ctx->candidate_distance_mm =
        (uint16_t)(((uint32_t)ctx->candidate_distance_mm +
                    features->distance_mm) / 2U);
}

static tof_gesture_event_t trigger_action(
    tof_gesture_t *ctx,
    tof_gesture_event_t event,
    uint32_t timestamp)
{
    ctx->armed = false;
    ctx->awaiting_rearm = true;
    ctx->last_event_ms = timestamp;
    ctx->lost_frames = 0U;
    reset_candidate(ctx);
    reset_approach(ctx);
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

    uint32_t now = frame->timestamp_ms;
    bool detected = find_hand(ctx, frame, out);

    if (ctx->awaiting_rearm) {
        if (!rearm_delay_elapsed(now, ctx->last_event_ms,
                                 ctx->config.rearm_ms)) {
            reset_candidate(ctx);
            reset_approach(ctx);
            ctx->lost_frames = 0U;
            return TOF_GESTURE_NONE;
        }

        if (!detected) {
            reset_candidate(ctx);
            reset_approach(ctx);
            if (ctx->lost_frames < TOF_GESTURE_REARM_LOST_FRAMES) {
                ctx->lost_frames++;
            }

            if (ctx->lost_frames >= TOF_GESTURE_REARM_LOST_FRAMES) {
                ctx->awaiting_rearm = false;
                ctx->lost_frames = 0U;
            }
            return TOF_GESTURE_NONE;
        }

        ctx->lost_frames = 0U;
        if (!distance_in_baseline(ctx, out->distance_mm)) {
            reset_candidate(ctx);
            reset_approach(ctx);
            return TOF_GESTURE_NONE;
        }

        update_baseline_candidate(ctx, out,
                                  tof_gesture_get_quadrant(ctx, out));
        if (ctx->stable_frames >= TOF_GESTURE_REARM_STABLE_FRAMES) {
            ctx->awaiting_rearm = false;
            ctx->armed = true;
            ctx->baseline_distance_mm = ctx->candidate_distance_mm;
            reset_candidate(ctx);
            reset_approach(ctx);
        }
        return TOF_GESTURE_NONE;
    }

    if (!detected) {
        ctx->armed = false;
        reset_candidate(ctx);
        reset_approach(ctx);
        return TOF_GESTURE_NONE;
    }

    tof_gesture_event_t quadrant = tof_gesture_get_quadrant(ctx, out);
    if (!ctx->armed) {
        if (!distance_in_baseline(ctx, out->distance_mm)) {
            reset_candidate(ctx);
            reset_approach(ctx);
            return TOF_GESTURE_NONE;
        }

        update_baseline_candidate(ctx, out, quadrant);
        if (ctx->stable_frames >= TOF_GESTURE_REARM_STABLE_FRAMES) {
            ctx->armed = true;
            ctx->baseline_distance_mm = ctx->candidate_distance_mm;
            reset_candidate(ctx);
            reset_approach(ctx);
        }
        return TOF_GESTURE_NONE;
    }

    if (out->distance_mm <= ctx->baseline_distance_mm &&
        ctx->baseline_distance_mm - out->distance_mm >=
            ctx->config.approach_distance_mm) {
        if (ctx->approach_frames == 0U ||
            ctx->approach_quadrant != quadrant) {
            ctx->approach_frames = 1U;
            ctx->approach_quadrant = quadrant;
        } else if (ctx->approach_frames <
                   TOF_GESTURE_APPROACH_STABLE_FRAMES) {
            ctx->approach_frames++;
        }

        if (ctx->approach_frames >= TOF_GESTURE_APPROACH_STABLE_FRAMES) {
            return trigger_action(ctx, quadrant, now);
        }
    } else {
        reset_approach(ctx);
    }

    if (out->distance_mm > ctx->config.baseline_max_distance_mm) {
        ctx->armed = false;
        reset_candidate(ctx);
        reset_approach(ctx);
    }

    return TOF_GESTURE_NONE;
}

const char *tof_gesture_event_name(tof_gesture_event_t event)
{
    switch (event) {
    case TOF_GESTURE_LEFT:  return "LEFT";
    case TOF_GESTURE_RIGHT: return "RIGHT";
    case TOF_GESTURE_UP:    return "UP";
    case TOF_GESTURE_DOWN:  return "DOWN";
    case TOF_GESTURE_UP_LEFT:    return "UP-LEFT";
    case TOF_GESTURE_UP_RIGHT:   return "UP-RIGHT";
    case TOF_GESTURE_DOWN_LEFT:  return "DOWN-LEFT";
    case TOF_GESTURE_DOWN_RIGHT: return "DOWN-RIGHT";
    case TOF_GESTURE_CENTER:     return "CENTER";
    default:                return "none";
    }
}
