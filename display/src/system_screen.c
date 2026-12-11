/*
 * Écran « système » de la moitié gauche (central) de l'Eyelash Sofle.
 *
 * Affiché en portrait (68 x 160), de haut en bas :
 *   - sortie active (USB ou profil Bluetooth) + état de la connexion
 *   - batterie des deux moitiés côte à côte (icône d'origine + pourcentage)
 *   - profils Bluetooth 1 à 5 (même dessin que l'écran d'origine),
 *     centrés dans le bas de l'écran
 *
 * Basé sur app/boards/shields/nice_view/widgets/status.c
 * Copyright (c) 2023 The ZMK Contributors
 * SPDX-License-Identifier: MIT
 */

#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#include <zmk/battery.h>
#include <zmk/ble.h>
#include <zmk/display.h>
#include <zmk/endpoints.h>
#include <zmk/event_manager.h>
#include <zmk/events/battery_state_changed.h>
#include <zmk/events/ble_active_profile_changed.h>
#include <zmk/events/endpoint_changed.h>
#include <zmk/events/usb_conn_state_changed.h>
#include <zmk/usb.h>

#if IS_ENABLED(CONFIG_ZMK_SPLIT_BLE_CENTRAL_BATTERY_LEVEL_FETCHING)
#include <zmk/split/central.h>
#endif

#include "util.h"

#define PROFILE_COUNT 5

struct system_screen_state {
    // Batteries (0 = inconnu pour la moitié droite)
    uint8_t battery_left;
    bool charging_left;
    uint8_t battery_right;

    // Sortie
    struct zmk_endpoint_instance selected_endpoint;
    int active_profile_index;
    bool active_profile_connected;
    bool active_profile_bonded;
    bool profiles_connected[PROFILE_COUNT];
    bool profiles_bonded[PROFILE_COUNT];
};

struct system_screen {
    lv_obj_t *obj;
    lv_obj_t *top;
    lv_obj_t *middle;
    lv_color_t cbuf_top[CANVAS_SIZE * CANVAS_SIZE];
    lv_color_t cbuf_middle[CANVAS_SIZE * CANVAS_SIZE];
    struct system_screen_state state;
};

static struct system_screen screen_widget;

/* ---- Dessin ------------------------------------------------------------ */

/*
 * Batteries : l'icône du nice!view d'origine pour chaque moitié, côte à côte
 * (gauche = moitié gauche, droite = moitié droite), avec le pourcentage dessous.
 */
#define BATTERY_COLUMN_WIDTH (CANVAS_SIZE / 2)
#define BATTERY_ICON_WIDTH 33
#define BATTERY_ICON_Y 24
#define BATTERY_TEXT_Y 42

/* Plus grande police où « 100% » tient dans une colonne. */
static const lv_font_t *battery_font(void) {
    static const lv_font_t *font;
    if (font == NULL) {
        static const lv_font_t *const candidates[] = {
            &lv_font_montserrat_16,
            &lv_font_montserrat_14,
        };
        font = &lv_font_montserrat_12;
        for (size_t i = 0; i < ARRAY_SIZE(candidates); i++) {
            lv_point_t size;
            lv_txt_get_size(&size, "100%", candidates[i], 0, 0, LV_COORD_MAX,
                            LV_TEXT_FLAG_NONE);
            if (size.x <= BATTERY_COLUMN_WIDTH) {
                font = candidates[i];
                break;
            }
        }
    }
    return font;
}

static void draw_battery_column(lv_obj_t *canvas, int column, uint8_t level, bool charging) {
    const lv_coord_t col_x = column * BATTERY_COLUMN_WIDTH;
    const lv_coord_t icon_x = col_x + (BATTERY_COLUMN_WIDTH - BATTERY_ICON_WIDTH + 1) / 2;
    draw_battery_at(canvas, icon_x, BATTERY_ICON_Y, level, charging);

    lv_draw_label_dsc_t label_dsc;
    init_label_dsc(&label_dsc, LVGL_FOREGROUND, battery_font(), LV_TEXT_ALIGN_CENTER);
    char percent[6];
    if (level > 0) {
        snprintf(percent, sizeof(percent), "%u%%", level);
    } else {
        strcpy(percent, "--");
    }
    lv_canvas_draw_text(canvas, col_x, BATTERY_TEXT_Y, BATTERY_COLUMN_WIDTH, &label_dsc, percent);
}

