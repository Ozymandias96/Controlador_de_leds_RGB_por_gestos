#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#include "tof_display.h"

LOG_MODULE_REGISTER(tof_display, LOG_LEVEL_INF);

#define DISPLAY_WIDTH       320
#define DISPLAY_HEIGHT      480
#define DISPLAY_BAND_HEIGHT 16
#define GRID_X              8
#define GRID_Y              62
#define CELL_SIZE           28
#define CELL_PITCH          30

#define COLOR_BACKGROUND 0x0841
#define COLOR_FOREGROUND 0xFFFF
#define COLOR_SEPARATOR  0x7BEF
#define COLOR_INVALID    0x39E7

static const struct device *const display = DEVICE_DT_GET(DT_NODELABEL(st7796s));
static uint16_t band_buffer[DISPLAY_WIDTH * DISPLAY_BAND_HEIGHT];
static uint16_t *active_band;
static int active_band_y;

static const uint16_t range_colors[] = {
    0xF800, /* near: red */
    0xFD20, /* orange */
    0xFFE0, /* yellow */
    0x07E0, /* green */
    0x07FF, /* cyan */
    0x001F, /* far: blue */
};

static const char *const range_labels[] = {
    "0", "100", "200", "300", "400", "500",
};

static const char *const test_labels[] = {
    "RED", "ORG", "YEL", "GRN", "CYN", "BLU",
};

static const uint8_t font_letters[26][5] = {
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36},
    {0x3E, 0x41, 0x41, 0x41, 0x22}, {0x7F, 0x41, 0x41, 0x22, 0x1C},
    {0x7F, 0x49, 0x49, 0x49, 0x41}, {0x7F, 0x09, 0x09, 0x09, 0x01},
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, {0x7F, 0x08, 0x08, 0x08, 0x7F},
    {0x00, 0x41, 0x7F, 0x41, 0x00}, {0x20, 0x40, 0x41, 0x3F, 0x01},
    {0x7F, 0x08, 0x14, 0x22, 0x41}, {0x7F, 0x40, 0x40, 0x40, 0x40},
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F},
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, {0x7F, 0x09, 0x09, 0x09, 0x06},
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, {0x7F, 0x09, 0x19, 0x29, 0x46},
    {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7F, 0x01, 0x01},
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, {0x1F, 0x20, 0x40, 0x20, 0x1F},
    {0x7F, 0x20, 0x18, 0x20, 0x7F}, {0x63, 0x14, 0x08, 0x14, 0x63},
    {0x07, 0x08, 0x70, 0x08, 0x07}, {0x61, 0x51, 0x49, 0x45, 0x43},
};

static const uint8_t font_digits[10][5] = {
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00},
    {0x62, 0x51, 0x49, 0x49, 0x46}, {0x22, 0x41, 0x49, 0x49, 0x36},
    {0x18, 0x14, 0x12, 0x7F, 0x10}, {0x2F, 0x49, 0x49, 0x49, 0x31},
    {0x3E, 0x49, 0x49, 0x49, 0x32}, {0x01, 0x71, 0x09, 0x05, 0x03},
    {0x36, 0x49, 0x49, 0x49, 0x36}, {0x26, 0x49, 0x49, 0x49, 0x3E},
};

static const uint8_t *font_glyph(char character)
{
    static const uint8_t dash[5] = {0x08, 0x08, 0x08, 0x08, 0x08};
    static const uint8_t period[5] = {0x00, 0x60, 0x60, 0x00, 0x00};
    static const uint8_t colon[5] = {0x00, 0x36, 0x36, 0x00, 0x00};
    static const uint8_t blank[5] = {0};

    if (character >= 'a' && character <= 'z') {
        character -= 'a' - 'A';
    }

    if (character >= 'A' && character <= 'Z') {
        return font_letters[character - 'A'];
    }

    if (character >= '0' && character <= '9') {
        return font_digits[character - '0'];
    }

    switch (character) {
    case '-':
        return dash;
    case '.':
        return period;
    case ':':
        return colon;
    default:
        return blank;
    }
}

