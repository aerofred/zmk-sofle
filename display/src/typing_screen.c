/*
 * Écran « frappe » de la moitié droite (périphérique) de l'Eyelash Sofle.
 *
 * Affiché en portrait (68 x 160), de haut en bas :
 *   - batterie de la moitié droite + icône de liaison avec la moitié gauche
 *   - encadré Verr. Maj : « ABC » en négatif quand actif, « abc » sinon
 *   - nom de la couche active, en grand
 *   - un carré par couche, celui de la couche active plein
 *
 * Verr. Maj arrive par CONFIG_ZMK_SPLIT_PERIPHERAL_HID_INDICATORS, la couche
 * par le behavior « sfl_stat » invoqué par la moitié gauche (status_relay.c).
 * Les noms de couches sont lus dans la keymap (display-name) à la compilation.
 *
 * Basé sur app/boards/shields/nice_view/widgets/peripheral_status.c
 * Copyright (c) 2023 The ZMK Contributors
 * SPDX-License-Identifier: MIT
 */

#include <stdio.h>

#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#include <zephyr/logging/log.h>
LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#include <dt-bindings/zmk/hid_usage.h>
#include <zmk/battery.h>
#include <zmk/display.h>
#include <zmk/event_manager.h>
#include <zmk/events/battery_state_changed.h>
#include <zmk/events/hid_indicators_changed.h>
#include <zmk/events/split_peripheral_status_changed.h>
#include <zmk/events/usb_conn_state_changed.h>
#include <zmk/hid_indicators_types.h>
#include <zmk/split/bluetooth/peripheral.h>
#include <zmk/usb.h>

#include "sofle_status.h"
#include "util.h"

/* Bits du rapport LED HID : bit 0 = Verr. Num, bit 1 = Verr. Maj, ... */
#define LED_BIT(usage) BIT((usage) - HID_USAGE_LED_NUM_LOCK)
#define CAPS_LOCK_MASK LED_BIT(HID_USAGE_LED_CAPS_LOCK)

/* Noms des couches, dans l'ordre de la keymap (= identifiants de couche). */
#if DT_HAS_COMPAT_STATUS_OKAY(zmk_keymap)
#define SOFLE_LAYER_NAME(node) DT_PROP_OR(node, display_name, DT_PROP_OR(node, label, "")),
static const char *const layer_names[] = {
    DT_FOREACH_CHILD(DT_INST(0, zmk_keymap), SOFLE_LAYER_NAME)};
#define LAYER_COUNT ARRAY_SIZE(layer_names)
#else
static const char *const layer_names[] = {""};
#define LAYER_COUNT 0
#endif

struct typing_screen_state {
    uint8_t battery;
    bool charging;
    bool connected;
    bool caps_lock;
    uint8_t layer;
};

struct typing_screen {
    lv_obj_t *obj;
    lv_obj_t *top;
    lv_obj_t *middle;
    lv_obj_t *bottom;
    lv_color_t cbuf_top[CANVAS_SIZE * CANVAS_SIZE];
    lv_color_t cbuf_middle[CANVAS_SIZE * CANVAS_SIZE];
    lv_color_t cbuf_bottom[CANVAS_SIZE * CANVAS_SIZE];
    struct typing_screen_state state;
};

static struct typing_screen screen_widget;

/* ---- Dessin ------------------------------------------------------------ */

static void draw_top(struct typing_screen *widget) {
    lv_obj_t *canvas = widget->top;
    const struct typing_screen_state *state = &widget->state;

    lv_draw_rect_dsc_t rect_bg_dsc;
    init_rect_dsc(&rect_bg_dsc, LVGL_BACKGROUND);
    lv_draw_rect_dsc_t rect_fg_dsc;
    init_rect_dsc(&rect_fg_dsc, LVGL_FOREGROUND);

    lv_draw_label_dsc_t status_dsc;
    init_label_dsc(&status_dsc, LVGL_FOREGROUND, &lv_font_montserrat_16, LV_TEXT_ALIGN_RIGHT);

    // Fond
    lv_canvas_draw_rect(canvas, 0, 0, CANVAS_SIZE, CANVAS_SIZE, &rect_bg_dsc);

    // Ligne du haut : batterie + liaison avec la moitié gauche
    draw_battery(canvas, state->battery, state->charging);
    lv_canvas_draw_text(canvas, 0, 0, CANVAS_SIZE, &status_dsc,
                        state->connected ? LV_SYMBOL_WIFI : LV_SYMBOL_CLOSE);

    // Encadré Verr. Maj
    const int box_y = 21;
    const int box_h = 43;
    lv_draw_label_dsc_t caps_dsc;
    lv_canvas_draw_rect(canvas, 0, box_y, CANVAS_SIZE, box_h, &rect_fg_dsc);
    if (state->caps_lock) {
        // Actif : encadré plein, texte en négatif
        init_label_dsc(&caps_dsc, LVGL_BACKGROUND, &lv_font_montserrat_22, LV_TEXT_ALIGN_CENTER);
    } else {
        // Inactif : simple contour
        lv_canvas_draw_rect(canvas, 1, box_y + 1, CANVAS_SIZE - 2, box_h - 2, &rect_bg_dsc);
        init_label_dsc(&caps_dsc, LVGL_FOREGROUND, &lv_font_montserrat_22, LV_TEXT_ALIGN_CENTER);
    }
    lv_canvas_draw_text(canvas, 0, box_y + 9, CANVAS_SIZE, &caps_dsc,
                        state->caps_lock ? "ABC" : "abc");

    rotate_canvas(canvas, widget->cbuf_top);
}