static void draw_top(struct system_screen *widget) {
    lv_obj_t *canvas = widget->top;
    const struct system_screen_state *state = &widget->state;

    lv_draw_rect_dsc_t rect_bg_dsc;
    init_rect_dsc(&rect_bg_dsc, LVGL_BACKGROUND);
    lv_draw_rect_dsc_t rect_fg_dsc;
    init_rect_dsc(&rect_fg_dsc, LVGL_FOREGROUND);
    lv_draw_label_dsc_t left_dsc;
    init_label_dsc(&left_dsc, LVGL_FOREGROUND, &lv_font_montserrat_16, LV_TEXT_ALIGN_LEFT);
    lv_draw_label_dsc_t right_dsc;
    init_label_dsc(&right_dsc, LVGL_FOREGROUND, &lv_font_montserrat_16, LV_TEXT_ALIGN_RIGHT);

    lv_canvas_draw_rect(canvas, 0, 0, CANVAS_SIZE, CANVAS_SIZE, &rect_bg_dsc);

    // Ligne du haut : sortie active (texte) + état (symbole)
    char output_text[16] = {};
    const char *output_symbol = "";
    switch (state->selected_endpoint.transport) {
    case ZMK_TRANSPORT_USB:
        strcpy(output_text, "USB");
        output_symbol = LV_SYMBOL_USB;
        break;
    case ZMK_TRANSPORT_BLE:
        snprintf(output_text, sizeof(output_text), "BT %d", state->active_profile_index + 1);
        if (state->active_profile_bonded) {
            output_symbol =
                state->active_profile_connected ? LV_SYMBOL_WIFI : LV_SYMBOL_CLOSE;
        } else {
            output_symbol = LV_SYMBOL_SETTINGS;
        }
        break;
    }
    lv_canvas_draw_text(canvas, 1, 0, CANVAS_SIZE - 2, &left_dsc, output_text);
    lv_canvas_draw_text(canvas, 0, 0, CANVAS_SIZE, &right_dsc, output_symbol);

    // Séparateur
    lv_canvas_draw_rect(canvas, 0, 17, CANVAS_SIZE, 1, &rect_fg_dsc);

    // Batteries des deux moitiés
    draw_battery_column(canvas, 0, state->battery_left, state->charging_left);
    draw_battery_column(canvas, 1, state->battery_right, false);

    rotate_canvas(canvas, widget->cbuf_top);
}

static void draw_middle(struct system_screen *widget) {
    lv_obj_t *canvas = widget->middle;
    const struct system_screen_state *state = &widget->state;

    lv_draw_rect_dsc_t rect_bg_dsc;
    init_rect_dsc(&rect_bg_dsc, LVGL_BACKGROUND);
    lv_draw_arc_dsc_t arc_dsc;
    lv_draw_arc_dsc_init(&arc_dsc);
    arc_dsc.color = LVGL_FOREGROUND;
    arc_dsc.width = 2;
    lv_draw_arc_dsc_t arc_dsc_filled;
    lv_draw_arc_dsc_init(&arc_dsc_filled);
    arc_dsc_filled.color = LVGL_FOREGROUND;
    arc_dsc_filled.width = 9;
    lv_draw_label_dsc_t label_dsc;
    init_label_dsc(&label_dsc, LVGL_FOREGROUND, &lv_font_montserrat_18, LV_TEXT_ALIGN_CENTER);
    lv_draw_label_dsc_t label_dsc_inv;
    init_label_dsc(&label_dsc_inv, LVGL_BACKGROUND, &lv_font_montserrat_18,
                   LV_TEXT_ALIGN_CENTER);

    lv_canvas_draw_rect(canvas, 0, 0, CANVAS_SIZE, CANVAS_SIZE, &rect_bg_dsc);

    // Profils : cercle plein = connecté, pointillé = appairé, rond central = actif
    static const int offsets[PROFILE_COUNT][2] = {
        {13, 13}, {55, 13}, {34, 34}, {13, 55}, {55, 55},
    };
    for (int i = 0; i < PROFILE_COUNT; i++) {
        const bool selected = (i == state->active_profile_index);
        const int cx = offsets[i][0];
        const int cy = offsets[i][1];

        if (state->profiles_connected[i]) {
            lv_canvas_draw_arc(canvas, cx, cy, 13, 0, 360, &arc_dsc);
        } else if (state->profiles_bonded[i]) {
            const int segments = 8;
            const int gap = 20;
            for (int j = 0; j < segments; ++j) {
                lv_canvas_draw_arc(canvas, cx, cy, 13, 360 / segments * j + gap / 2,
                                   360 / segments * (j + 1) - gap / 2, &arc_dsc);
            }
        }

        if (selected) {
            lv_canvas_draw_arc(canvas, cx, cy, 9, 0, 359, &arc_dsc_filled);
        }

        char label[2];
        snprintf(label, sizeof(label), "%d", i + 1);
        lv_canvas_draw_text(canvas, cx - 8, cy - 10, 16, selected ? &label_dsc_inv : &label_dsc,
                            label);
    }

    rotate_canvas(canvas, widget->cbuf_middle);
}

/* ---- Batterie de la moitié gauche --------------------------------------- */

struct battery_state {
    uint8_t level;
    bool usb_present;
};

static void battery_update_cb(struct battery_state state) {
    screen_widget.state.battery_left = state.level;
    screen_widget.state.charging_left = state.usb_present;
    draw_top(&screen_widget);
}

static struct battery_state battery_get_state(const zmk_event_t *eh) {
    const struct zmk_battery_state_changed *ev =
        (eh != NULL) ? as_zmk_battery_state_changed(eh) : NULL;
    return (struct battery_state){
        .level = (ev != NULL) ? ev->state_of_charge : zmk_battery_state_of_charge(),
#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)
        .usb_present = zmk_usb_is_powered(),
#endif
    };
}