static void fill_rect(int x, int y, int width, int height, uint16_t color)
{
    int x_end = MIN(x + width, DISPLAY_WIDTH);
    int y_end = MIN(y + height, active_band_y + DISPLAY_BAND_HEIGHT);
    int clipped_y = MAX(y, active_band_y);
    uint16_t pixel = sys_cpu_to_be16(color);

    x = MAX(x, 0);

    for (int row = clipped_y; row < y_end; row++) {
        for (int column = x; column < x_end; column++) {
            active_band[(row - active_band_y) * DISPLAY_WIDTH + column] = pixel;
        }
    }
}

static void draw_text(int x, int y, const char *text, uint8_t scale,
                      uint16_t color)
{
    for (; *text != '\0'; text++, x += 6 * scale) {
        const uint8_t *glyph = font_glyph(*text);

        for (int column = 0; column < 5; column++) {
            for (int row = 0; row < 7; row++) {
                if ((glyph[column] & BIT(row)) != 0U) {
                    fill_rect(x + column * scale, y + row * scale,
                              scale, scale, color);
                }
            }
        }
    }
}

static void draw_text_bold(int x, int y, const char *text, uint8_t scale,
                           uint16_t color)
{
    draw_text(x, y, text, scale, color);
    draw_text(x + 1, y, text, scale, color);
}

static void draw_line(int x0, int y0, int x1, int y1, uint16_t color)
{
    int dx = x1 - x0;
    int sx = dx < 0 ? -1 : 1;
    int dy = y1 - y0;
    int sy = dy < 0 ? -1 : 1;
    dx = dx < 0 ? -dx : dx;
    dy = dy < 0 ? -dy : dy;
    int error = dx - dy;

    while (true) {
        fill_rect(x0, y0, 2, 2, color);
        if (x0 == x1 && y0 == y1) {
            break;
        }

        int doubled_error = 2 * error;
        if (doubled_error > -dy) {
            error -= dy;
            x0 += sx;
        }
        if (doubled_error < dx) {
            error += dx;
            y0 += sy;
        }
    }
}

static void draw_diagonal_arrow(int x, int y, tof_gesture_event_t gesture)
{
    int tip_x;
    int tip_y;
    int tail_x;
    int tail_y;
    int wing1_x;
    int wing1_y;
    int wing2_x;
    int wing2_y;

    switch (gesture) {
    case TOF_GESTURE_UP_LEFT:
        tip_x = x + 4; tip_y = y + 4;
        tail_x = x + 28; tail_y = y + 28;
        wing1_x = x + 14; wing1_y = y + 4;
        wing2_x = x + 4; wing2_y = y + 14;
        break;
    case TOF_GESTURE_UP_RIGHT:
        tip_x = x + 28; tip_y = y + 4;
        tail_x = x + 4; tail_y = y + 28;
        wing1_x = x + 18; wing1_y = y + 4;
        wing2_x = x + 28; wing2_y = y + 14;
        break;
    case TOF_GESTURE_DOWN_LEFT:
        tip_x = x + 4; tip_y = y + 28;
        tail_x = x + 28; tail_y = y + 4;
        wing1_x = x + 14; wing1_y = y + 28;
        wing2_x = x + 4; wing2_y = y + 18;
        break;
    case TOF_GESTURE_DOWN_RIGHT:
        tip_x = x + 28; tip_y = y + 28;
        tail_x = x + 4; tail_y = y + 4;
        wing1_x = x + 18; wing1_y = y + 28;
        wing2_x = x + 28; wing2_y = y + 18;
        break;
    default:
        return;
    }

    draw_line(tail_x, tail_y, tip_x, tip_y, COLOR_FOREGROUND);
    draw_line(tip_x, tip_y, wing1_x, wing1_y, COLOR_FOREGROUND);
    draw_line(tip_x, tip_y, wing2_x, wing2_y, COLOR_FOREGROUND);
}

