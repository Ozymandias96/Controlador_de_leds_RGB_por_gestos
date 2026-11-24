#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/led_strip.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include "vl53l7cx_api.h"
#include "platform.h"
#include "tof_display.h"
#include "tof_gesture.h"


LOG_MODULE_REGISTER(tof_test, LOG_LEVEL_INF);

#define TOF_I2C_ADDRESS_ST       0x52 // 0x52 >> 1 = 0x29
#define TOF_RESOLUTION           VL53L7CX_RESOLUTION_8X8
#define TOF_FREQUENCY_HZ         15
#define TOF_DISPLAY_INTERVAL     4
#define TOF_GESTURE_QUEUE_DEPTH  4
#define TOF_SENSOR_STACK_SIZE    6144
#define TOF_GESTURE_STACK_SIZE   4096
#define TOF_DISPLAY_STACK_SIZE   4096
#define LED_STRIP_NUM_PIXELS     24
#define LED_BRIGHTNESS_STEP      20
#define GESTURE_DISPLAY_TIME_MS  1000U


static const struct gpio_dt_spec pin_tof_lpn =
    GPIO_DT_SPEC_GET(DT_NODELABEL(tof_lpn), gpios);

static const struct gpio_dt_spec pin_tof_iic_rst =
    GPIO_DT_SPEC_GET(DT_NODELABEL(tof_iic_rst), gpios);

const struct device *i2c_dev = DEVICE_DT_GET(DT_NODELABEL(i2c22));

static VL53L7CX_Configuration Dev;
static VL53L7CX_ResultsData Results;
static VL53L7CX_ResultsData display_results;
static VL53L7CX_ResultsData render_results;
static uint32_t display_fps_tenths;
static uint32_t display_frame_count;
static struct k_mutex results_mutex;
static struct k_spinlock gesture_display_lock;
static tof_gesture_event_t displayed_gesture;
static tof_gesture_event_t live_quadrant;
static bool live_target_in_range;
static uint32_t gesture_display_expiry_ms;
static size_t displayed_color_index;
static uint8_t displayed_brightness = 50U;
static bool displayed_led_enabled;

static tof_gesture_t gesture_ctx;
static const struct device *const led_strip =
    DEVICE_DT_GET(DT_CHOSEN(zephyr_led_strip));
static struct led_rgb led_pixels[LED_STRIP_NUM_PIXELS];

K_MSGQ_DEFINE(tof_gesture_queue, sizeof(tof_gesture_frame_t),
              TOF_GESTURE_QUEUE_DEPTH, 4);
K_THREAD_STACK_DEFINE(tof_sensor_stack, TOF_SENSOR_STACK_SIZE);
K_THREAD_STACK_DEFINE(tof_gesture_stack, TOF_GESTURE_STACK_SIZE);
K_THREAD_STACK_DEFINE(tof_display_stack, TOF_DISPLAY_STACK_SIZE);
K_SEM_DEFINE(display_update_sem, 0, 1);
static struct k_thread tof_sensor_thread;
static struct k_thread tof_gesture_thread;
static struct k_thread tof_display_thread;

static const struct led_rgb led_colors[] = {
    {.r = 255U, .g = 0U, .b = 0U},
    {.r = 0U, .g = 255U, .b = 0U},
    {.r = 0U, .g = 0U, .b = 255U},
    {.r = 255U, .g = 160U, .b = 0U},
    {.r = 0U, .g = 255U, .b = 255U},
    {.r = 255U, .g = 0U, .b = 255U},
    {.r = 255U, .g = 255U, .b = 255U},
};
static const char *const led_color_names[] = {
    "ROJO", "VERDE", "AZUL", "NARANJA", "CIAN", "MAGENTA", "BLANCO",
};
static size_t led_color_index;
static uint8_t led_brightness = 50U;
static uint8_t led_last_nonzero_brightness = 50U;
static bool led_enabled;


