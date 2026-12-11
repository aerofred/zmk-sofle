/*
 * Écran « frappe » de la moitié droite (périphérique) de l'Eyelash Sofle.
 *
 * Haut de l'écran (canvas 68x68, en portrait) :
 *   - batterie de la moitié droite + icône de liaison avec la moitié gauche
 *   - encadré Verr. Maj : « ABC » en négatif quand actif, « abc » sinon
 * Reste de l'écran : image d'origine (ballon / montagne), en attendant
 * l'affichage de la couche active.
 *
 * L'état Verr. Maj vient du PC via la moitié gauche
 * (CONFIG_ZMK_SPLIT_PERIPHERAL_HID_INDICATORS).
 *
 * Basé sur app/boards/shields/nice_view/widgets/peripheral_status.c
 * Copyright (c) 2023 The ZMK Contributors
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/kernel.h>
#include <zephyr/random/random.h>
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

#include "util.h"

LV_IMG_DECLARE(balloon);
LV_IMG_DECLARE(mountain);

/* Bits du rapport LED HID : bit 0 = Verr. Num, bit 1 = Verr. Maj, ... */
#define LED_BIT(usage) BIT((usage) - HID_USAGE_LED_NUM_LOCK)
#define CAPS_LOCK_MASK LED_BIT(HID_USAGE_LED_CAPS_LOCK)

struct typing_screen_state {
    uint8_t battery;
    bool charging;
    bool connected;
    bool caps_lock;
};

struct typing_screen {
    lv_obj_t *obj;
    lv_obj_t *canvas;
    lv_color_t cbuf[CANVAS_SIZE * CANVAS_SIZE];
    struct typing_screen_state state;
};

static struct typing_screen screen_widget;

static void draw_top(struct typing_screen *widget) {
    lv_obj_t *canvas = widget->canvas;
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
    if (state->caps_lock) {
        // Actif : encadré plein, texte en négatif
        lv_canvas_draw_rect(canvas, 0, box_y, CANVAS_SIZE, box_h, &rect_fg_dsc);
        init_label_dsc(&caps_dsc, LVGL_BACKGROUND, &lv_font_montserrat_22, LV_TEXT_ALIGN_CENTER);
    } else {
        // Inactif : simple contour
        lv_canvas_draw_rect(canvas, 0, box_y, CANVAS_SIZE, box_h, &rect_fg_dsc);
        lv_canvas_draw_rect(canvas, 1, box_y + 1, CANVAS_SIZE - 2, box_h - 2, &rect_bg_dsc);
        init_label_dsc(&caps_dsc, LVGL_FOREGROUND, &lv_font_montserrat_22, LV_TEXT_ALIGN_CENTER);
    }
    lv_canvas_draw_text(canvas, 0, box_y + 9, CANVAS_SIZE, &caps_dsc,
                        state->caps_lock ? "ABC" : "abc");

    rotate_canvas(canvas, widget->cbuf);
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

/* ---- Écran ------------------------------------------------------------- */

lv_obj_t *zmk_display_status_screen(void) {
    lv_obj_t *screen = lv_obj_create(NULL);

    screen_widget.obj = lv_obj_create(screen);
    lv_obj_set_size(screen_widget.obj, 160, 68);
    lv_obj_align(screen_widget.obj, LV_ALIGN_TOP_LEFT, 0, 0);

    // Image décorative sur le reste de l'écran (140 px de large)
    lv_obj_t *art = lv_img_create(screen_widget.obj);
    lv_img_set_src(art, (sys_rand32_get() & 1) ? &balloon : &mountain);
    lv_obj_align(art, LV_ALIGN_TOP_LEFT, 0, 0);

    // Canvas du haut (batterie, liaison, Verr. Maj), créé après l'image
    // pour être dessiné par-dessus la partie qui chevauche.
    screen_widget.canvas = lv_canvas_create(screen_widget.obj);
    lv_obj_align(screen_widget.canvas, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_canvas_set_buffer(screen_widget.canvas, screen_widget.cbuf, CANVAS_SIZE, CANVAS_SIZE,
                         LV_IMG_CF_TRUE_COLOR);

    sofle_battery_init();
    sofle_link_init();
    sofle_indicators_init();

    return screen;
}