static void draw_gesture_arrow(int x, int y, tof_gesture_event_t gesture)
{
    const uint16_t color = COLOR_FOREGROUND;

    switch (gesture) {
    case TOF_GESTURE_UP_LEFT:
    case TOF_GESTURE_UP_RIGHT:
    case TOF_GESTURE_DOWN_LEFT:
    case TOF_GESTURE_DOWN_RIGHT:
        draw_diagonal_arrow(x, y, gesture);
        break;
    case TOF_GESTURE_LEFT:
        fill_rect(x + 12, y + 14, 24, 6, color);
        for (int i = 0; i < 13; i++) {
            fill_rect(x + 12 - i, y + 3 + i, 2, 2, color);
            fill_rect(x + 12 - i, y + 29 - i, 2, 2, color);
        }
        break;
    case TOF_GESTURE_RIGHT:
        fill_rect(x + 4, y + 14, 24, 6, color);
        for (int i = 0; i < 13; i++) {
            fill_rect(x + 27 + i, y + 3 + i, 2, 2, color);
            fill_rect(x + 27 + i, y + 29 - i, 2, 2, color);
        }
        break;
    case TOF_GESTURE_UP:
        fill_rect(x + 14, y + 12, 6, 24, color);
        for (int i = 0; i < 13; i++) {
            fill_rect(x + 3 + i, y + 12 - i, 2, 2, color);
            fill_rect(x + 29 - i, y + 12 - i, 2, 2, color);
        }
        break;
    case TOF_GESTURE_DOWN:
        fill_rect(x + 14, y + 4, 6, 24, color);
        for (int i = 0; i < 13; i++) {
            fill_rect(x + 3 + i, y + 27 + i, 2, 2, color);
            fill_rect(x + 29 - i, y + 27 + i, 2, 2, color);
        }
        break;
    default:
        break;
    }
}

static void draw_quadrant_grid(void)
{
    const uint16_t color = COLOR_SEPARATOR;
    const int map_width = 8 * CELL_PITCH - (CELL_PITCH - CELL_SIZE);
    const int map_height = map_width;
    const int vertical_1 = GRID_X + 3 * CELL_PITCH - 1;
    const int vertical_2 = GRID_X + 5 * CELL_PITCH - 1;
    const int horizontal_1 = GRID_Y + 3 * CELL_PITCH - 1;
    const int horizontal_2 = GRID_Y + 5 * CELL_PITCH - 1;

    fill_rect(vertical_1, GRID_Y, 1, map_height, color);
    fill_rect(vertical_2, GRID_Y, 1, map_height, color);
    fill_rect(GRID_X, horizontal_1, map_width, 1, color);
    fill_rect(GRID_X, horizontal_2, map_width, 1, color);
}

static void draw_quadrant_highlight(tof_gesture_event_t quadrant,
                                    uint16_t color)
{
    int row;
    int column;

    switch (quadrant) {
    case TOF_GESTURE_UP_LEFT:    row = 0; column = 0; break;
    case TOF_GESTURE_UP:         row = 0; column = 1; break;
    case TOF_GESTURE_UP_RIGHT:   row = 0; column = 2; break;
    case TOF_GESTURE_LEFT:       row = 1; column = 0; break;
    case TOF_GESTURE_CENTER:     row = 1; column = 1; break;
    case TOF_GESTURE_RIGHT:      row = 1; column = 2; break;
    case TOF_GESTURE_DOWN_LEFT:  row = 2; column = 0; break;
    case TOF_GESTURE_DOWN:       row = 2; column = 1; break;
    case TOF_GESTURE_DOWN_RIGHT: row = 2; column = 2; break;
    default:
        return;
    }

    static const int x_positions[] = {
        GRID_X, GRID_X + 3 * CELL_PITCH, GRID_X + 5 * CELL_PITCH
    };
    static const int y_positions[] = {
        GRID_Y, GRID_Y + 3 * CELL_PITCH, GRID_Y + 5 * CELL_PITCH
    };
    static const int widths[] = {
        3 * CELL_PITCH, 2 * CELL_PITCH,
        3 * CELL_PITCH - (CELL_PITCH - CELL_SIZE)
    };
    static const int heights[] = {
        3 * CELL_PITCH, 2 * CELL_PITCH,
        3 * CELL_PITCH - (CELL_PITCH - CELL_SIZE)
    };
    int x = x_positions[column];
    int y = y_positions[row];
    int width = widths[column];
    int height = heights[row];

    fill_rect(x, y, width, 2, color);
    fill_rect(x, y + height - 2, width, 2, color);
    fill_rect(x, y, 2, height, color);
    fill_rect(x + width - 2, y, 2, height, color);
}