static int tof_init(void)
{
    uint8_t status, isAlive;

    /* Inicializar la capa Zephyr */
    Dev.platform.i2c_dev = i2c_dev;
    Dev.platform.address = TOF_I2C_ADDRESS_ST;
    Dev.platform.use_lpn = false;

    if (!device_is_ready(Dev.platform.i2c_dev)) {
        LOG_ERR("Controlador I2C no disponible");
        return -ENODEV;
    }

    // i2c_scan(i2c_dev);
    
    /* (Optional) Check if there is a VL53L7CX sensor connected */
	status = vl53l7cx_is_alive(&Dev, &isAlive);
	if(!isAlive || status)
	{
		LOG_ERR("VL53L7CX not detected at requested address ! ");
		return status;
	}else
    {
        LOG_INF("VL53L7CX detected. ");
    }

    /* Inicializar VL53L7CX mediante la ULD de ST */
    status = vl53l7cx_init(&Dev);

    if (status != 0) {
        LOG_ERR("Error inicializando VL53L7CX: %u", status);
        return -EIO;
    }

    LOG_INF("VL53L7CX inicializado");

    /* Seleccionar resolución 8x8 */
    status = vl53l7cx_set_resolution(&Dev, TOF_RESOLUTION);

    if (status != 0) {
        LOG_ERR("Error configurando resolucion: %u", status);
        return -EIO;
    }

    /* Configurar frecuencia de medición */
    status = vl53l7cx_set_ranging_frequency_hz(&Dev, TOF_FREQUENCY_HZ);

    if (status != 0) {
        LOG_ERR("Error configurando frecuencia: %u", status);
        return -EIO;
    }

    uint8_t frequency = 0;

    status = vl53l7cx_get_ranging_frequency_hz(&Dev, &frequency);

    if (status == 0) {
        LOG_INF("Frecuencia configurada: %u Hz", frequency);
    }

    /* Comenzar mediciones */
    status = vl53l7cx_start_ranging(&Dev);

    if (status != 0) {
        LOG_ERR("Error iniciando mediciones: %u", status);
        return -EIO;
    }

    LOG_INF("Mediciones iniciadas: 8x8 a %d Hz",
            TOF_FREQUENCY_HZ);

    return 0;
}

static int gesture_init(void)
{
    tof_gesture_config_t config;

    tof_gesture_default_config(&config);
    config.min_distance_mm = 30U;
    config.max_distance_mm = 300U;
    config.baseline_min_distance_mm = TOF_GESTURE_BASELINE_MIN_MM;
    config.baseline_max_distance_mm = TOF_GESTURE_BASELINE_MAX_MM;
    config.approach_distance_mm = TOF_GESTURE_APPROACH_MM;
    config.min_hand_area = 2U;
    config.rearm_ms = 600U;
    config.x_direction = -1;
    config.y_direction = 1;

    int ret = tof_gesture_init(&gesture_ctx, &config);
    if (ret != 0) {
        LOG_ERR("Error inicializando reconocedor de gestos: %d", ret);
        return ret;
    }

    LOG_INF("Reconocedor de gestos inicializado");
    return 0;
}

static int led_update(void)
{
    const struct led_rgb color = led_colors[led_color_index];

    for (size_t i = 0U; i < ARRAY_SIZE(led_pixels); i++) {
        led_pixels[i].r = led_enabled ?
            (uint8_t)(((uint16_t)color.r * led_brightness) / UINT8_MAX) : 0U;
        led_pixels[i].g = led_enabled ?
            (uint8_t)(((uint16_t)color.g * led_brightness) / UINT8_MAX) : 0U;
        led_pixels[i].b = led_enabled ?
            (uint8_t)(((uint16_t)color.b * led_brightness) / UINT8_MAX) : 0U;
    }

    int ret = led_strip_update_rgb(led_strip, led_pixels,
                                   ARRAY_SIZE(led_pixels));
    return ret;
}

