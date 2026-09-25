/* SPDX-License-Identifier: MIT */
#define DT_DRV_COMPAT roba_input_processor_pointer_accel

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <zephyr/dt-bindings/input/input-event-codes.h>
#include <drivers/input_processor.h>

struct roba_accel_config {
    uint16_t base_gain_permille;
    uint16_t max_gain_permille;
    uint32_t half_speed_cps;
    uint32_t idle_reset_ms;
};

struct roba_accel_data {
    int32_t raw_x;
    int32_t raw_y;
    uint32_t last_sync_ms;
    uint16_t gain_permille;
    bool seen_sync;
    bool have_x;
    bool idle_frame;
};

static uint32_t magnitude_approx(int32_t x, int32_t y) {
    uint32_t ax = x < 0 ? -x : x;
    uint32_t ay = y < 0 ? -y : y;
    uint32_t high = MAX(ax, ay);
    uint32_t low = MIN(ax, ay);
    return high + low / 2;
}

static uint16_t gain_for_speed(const struct roba_accel_config *cfg, uint32_t speed_cps) {
    uint32_t extra = (uint64_t)(cfg->max_gain_permille - cfg->base_gain_permille) * speed_cps /
                     (speed_cps + cfg->half_speed_cps);
    return cfg->base_gain_permille + extra;
}

static int roba_accel_handle_event(const struct device *dev, struct input_event *event,
                                   uint32_t param1, uint32_t param2,
                                   struct zmk_input_processor_state *state) {
    ARG_UNUSED(param1);
    ARG_UNUSED(param2);

    if (event->type != INPUT_EV_REL ||
        (event->code != INPUT_REL_X && event->code != INPUT_REL_Y)) {
        return ZMK_INPUT_PROC_CONTINUE;
    }

    const struct roba_accel_config *cfg = dev->config;
    struct roba_accel_data *data = dev->data;
    uint32_t now = k_uptime_get_32();
    bool is_x = event->code == INPUT_REL_X;

    /* X and Y arrive separately. Keep one gain for both axes in a report. */
    if (is_x || !data->have_x) {
        data->idle_frame = !data->seen_sync ||
                           now - data->last_sync_ms > cfg->idle_reset_ms;
        if (data->idle_frame) {
            data->gain_permille = cfg->base_gain_permille;
        }
    }
    if (data->idle_frame && state && state->remainder) {
        *state->remainder = 0;
    }

    if (is_x) {
        data->raw_x = event->value;
        data->raw_y = 0;
        data->have_x = true;
    } else {
        data->raw_y = event->value;
    }

    int32_t scaled = event->value * data->gain_permille;
    if (state && state->remainder) {
        scaled += *state->remainder;
    }
    event->value = scaled / 1000;
    if (state && state->remainder) {
        *state->remainder = scaled - event->value * 1000;
    }

    if (event->sync) {
        uint32_t elapsed_ms = now - data->last_sync_ms;
        if (!data->seen_sync || elapsed_ms > cfg->idle_reset_ms) {
            data->gain_permille = cfg->base_gain_permille;
        } else if (elapsed_ms > 0) {
            /* One-report delay avoids applying different gains to X and Y. */
            uint32_t distance = magnitude_approx(data->raw_x, data->raw_y);
            uint32_t speed_cps = distance * 1000 / elapsed_ms;
            data->gain_permille = gain_for_speed(cfg, speed_cps);
        }
        data->last_sync_ms = now;
        data->seen_sync = true;
        data->have_x = false;
        data->idle_frame = false;
        data->raw_x = 0;
        data->raw_y = 0;
    }

    return ZMK_INPUT_PROC_CONTINUE;
}

static const struct zmk_input_processor_driver_api roba_accel_api = {
    .handle_event = roba_accel_handle_event,
};

#define ROBA_ACCEL_INST(n)                                                                          \
    BUILD_ASSERT(DT_INST_PROP(n, base_gain_permille) > 0 &&                                        \
                 DT_INST_PROP(n, base_gain_permille) <= 4000, "Invalid base gain");                \
    BUILD_ASSERT(DT_INST_PROP(n, max_gain_permille) >= DT_INST_PROP(n, base_gain_permille) &&       \
                 DT_INST_PROP(n, max_gain_permille) <= 4000, "Invalid maximum gain");             \
    BUILD_ASSERT(DT_INST_PROP(n, half_speed_cps) > 0, "Invalid half speed");                       \
    BUILD_ASSERT(DT_INST_PROP(n, idle_reset_ms) > 0, "Invalid idle reset");                        \
    static struct roba_accel_data roba_accel_data_##n;                                             \
    static const struct roba_accel_config roba_accel_config_##n = {                                 \
        .base_gain_permille = DT_INST_PROP(n, base_gain_permille),                                 \
        .max_gain_permille = DT_INST_PROP(n, max_gain_permille),                                   \
        .half_speed_cps = DT_INST_PROP(n, half_speed_cps),                                         \
        .idle_reset_ms = DT_INST_PROP(n, idle_reset_ms),                                           \
    };                                                                                             \
    DEVICE_DT_INST_DEFINE(n, NULL, NULL, &roba_accel_data_##n, &roba_accel_config_##n,             \
                          POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &roba_accel_api);

DT_INST_FOREACH_STATUS_OKAY(ROBA_ACCEL_INST)