static uint16_t distance_color(int16_t distance_mm)
{
    if (distance_mm < 0 || distance_mm > TOF_MAX_DISTANCE_MM) {
        return COLOR_INVALID;
    }

    const uint32_t segment_size =
        TOF_MAX_DISTANCE_MM / (ARRAY_SIZE(range_colors) - 1U);
    uint32_t segment = (uint32_t)distance_mm / segment_size;

    if (segment >= ARRAY_SIZE(range_colors) - 1U) {
        return range_colors[ARRAY_SIZE(range_colors) - 1U];
    }

    uint32_t position = (uint32_t)distance_mm - segment * segment_size;
    uint16_t start_color = range_colors[segment];
    uint16_t end_color = range_colors[segment + 1U];

    uint32_t red = ((((start_color >> 11) & 0x1FU) *
                     (segment_size - position)) +
                    (((end_color >> 11) & 0x1FU) * position) +
                    segment_size / 2U) / segment_size;
    uint32_t green = ((((start_color >> 5) & 0x3FU) *
                       (segment_size - position)) +
                      (((end_color >> 5) & 0x3FU) * position) +
                      segment_size / 2U) / segment_size;
    uint32_t blue = (((start_color & 0x1FU) * (segment_size - position)) +
                     ((end_color & 0x1FU) * position) +
                     segment_size / 2U) / segment_size;

    return (uint16_t)((red << 11) | (green << 5) | blue);
}