static int led_apply_gesture(tof_gesture_event_t event)
{
    size_t previous_color = led_color_index;
    uint8_t previous_brightness = led_brightness;
    uint8_t previous_last_nonzero_brightness =
        led_last_nonzero_brightness;
    bool previous_enabled = led_enabled;

    switch (event) {
    case TOF_GESTURE_LEFT:
        led_color_index = (led_color_index + ARRAY_SIZE(led_colors) - 1U) %
                          ARRAY_SIZE(led_colors);
        break;
    case TOF_GESTURE_RIGHT:
        led_color_index = (led_color_index + 1U) % ARRAY_SIZE(led_colors);
        break;
    case TOF_GESTURE_UP:
        led_brightness = led_brightness > UINT8_MAX - LED_BRIGHTNESS_STEP ?
                         UINT8_MAX :
                         led_brightness + LED_BRIGHTNESS_STEP;
        break;
    case TOF_GESTURE_DOWN:
        led_brightness = led_brightness < LED_BRIGHTNESS_STEP ?
                         0U :
                         led_brightness - LED_BRIGHTNESS_STEP;
        break;
    case TOF_GESTURE_CENTER:
        led_enabled = !led_enabled;
        if (led_enabled && led_brightness == 0U) {
            led_brightness = led_last_nonzero_brightness;
        }
        break;
    default:
        return 0;
    }

    if (led_brightness > 0U) {
        led_last_nonzero_brightness = led_brightness;
    }

    if (previous_color == led_color_index &&
        previous_brightness == led_brightness &&
        previous_enabled == led_enabled) {
        return 0;
    }

    int ret = led_update();
    if (ret < 0) {
        led_color_index = previous_color;
        led_brightness = previous_brightness;
        led_last_nonzero_brightness = previous_last_nonzero_brightness;
        led_enabled = previous_enabled;
    }

    return ret;
}

static tof_gesture_event_t get_displayed_gesture(uint32_t now,
                                                  uint32_t *expiry_ms)
{
    k_spinlock_key_t key = k_spin_lock(&gesture_display_lock);
    tof_gesture_event_t event = displayed_gesture;
    uint32_t expiry = gesture_display_expiry_ms;
    k_spin_unlock(&gesture_display_lock, key);

    if (expiry_ms != NULL) {
        *expiry_ms = expiry;
    }

    if (event != TOF_GESTURE_NONE && (int32_t)(now - expiry) >= 0) {
        return TOF_GESTURE_NONE;
    }

    return event;
}

static void publish_gesture(tof_gesture_event_t event)
{
    uint32_t expiry_ms = k_uptime_get_32() + GESTURE_DISPLAY_TIME_MS;
    k_spinlock_key_t key = k_spin_lock(&gesture_display_lock);
    displayed_gesture = event;
    gesture_display_expiry_ms = expiry_ms;
    displayed_color_index = led_color_index;
    displayed_brightness = led_brightness;
    displayed_led_enabled = led_enabled;
    k_spin_unlock(&gesture_display_lock, key);

    k_sem_give(&display_update_sem);
}

static void publish_tracking_state(tof_gesture_event_t quadrant,
                                  bool target_in_range)
{
    k_spinlock_key_t key = k_spin_lock(&gesture_display_lock);
    bool changed = live_quadrant != quadrant ||
                   live_target_in_range != target_in_range;
    live_quadrant = quadrant;
    live_target_in_range = target_in_range;
    k_spin_unlock(&gesture_display_lock, key);

    if (changed) {
        k_sem_give(&display_update_sem);
    }
}

static void tof_convert_frame(tof_gesture_frame_t *frame)
{
    frame->timestamp_ms = k_uptime_get_32();

    for (uint32_t zone = 0U; zone < TOF_GESTURE_ZONE_COUNT; zone++) {
        uint32_t target = zone * VL53L7CX_NB_TARGET_PER_ZONE;
        uint8_t target_status = Results.target_status[target];
        int16_t distance = Results.distance_mm[target];

        if (Results.nb_target_detected[zone] > 0U &&
            (target_status == 5U || target_status == 9U) &&
            distance > 0) {
            frame->distance_mm[zone] = (uint16_t)distance;
            frame->target_status[zone] = target_status;
        } else {
            frame->distance_mm[zone] = 0U;
            frame->target_status[zone] = 0U;
        }
    }
}