static const lv_font_t *const layer_fonts[] = {
    &lv_font_montserrat_28,
    &lv_font_montserrat_22,
    &lv_font_montserrat_18,
    &lv_font_montserrat_14,
};

static void draw_middle(struct typing_screen *widget) {
    lv_obj_t *canvas = widget->middle;
    const struct typing_screen_state *state = &widget->state;

    lv_draw_rect_dsc_t rect_bg_dsc;
    init_rect_dsc(&rect_bg_dsc, LVGL_BACKGROUND);
    lv_canvas_draw_rect(canvas, 0, 0, CANVAS_SIZE, CANVAS_SIZE, &rect_bg_dsc);

    char fallback[12];
    const char *name = NULL;
    if (state->layer < LAYER_COUNT) {
        name = layer_names[state->layer];
    }
    if (name == NULL || name[0] == '\0') {
        snprintf(fallback, sizeof(fallback), "Couche %d", state->layer);
        name = fallback;
    }

    // Plus grande police dans laquelle le nom tient sur une ligne ;
    // sinon la plus petite, sur plusieurs lignes.
    const lv_coord_t max_w = CANVAS_SIZE - 2;
    const lv_font_t *font = layer_fonts[ARRAY_SIZE(layer_fonts) - 1];
    for (size_t i = 0; i < ARRAY_SIZE(layer_fonts); i++) {
        lv_point_t size;
        lv_txt_get_size(&size, name, layer_fonts[i], 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (size.x <= max_w) {
            font = layer_fonts[i];
            break;
        }
    }

    lv_point_t size;
    lv_txt_get_size(&size, name, font, 0, 0, CANVAS_SIZE, LV_TEXT_FLAG_NONE);
    lv_coord_t y = (CANVAS_SIZE - size.y) / 2;

    lv_draw_label_dsc_t label_dsc;
    init_label_dsc(&label_dsc, LVGL_FOREGROUND, font, LV_TEXT_ALIGN_CENTER);
    lv_canvas_draw_text(canvas, 0, MAX(y, 0), CANVAS_SIZE, &label_dsc, name);

    rotate_canvas(canvas, widget->cbuf_middle);
}

static void draw_bottom(struct typing_screen *widget) {
    lv_obj_t *canvas = widget->bottom;
    const struct typing_screen_state *state = &widget->state;

    lv_draw_rect_dsc_t rect_bg_dsc;
    init_rect_dsc(&rect_bg_dsc, LVGL_BACKGROUND);
    lv_draw_rect_dsc_t rect_fg_dsc;
    init_rect_dsc(&rect_fg_dsc, LVGL_FOREGROUND);

    lv_canvas_draw_rect(canvas, 0, 0, CANVAS_SIZE, CANVAS_SIZE, &rect_bg_dsc);

    // Seules les 24 premières lignes de ce canvas sont visibles à l'écran.
    const int count = LAYER_COUNT;
    if (count > 0) {
        const int gap = 4;
        int side = (CANVAS_SIZE - (count - 1) * gap) / count;
        side = CLAMP(side, 4, 12);
        const int total = count * side + (count - 1) * gap;
        const int x0 = (CANVAS_SIZE - total) / 2;
        const int y0 = (24 - side) / 2;

        for (int i = 0; i < count; i++) {
            const int x = x0 + i * (side + gap);
            lv_canvas_draw_rect(canvas, x, y0, side, side, &rect_fg_dsc);
            if (i != state->layer) {
                lv_canvas_draw_rect(canvas, x + 1, y0 + 1, side - 2, side - 2, &rect_bg_dsc);
            }
        }
    }

    rotate_canvas(canvas, widget->cbuf_bottom);
}

/* ---- Batterie ---------------------------------------------------------- */

struct battery_state {
    uint8_t level;
    bool usb_present;
};

static void battery_update_cb(struct battery_state state) {
    screen_widget.state.battery = state.level;
    screen_widget.state.charging = state.usb_present;
    draw_top(&screen_widget);
}

static struct battery_state battery_get_state(const zmk_event_t *eh) {
    return (struct battery_state){
        .level = zmk_battery_state_of_charge(),
#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)
        .usb_present = zmk_usb_is_powered(),
#endif
    };
}

ZMK_DISPLAY_WIDGET_LISTENER(sofle_battery, struct battery_state, battery_update_cb,
                            battery_get_state)
ZMK_SUBSCRIPTION(sofle_battery, zmk_battery_state_changed);
#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)
ZMK_SUBSCRIPTION(sofle_battery, zmk_usb_conn_state_changed);
#endif

/* ---- Liaison avec la moitié gauche ------------------------------------- */

struct link_state {
    bool connected;
};

static void link_update_cb(struct link_state state) {
    screen_widget.state.connected = state.connected;
    draw_top(&screen_widget);
}

static struct link_state link_get_state(const zmk_event_t *eh) {
    return (struct link_state){.connected = zmk_split_bt_peripheral_is_connected()};
}

ZMK_DISPLAY_WIDGET_LISTENER(sofle_link, struct link_state, link_update_cb, link_get_state)
ZMK_SUBSCRIPTION(sofle_link, zmk_split_peripheral_status_changed);

/* ---- Verr. Maj (relayé par la moitié gauche) --------------------------- */

struct indicators_state {
    zmk_hid_indicators_t indicators;
};

static void indicators_update_cb(struct indicators_state state) {
    screen_widget.state.caps_lock = (state.indicators & CAPS_LOCK_MASK) != 0;
    draw_top(&screen_widget);
}

static struct indicators_state indicators_get_state(const zmk_event_t *eh) {
    // Pas d'API pour lire l'état côté périphérique : on garde la dernière valeur reçue.
    static zmk_hid_indicators_t last_indicators;
    const struct zmk_hid_indicators_changed *ev =
        (eh != NULL) ? as_zmk_hid_indicators_changed(eh) : NULL;
    if (ev != NULL) {
        last_indicators = ev->indicators;
    }
    return (struct indicators_state){.indicators = last_indicators};
}

ZMK_DISPLAY_WIDGET_LISTENER(sofle_indicators, struct indicators_state, indicators_update_cb,
                            indicators_get_state)
ZMK_SUBSCRIPTION(sofle_indicators, zmk_hid_indicators_changed);

/* ---- Couche active (relayée par la moitié gauche) ---------------------- */

static atomic_t received_layer = ATOMIC_INIT(0);

static void layer_redraw_cb(struct k_work *work) {
    uint8_t layer = (uint8_t)atomic_get(&received_layer);
    if (layer == screen_widget.state.layer) {
        return;
    }
    screen_widget.state.layer = layer;
    draw_middle(&screen_widget);
    draw_bottom(&screen_widget);
}

static K_WORK_DEFINE(layer_redraw_work, layer_redraw_cb);

void sofle_typing_screen_handle_status(uint32_t msg, uint32_t value) {
    switch (msg) {
    case SOFLE_STATUS_MSG_LAYER:
        atomic_set(&received_layer, (atomic_val_t)MIN(value, UINT8_MAX));
        if (zmk_display_is_initialized()) {
            k_work_submit_to_queue(zmk_display_work_q(), &layer_redraw_work);
        }
        break;
    default:
        LOG_WRN("sfl_stat : message inconnu %u", (unsigned int)msg);
        break;
    }
}

/* ---- Écran ------------------------------------------------------------- */

static lv_obj_t *create_canvas(lv_obj_t *parent, lv_color_t *cbuf, lv_align_t align,
                               lv_coord_t x) {
    lv_obj_t *canvas = lv_canvas_create(parent);
    lv_obj_align(canvas, align, x, 0);
    lv_canvas_set_buffer(canvas, cbuf, CANVAS_SIZE, CANVAS_SIZE, LV_IMG_CF_TRUE_COLOR);
    return canvas;
}

lv_obj_t *zmk_display_status_screen(void) {
    lv_obj_t *screen = lv_obj_create(NULL);

    screen_widget.obj = lv_obj_create(screen);
    lv_obj_set_size(screen_widget.obj, 160, 68);
    lv_obj_align(screen_widget.obj, LV_ALIGN_TOP_LEFT, 0, 0);

    // Même découpage que l'écran nice!view d'origine : 68 + 68 + 24 px.
    screen_widget.top = create_canvas(screen_widget.obj, screen_widget.cbuf_top,
                                      LV_ALIGN_TOP_RIGHT, 0);
    screen_widget.middle = create_canvas(screen_widget.obj, screen_widget.cbuf_middle,
                                         LV_ALIGN_TOP_LEFT, 24);
    screen_widget.bottom = create_canvas(screen_widget.obj, screen_widget.cbuf_bottom,
                                         LV_ALIGN_TOP_LEFT, -44);

    sofle_battery_init();
    sofle_link_init();
    sofle_indicators_init();

    screen_widget.state.layer = (uint8_t)atomic_get(&received_layer);
    draw_middle(&screen_widget);
    draw_bottom(&screen_widget);

    return screen;
}