ZMK_DISPLAY_WIDGET_LISTENER(sofle_sys_battery, struct battery_state, battery_update_cb,
                            battery_get_state)
ZMK_SUBSCRIPTION(sofle_sys_battery, zmk_battery_state_changed);
#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)
ZMK_SUBSCRIPTION(sofle_sys_battery, zmk_usb_conn_state_changed);
#endif

/* ---- Batterie de la moitié droite --------------------------------------- */

#if IS_ENABLED(CONFIG_ZMK_SPLIT_BLE_CENTRAL_BATTERY_LEVEL_FETCHING)

struct peripheral_battery_state {
    uint8_t level;
};

static void peripheral_battery_update_cb(struct peripheral_battery_state state) {
    screen_widget.state.battery_right = state.level;
    draw_top(&screen_widget);
}

static struct peripheral_battery_state peripheral_battery_get_state(const zmk_event_t *eh) {
    const struct zmk_peripheral_battery_state_changed *ev =
        (eh != NULL) ? as_zmk_peripheral_battery_state_changed(eh) : NULL;
    uint8_t level = 0;
    if (ev != NULL) {
        level = ev->state_of_charge;
    } else if (zmk_split_central_get_peripheral_battery_level(0, &level) != 0) {
        level = 0;
    }
    return (struct peripheral_battery_state){.level = level};
}

ZMK_DISPLAY_WIDGET_LISTENER(sofle_sys_peripheral_battery, struct peripheral_battery_state,
                            peripheral_battery_update_cb, peripheral_battery_get_state)
ZMK_SUBSCRIPTION(sofle_sys_peripheral_battery, zmk_peripheral_battery_state_changed);

#endif

/* ---- Sortie et profils Bluetooth ---------------------------------------- */

struct output_state {
    struct zmk_endpoint_instance selected_endpoint;
    int active_profile_index;
    bool active_profile_connected;
    bool active_profile_bonded;
    bool profiles_connected[PROFILE_COUNT];
    bool profiles_bonded[PROFILE_COUNT];
};

static void output_update_cb(struct output_state state) {
    struct system_screen_state *s = &screen_widget.state;
    s->selected_endpoint = state.selected_endpoint;
    s->active_profile_index = state.active_profile_index;
    s->active_profile_connected = state.active_profile_connected;
    s->active_profile_bonded = state.active_profile_bonded;
    memcpy(s->profiles_connected, state.profiles_connected, sizeof(s->profiles_connected));
    memcpy(s->profiles_bonded, state.profiles_bonded, sizeof(s->profiles_bonded));
    draw_top(&screen_widget);
    draw_middle(&screen_widget);
}

static struct output_state output_get_state(const zmk_event_t *eh) {
    struct output_state state = {
        .selected_endpoint = zmk_endpoints_selected(),
#if IS_ENABLED(CONFIG_ZMK_BLE)
        .active_profile_index = zmk_ble_active_profile_index(),
        .active_profile_connected = zmk_ble_active_profile_is_connected(),
        .active_profile_bonded = !zmk_ble_active_profile_is_open(),
#endif
    };
#if IS_ENABLED(CONFIG_ZMK_BLE)
    for (int i = 0; i < MIN(PROFILE_COUNT, ZMK_BLE_PROFILE_COUNT); ++i) {
        state.profiles_connected[i] = zmk_ble_profile_is_connected(i);
        state.profiles_bonded[i] = !zmk_ble_profile_is_open(i);
    }
#endif
    return state;
}

ZMK_DISPLAY_WIDGET_LISTENER(sofle_sys_output, struct output_state, output_update_cb,
                            output_get_state)
ZMK_SUBSCRIPTION(sofle_sys_output, zmk_endpoint_changed);
#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)
ZMK_SUBSCRIPTION(sofle_sys_output, zmk_usb_conn_state_changed);
#endif
#if IS_ENABLED(CONFIG_ZMK_BLE)
ZMK_SUBSCRIPTION(sofle_sys_output, zmk_ble_active_profile_changed);
#endif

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

    // Fond uni : les profils ne couvrent pas tout le bas de l'écran.
    lv_obj_set_style_bg_color(screen_widget.obj, LVGL_BACKGROUND, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen_widget.obj, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(screen_widget.obj, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(screen_widget.obj, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(screen_widget.obj, 0, LV_PART_MAIN);

    // Haut (68 px) : sortie + batteries.
    screen_widget.top = create_canvas(screen_widget.obj, screen_widget.cbuf_top,
                                      LV_ALIGN_TOP_RIGHT, 0);
    // Profils (68 px), centrés dans les 92 px restants : 12 px de marge de chaque côté.
    screen_widget.middle = create_canvas(screen_widget.obj, screen_widget.cbuf_middle,
                                         LV_ALIGN_TOP_LEFT, 12);

    sofle_sys_battery_init();
#if IS_ENABLED(CONFIG_ZMK_SPLIT_BLE_CENTRAL_BATTERY_LEVEL_FETCHING)
    sofle_sys_peripheral_battery_init();
#endif
    sofle_sys_output_init();

    return screen;
}