static void tof_gesture_task(void *arg1, void *arg2, void *arg3)
{
    tof_gesture_frame_t frame;
    tof_hand_features_t features;

    ARG_UNUSED(arg1);
    ARG_UNUSED(arg2);
    ARG_UNUSED(arg3);

    while (true) {
        int ret = k_msgq_get(&tof_gesture_queue, &frame, K_FOREVER);
        if (ret != 0) {
            LOG_ERR("Error obteniendo trama para reconocimiento: %d", ret);
            continue;
        }

        tof_gesture_event_t event =
            tof_gesture_process(&gesture_ctx, &frame, &features);
        tof_gesture_event_t quadrant =
            tof_gesture_get_quadrant(&gesture_ctx, &features);
        bool target_in_range =
            tof_gesture_in_reference_range(&gesture_ctx, &features);
        publish_tracking_state(quadrant, target_in_range);

        if (event != TOF_GESTURE_NONE) {
            int led_ret = led_apply_gesture(event);
            if (led_ret < 0) {
                LOG_ERR("No se pudo aplicar el gesto al aro LED: %d",
                        led_ret);
            }
            publish_gesture(event);
            LOG_INF("ACCION DETECTADA: %s", tof_gesture_event_name(event));
        }
    }
}

static void tof_display_task(void *arg1, void *arg2, void *arg3)
{
    ARG_UNUSED(arg1);
    ARG_UNUSED(arg2);
    ARG_UNUSED(arg3);

    while (true) {
        uint32_t now = k_uptime_get_32();
        uint32_t expiry_ms;
        tof_gesture_event_t event = get_displayed_gesture(now, &expiry_ms);
        k_timeout_t timeout = K_FOREVER;

        if (event != TOF_GESTURE_NONE) {
            int32_t remaining_ms = (int32_t)(expiry_ms - now);
            timeout = K_MSEC(MAX(remaining_ms, 0));
        }

        int ret = k_sem_take(&display_update_sem, timeout);
        if (ret != 0 && ret != -EAGAIN) {
            LOG_ERR("Error esperando actualizacion de pantalla: %d", ret);
            continue;
        }

        k_mutex_lock(&results_mutex, K_FOREVER);
        render_results = display_results;
        uint32_t fps_tenths = display_fps_tenths;
        uint32_t frame_count = display_frame_count;
        k_mutex_unlock(&results_mutex);

        k_spinlock_key_t key = k_spin_lock(&gesture_display_lock);
        size_t color_index = displayed_color_index;
        uint8_t brightness = displayed_brightness;
        bool led_enabled = displayed_led_enabled;
        tof_gesture_event_t quadrant = live_quadrant;
        bool target_in_range = live_target_in_range;
        k_spin_unlock(&gesture_display_lock, key);

        event = get_displayed_gesture(k_uptime_get_32(), NULL);
        ret = tof_display_update(&render_results, fps_tenths, frame_count,
                                 event, quadrant, target_in_range,
                                 led_color_names[color_index], brightness,
                                 led_enabled);
        if (ret != 0) {
            LOG_ERR("No se pudo actualizar la pantalla: %d", ret);
        }
    }
}