static void draw_ui_band(const VL53L7CX_ResultsData *results,
                         uint32_t fps_tenths,
                         uint32_t frame_count,
                         tof_gesture_event_t gesture,
                         tof_gesture_event_t live_quadrant,
                         bool target_in_range,
                         const char *color_name,
                         uint8_t brightness,
                         bool led_enabled,
                         int band_y)
{
    char text[24];
    int32_t distance_sum = 0;
    int16_t min_distance = INT16_MAX;
    int16_t max_distance = 0;
    uint32_t valid_zones = 0;
    uint32_t target_count = 0;

    active_band = band_buffer;
    active_band_y = band_y;

    for (size_t i = 0; i < ARRAY_SIZE(band_buffer); i++) {
        band_buffer[i] = COLOR_BACKGROUND;  /* Sin sys_cpu_to_be16(COLOR_BACKGROUND) */
    }

    draw_text(10, 14, "DIST MM", 2, COLOR_FOREGROUND);
    draw_text(258, 18, "ST7796S", 1, COLOR_FOREGROUND);
    fill_rect(8, 40, 304, 1, COLOR_SEPARATOR);
    fill_rect(252, 50, 1, 260, COLOR_SEPARATOR);

    for (uint32_t row = 0; row < 8; row++) {
        for (uint32_t column = 0; column < 8; column++) {
            uint32_t zone = row * 8U + (7U - column);
            uint32_t target = zone * VL53L7CX_NB_TARGET_PER_ZONE;
            int tile_x = GRID_X + column * CELL_PITCH;
            int tile_y = GRID_Y + row * CELL_PITCH;
            bool valid = results->nb_target_detected[zone] > 0U &&
                         results->target_status[target] == 5U &&
                         results->distance_mm[target] >= 0 &&
                         results->distance_mm[target] <= TOF_MAX_DISTANCE_MM;
            int16_t distance = valid ? results->distance_mm[target] : -1;

            if (valid) {
                distance_sum += distance;
                min_distance = MIN(min_distance, distance);
                max_distance = MAX(max_distance, distance);
                valid_zones++;
                target_count += results->nb_target_detected[zone];
            }

            fill_rect(tile_x, tile_y, CELL_SIZE, CELL_SIZE,
                      valid ? distance_color(distance) : COLOR_INVALID);

            if (valid) {
                char zone_text[8];
                snprintk(zone_text, sizeof(zone_text), "%d", distance);
                uint16_t text_color =
                    distance >= 350 ? 0x0000 : COLOR_FOREGROUND;
                draw_text(tile_x + 2, tile_y + 10, zone_text, 1, text_color);
            }
        }
    }
    draw_quadrant_grid();
    if (gesture != TOF_GESTURE_NONE) {
        draw_quadrant_highlight(gesture, 0xF800);
    } else if (target_in_range) {
        draw_quadrant_highlight(live_quadrant, COLOR_FOREGROUND);
    } else if (live_quadrant != TOF_GESTURE_NONE) {
        draw_quadrant_highlight(live_quadrant, COLOR_SEPARATOR);
    }

    snprintk(text, sizeof(text), "FPS %u.%u",
             fps_tenths / 10U, fps_tenths % 10U);
    draw_text(258, 60, text, 1, COLOR_FOREGROUND);

    if (valid_zones > 0U) {
        snprintk(text, sizeof(text), "MIN %d", min_distance);
        draw_text(258, 88, text, 1, COLOR_FOREGROUND);
        snprintk(text, sizeof(text), "AVG %d",
                 distance_sum / (int32_t)valid_zones);
        draw_text(258, 110, text, 1, COLOR_FOREGROUND);
        snprintk(text, sizeof(text), "MAX %d", max_distance);
        draw_text(258, 132, text, 1, COLOR_FOREGROUND);
    } else {
        draw_text(258, 88, "MIN ---", 1, COLOR_FOREGROUND);
        draw_text(258, 110, "AVG ---", 1, COLOR_FOREGROUND);
        draw_text(258, 132, "MAX ---", 1, COLOR_FOREGROUND);
    }

    snprintk(text, sizeof(text), "TGT %u", target_count);
    draw_text(258, 154, text, 1, COLOR_FOREGROUND);
    snprintk(text, sizeof(text), "ZONE %u", valid_zones);
    draw_text(258, 176, text, 1, COLOR_FOREGROUND);
    snprintk(text, sizeof(text), "FRAME %u", frame_count);
    draw_text(258, 198, text, 1, COLOR_FOREGROUND);
    draw_text(258, 220, "CUADRANTE", 1, COLOR_FOREGROUND);
    fill_rect(258, 240, 8, 8, COLOR_SEPARATOR);
    draw_text(270, 241, "SIN DET", 1, COLOR_FOREGROUND);
    fill_rect(258, 258, 8, 8, COLOR_FOREGROUND);
    draw_text(270, 259, "EN RANGO", 1, COLOR_FOREGROUND);
    fill_rect(258, 276, 8, 8, 0xF800);
    draw_text(270, 277, "SELEC", 1, COLOR_FOREGROUND);
    fill_rect(258, 294, 8, 8, COLOR_SEPARATOR);
    draw_text(270, 295, "FUERA R", 1, COLOR_FOREGROUND);
    draw_text(16, 350, gesture == TOF_GESTURE_NONE ? "LISTO" : "ACCION",
              1, COLOR_FOREGROUND);
    draw_text_bold(16, 366, tof_gesture_event_name(gesture), 2,
                   COLOR_FOREGROUND);
    bool diagonal = gesture == TOF_GESTURE_UP_LEFT ||
                    gesture == TOF_GESTURE_UP_RIGHT ||
                    gesture == TOF_GESTURE_DOWN_LEFT ||
                    gesture == TOF_GESTURE_DOWN_RIGHT;
    draw_gesture_arrow(diagonal ? 144 : 112, 358, gesture);
    draw_text(180, 350, led_enabled ? "LED ON" : "LED OFF", 1,
              COLOR_FOREGROUND);
    draw_text(180, 370, "COLOR", 1, COLOR_FOREGROUND);
    draw_text_bold(180, 386, color_name, 1, COLOR_FOREGROUND);
    draw_text(16, 410, "BRILLO", 1, COLOR_FOREGROUND);
    snprintk(text, sizeof(text), "%u", (unsigned int)brightness);
    draw_text(58, 410, text, 1, COLOR_FOREGROUND);
    fill_rect(112, 410, 128, 10, COLOR_SEPARATOR);
    int brightness_width = (128 * brightness) / UINT8_MAX;
    if (brightness_width > 0) {
        fill_rect(112, 410, brightness_width, 10, 0x07E0);
    }

    fill_rect(8, 314, 238, 1, COLOR_SEPARATOR);
    for (size_t i = 0; i < ARRAY_SIZE(range_colors); i++) {
        int x = 8 + (int)i * 40;
        fill_rect(x + 3, 318, 24, 6, range_colors[i]);
        draw_text(x, 328, range_labels[i], 1, COLOR_FOREGROUND);
    }
}

