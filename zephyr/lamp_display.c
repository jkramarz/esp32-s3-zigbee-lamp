/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "lamp_display.h"

#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/kernel.h>

#define PANEL DT_NODELABEL(lamp_lcd)
#define WIDTH DT_PROP(PANEL, width)
#define HEIGHT DT_PROP(PANEL, height)
#define ROWS 8
#define PMIC_ADDRESS 0x6e
#define PMIC_LCD_GPIO 0x04
#define SCAN_BLINK_MS 500
#define JOIN_BLINK_MS 150
#define SUCCESS_FLASH_MS 300

static const struct device *const panel = DEVICE_DT_GET(PANEL);
static const struct device *const pmic_bus = DEVICE_DT_GET(DT_NODELABEL(i2c0));
static const struct gpio_dt_spec backlight =
    GPIO_DT_SPEC_GET(DT_CHILD(DT_NODELABEL(lamp_backlight), lcd_light), gpios);
static uint8_t pixels[WIDTH * ROWS * 2] __aligned(4);
static atomic_t request_on;
static atomic_t applied = ATOMIC_INIT(-1);
static atomic_t write_error, writes;
static atomic_t display_phase;
static atomic_t blink_on;
static bool initialized;

/* Internal phase: the panel follows the last lamp_display_set() value. */
#define LAMP_DISPLAY_FOLLOW (LAMP_DISPLAY_SUCCESS + 1)

static int start_panel(void)
{
    if (!device_is_ready(pmic_bus) || !gpio_is_ready_dt(&backlight)) {
        return -ENODEV;
    }
    int ret = gpio_pin_configure_dt(&backlight, GPIO_OUTPUT_INACTIVE);
    /* Configure the M5PM1 LCD power output while preserving other outputs. */
    if (!ret) {
        ret = i2c_reg_update_byte(pmic_bus, PMIC_ADDRESS, 0x16, 0x30, 0);
    }
    if (!ret) {
        ret = i2c_reg_update_byte(pmic_bus, PMIC_ADDRESS, 0x10, PMIC_LCD_GPIO, PMIC_LCD_GPIO);
    }
    if (!ret) {
        ret = i2c_reg_update_byte(pmic_bus, PMIC_ADDRESS, 0x13, PMIC_LCD_GPIO, 0);
    }
    if (!ret) {
        ret = i2c_reg_update_byte(pmic_bus, PMIC_ADDRESS, 0x11, PMIC_LCD_GPIO, PMIC_LCD_GPIO);
    }
    if (!ret) {
        k_msleep(50);
        ret = device_init(panel);
    }
    return ret;
}

static int paint(bool on)
{
    /* RGB565 high byte first. */
    for (size_t i = 0; i < sizeof pixels; i += 2) {
        pixels[i] = on ? 0xff : 0;
        pixels[i + 1] = on ? 0x4e : 0;
    }
    if (!on) {
        int ret = gpio_pin_set_dt(&backlight, 0);
        if (ret) {
            return ret;
        }
    }
    for (unsigned y = 0; y < HEIGHT; y += ROWS) {
        unsigned rows = MIN(ROWS, HEIGHT - y);
        struct display_buffer_descriptor desc = {
            .buf_size = WIDTH * rows * 2, .width = WIDTH, .height = rows, .pitch = WIDTH,
        };
        int ret = display_write(panel, 0, y, &desc, pixels);
        if (ret) {
            return ret;
        }
    }
    int ret = display_blanking_off(panel);
    return ret ? ret : gpio_pin_set_dt(&backlight, on);
}

static bool display_target(void)
{
    switch (atomic_get(&display_phase)) {
    case LAMP_DISPLAY_SOLID:
    case LAMP_DISPLAY_SUCCESS:
        return true;
    case LAMP_DISPLAY_SCAN:
    case LAMP_DISPLAY_JOIN:
        return atomic_get(&blink_on);
    case LAMP_DISPLAY_FOLLOW:
        return atomic_get(&request_on);
    default:
        return false;
    }
}

static void display_work(struct k_work *work)
{
    ARG_UNUSED(work);
    bool on = display_target();
    int ret = 0;
    if (!initialized) {
        ret = start_panel();
        initialized = ret == 0;
    }
    if (!ret && atomic_get(&applied) != on) {
        ret = paint(on);
        if (!ret) {
            atomic_set(&applied, on);
            atomic_inc(&writes);
        }
    }
    atomic_set(&write_error, ret);
}

static K_WORK_DEFINE(draw, display_work);

static void blink_work(struct k_work *work)
{
    struct k_work_delayable *dwork = k_work_delayable_from_work(work);
    int phase = atomic_get(&display_phase);

    if (phase == LAMP_DISPLAY_SUCCESS) {
        atomic_set(&display_phase, LAMP_DISPLAY_FOLLOW);
    } else if (phase == LAMP_DISPLAY_SCAN || phase == LAMP_DISPLAY_JOIN) {
        atomic_set(&blink_on, !atomic_get(&blink_on));
        (void)k_work_reschedule(dwork,
                                K_MSEC(phase == LAMP_DISPLAY_JOIN ? JOIN_BLINK_MS
                                                                  : SCAN_BLINK_MS));
    }
    (void)k_work_submit(&draw);
}

static K_WORK_DELAYABLE_DEFINE(blink, blink_work);

void lamp_display_pattern(enum lamp_display_phase phase)
{
    /* A repeat of the active phase must not restart or re-arm the blink. */
    if (atomic_set(&display_phase, phase) == phase) {
        return;
    }
    switch (phase) {
    case LAMP_DISPLAY_SCAN:
    case LAMP_DISPLAY_JOIN:
        atomic_set(&blink_on, true);
        (void)k_work_reschedule(&blink,
                                K_MSEC(phase == LAMP_DISPLAY_JOIN ? JOIN_BLINK_MS
                                                                  : SCAN_BLINK_MS));
        break;
    case LAMP_DISPLAY_SUCCESS:
        (void)k_work_reschedule(&blink, K_MSEC(SUCCESS_FLASH_MS));
        break;
    default:
        (void)k_work_cancel_delayable(&blink);
        break;
    }
    (void)k_work_submit(&draw);
}

void lamp_display_set(bool on)
{
    int phase = atomic_get(&display_phase);

    atomic_set(&request_on, on);
    /* An explicit lamp state supersedes the steady OFF/SOLID patterns. */
    if (phase == LAMP_DISPLAY_OFF || phase == LAMP_DISPLAY_SOLID) {
        atomic_set(&display_phase, LAMP_DISPLAY_FOLLOW);
    }
    (void)k_work_submit(&draw);
}

int lamp_display_applied(void)
{
    return (int)atomic_get(&applied);
}

int lamp_display_error(void)
{
    return (int)atomic_get(&write_error);
}

unsigned lamp_display_writes(void)
{
    return (unsigned)atomic_get(&writes);
}