static void tof_sensor_task(void *arg1, void *arg2, void *arg3)
{
    uint8_t is_ready = 0;
    uint8_t status;

    uint32_t frame_count = 0;
    int64_t last_frame_time = 0;

    ARG_UNUSED(arg1);
    ARG_UNUSED(arg2);
    ARG_UNUSED(arg3);

    while (true) {

        status = vl53l7cx_check_data_ready(&Dev, &is_ready);

        if (status != 0) {
            LOG_ERR("Error consultando disponibilidad: %u", status);
            k_msleep(1);
            continue;
        }

        if (is_ready) {
            k_mutex_lock(&results_mutex, K_FOREVER);
            status = vl53l7cx_get_ranging_data(&Dev, &Results);
            k_mutex_unlock(&results_mutex);
            if (status != 0) {
                LOG_ERR("Error leyendo resultados: %u", status);
                continue;
            }

            frame_count++;
            tof_gesture_frame_t gesture_frame;
            tof_convert_frame(&gesture_frame);

            int queue_status = k_msgq_put(&tof_gesture_queue, &gesture_frame,
                                          K_NO_WAIT);
            if (queue_status != 0) {
                LOG_WRN("Trama ToF descartada; cola de gestos llena");
            }

            int64_t frame_time = k_uptime_get();
            uint32_t fps_tenths = 0;

            if (last_frame_time != 0) {
                uint32_t interval_ms = (uint32_t)(frame_time - last_frame_time);
                if (interval_ms > 0U) {
                    fps_tenths = 10000U / interval_ms;
                }
            }
            last_frame_time = frame_time;

            if ((frame_count % TOF_DISPLAY_INTERVAL) == 0U) {
                k_mutex_lock(&results_mutex, K_FOREVER);
                display_results = Results;
                display_fps_tenths = fps_tenths;
                display_frame_count = frame_count;
                k_mutex_unlock(&results_mutex);
                k_sem_give(&display_update_sem);
            }
        }

        k_msleep(1);
    }
}


int main(void)
{
    int ret;

    LOG_INF("Prueba VL53L7CX - nRF54L15");

    if (!device_is_ready(led_strip)) {
        LOG_ERR("El aro LED no esta listo");
        return -ENODEV;
    }

    k_mutex_init(&results_mutex);

    ret = led_update();
    if (ret < 0) {
        LOG_ERR("No se pudo inicializar el aro LED: %d", ret);
        return ret;
    }

    ret = tof_display_init();
    if (ret != 0) {
        LOG_ERR("No se pudo iniciar la pantalla ST7796S: %d", ret);
        return ret;
    }

    k_msleep(1500);

    if (!gpio_is_ready_dt(&pin_tof_lpn)) {
        LOG_ERR("GPIO LPn del VL53L7CX no esta listo");
        return -ENODEV;
    }

    if (!gpio_is_ready_dt(&pin_tof_iic_rst)) {
        LOG_ERR("GPIO RESET del VL53L7CX no esta listo");
        return -ENODEV;
    }

    gpio_pin_configure_dt(&pin_tof_lpn, GPIO_OUTPUT_INACTIVE);
    gpio_pin_configure_dt(&pin_tof_iic_rst, GPIO_OUTPUT_INACTIVE);

    // Secuencia de reinicio
    gpio_pin_set_dt(&pin_tof_lpn, 0);
    k_msleep(10);
    gpio_pin_set_dt(&pin_tof_iic_rst, 1);
    k_msleep(10);
    gpio_pin_set_dt(&pin_tof_iic_rst, 0);
    k_msleep(100);
    gpio_pin_set_dt(&pin_tof_lpn, 1);
    k_msleep(100);

    ret = tof_init();

    if (ret != 0) {
        LOG_ERR("No se pudo iniciar el sensor");
        return ret;
    }

    ret = gesture_init();
    if (ret != 0) {
        LOG_ERR("No se pudo iniciar el reconocedor");
        return ret;
    }

    k_thread_create(&tof_gesture_thread, tof_gesture_stack,
                    K_THREAD_STACK_SIZEOF(tof_gesture_stack),
                    tof_gesture_task, NULL, NULL, NULL,
                    K_PRIO_PREEMPT(4), 0, K_NO_WAIT);
    k_thread_create(&tof_display_thread, tof_display_stack,
                    K_THREAD_STACK_SIZEOF(tof_display_stack),
                    tof_display_task, NULL, NULL, NULL,
                    K_PRIO_PREEMPT(6), 0, K_NO_WAIT);
    k_thread_create(&tof_sensor_thread, tof_sensor_stack,
                    K_THREAD_STACK_SIZEOF(tof_sensor_stack),
                    tof_sensor_task, NULL, NULL, NULL,
                    K_PRIO_PREEMPT(5), 0, K_NO_WAIT);

    k_sleep(K_FOREVER);
    return 0;
}