static int show_test_pattern(void)
{
    struct display_buffer_descriptor descriptor = {
        .buf_size = sizeof(band_buffer),
        .width = DISPLAY_WIDTH,
        .height = DISPLAY_BAND_HEIGHT,
        .pitch = DISPLAY_WIDTH,
        .frame_incomplete = true,
    };

    for (int band_y = 0; band_y < DISPLAY_HEIGHT;
         band_y += DISPLAY_BAND_HEIGHT) {
        active_band = band_buffer;
        active_band_y = band_y;

        for (size_t i = 0; i < ARRAY_SIZE(band_buffer); i++) {
            band_buffer[i] = sys_cpu_to_be16(COLOR_BACKGROUND);
        }

        draw_text(10, 15, "ST7796S TEST", 2, COLOR_FOREGROUND);
        for (size_t i = 0; i < ARRAY_SIZE(range_colors); i++) {
            int x = 10 + (int)i * 50;
            fill_rect(x, 70, 45, 290, range_colors[i]);
            draw_text(x + 12, 370, test_labels[i], 1, COLOR_FOREGROUND);
        }
        draw_text(10, 440, "P2.06-10", 2, COLOR_FOREGROUND);

        descriptor.frame_incomplete = band_y + DISPLAY_BAND_HEIGHT < DISPLAY_HEIGHT;
        int ret = display_write(display, 0, band_y, &descriptor, band_buffer);
        if (ret != 0) {
            LOG_ERR("Fallo al escribir el patron de prueba (banda %d): %d",
                    band_y, ret);
            return ret;
        }
    }

    return 0;
}

int tof_display_init(void)
{
    struct display_capabilities capabilities;
    int ret;

    if (!device_is_ready(display)) {
        LOG_ERR("El dispositivo ST7796S no esta listo");
        return -ENODEV;
    }

    ret = display_set_pixel_format(display, PIXEL_FORMAT_RGB_565);
    if (ret != 0) {
        LOG_ERR("No se pudo configurar RGB565: %d", ret);
        return ret;
    }

    display_get_capabilities(display, &capabilities);
    if (capabilities.x_resolution != DISPLAY_WIDTH ||
        capabilities.y_resolution != DISPLAY_HEIGHT) {
        LOG_ERR("Resolucion inesperada: %ux%u",
                (unsigned int)capabilities.x_resolution,
                (unsigned int)capabilities.y_resolution);
        return -ENOTSUP;
    }

    if ((capabilities.supported_pixel_formats & PIXEL_FORMAT_RGB_565) == 0U) {
        LOG_ERR("El ST7796S no reporta soporte RGB565");
        return -ENOTSUP;
    }

    ret = display_blanking_off(display);
    if (ret != 0) {
        LOG_ERR("No se pudo habilitar la pantalla: %d", ret);
        return ret;
    }

    ret = show_test_pattern();
    if (ret != 0) {
        return ret;
    }

    LOG_INF("Pantalla ST7796S lista: %ux%u RGB565",
            (unsigned int)capabilities.x_resolution,
            (unsigned int)capabilities.y_resolution);
    LOG_INF("Patron de prueba: barras rojo a azul");
    return 0;
}

int tof_display_update(const VL53L7CX_ResultsData *results,
                       uint32_t fps_tenths,
                       uint32_t frame_count,
                       tof_gesture_event_t gesture,
                       tof_gesture_event_t live_quadrant,
                       bool target_in_range,
                       const char *color_name,
                       uint8_t brightness,
                       bool led_enabled)
{
    struct display_buffer_descriptor descriptor = {
        .buf_size = sizeof(band_buffer),
        .width = DISPLAY_WIDTH,
        .height = DISPLAY_BAND_HEIGHT,
        .pitch = DISPLAY_WIDTH,
        .frame_incomplete = true,
    };

    if (results == NULL || color_name == NULL) {
        return -EINVAL;
    }

    for (int band_y = 0; band_y < DISPLAY_HEIGHT;
         band_y += DISPLAY_BAND_HEIGHT) {
        draw_ui_band(results, fps_tenths, frame_count, gesture,
                     live_quadrant, target_in_range, color_name,
                     brightness, led_enabled, band_y);
        descriptor.frame_incomplete = band_y + DISPLAY_BAND_HEIGHT < DISPLAY_HEIGHT;

        int ret = display_write(display, 0, band_y, &descriptor, band_buffer);
        if (ret != 0) {
            LOG_ERR("Error actualizando pantalla (banda %d): %d", band_y, ret);
            return ret;
        }
    }

    return 0;
}
