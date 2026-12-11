/*
 * Écran « frappe » de la moitié droite (périphérique) de l'Eyelash Sofle.
 *
 * Affiché en portrait (68 x 160), de haut en bas :
 *   - batterie de la moitié droite + icône de liaison avec la moitié gauche
 *   - Verr. Maj : flèche de Maj + cadenas, en contour et ouvert quand
 *     inactif, pleins et fermé quand actif
 *   - les couches en pile de feuilles en perspective : celles du dessus
 *     s'écartent pour découvrir la couche active et son nom (animé)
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
#include <string.h>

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
#define SHEET_SLOTS MAX(LAYER_COUNT, 1)

/* Hauteur de la scène des couches : canvas du milieu + partie visible du bas. */
#define SCENE_HEIGHT (CANVAS_SIZE + 24)

/* Animation du changement de couche */
#define ANIM_RANGE 1024
#define ANIM_TIME_MS 350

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
    lv_obj_t *scene; /* caché : on y dessine les couches avant de les recopier */
    lv_color_t cbuf_top[CANVAS_SIZE * CANVAS_SIZE];
    lv_color_t cbuf_middle[CANVAS_SIZE * CANVAS_SIZE];
    lv_color_t cbuf_bottom[CANVAS_SIZE * CANVAS_SIZE];
    lv_color_t cbuf_scene[CANVAS_SIZE * SCENE_HEIGHT];
    struct typing_screen_state state;

    // Pile de feuilles : position de départ et d'arrivée de chaque feuille
    int16_t y_from[SHEET_SLOTS];
    int16_t y_to[SHEET_SLOTS];
    int32_t progress; /* 0 .. ANIM_RANGE */
    bool animating;
    uint8_t prev_layer;
};

static struct typing_screen screen_widget;

/* ---- Dessin : Verr. Maj = flèche de Maj + cadenas ---------------------- */

/*
 * Inactif : flèche en contour et cadenas ouvert (anse levée, corps en contour).
 * Actif : flèche pleine et cadenas fermé (corps plein, serrure en négatif).
 */
static void draw_caps_lock(lv_obj_t *canvas, bool locked) {
    lv_draw_rect_dsc_t rect_bg_dsc;
    init_rect_dsc(&rect_bg_dsc, LVGL_BACKGROUND);
    lv_draw_rect_dsc_t rect_fg_dsc;
    init_rect_dsc(&rect_fg_dsc, LVGL_FOREGROUND);

    // Flèche de Maj
    static const lv_point_t arrow[] = {
        {17, 30}, {31, 45}, {24, 45}, {24, 65}, {10, 65}, {10, 45}, {3, 45}, {17, 30},
    };
    if (locked) {
        // LVGL 8 ne remplit que les polygones convexes : tête et tige séparément.
        static const lv_point_t head[] = {{17, 30}, {31, 45}, {3, 45}};
        lv_canvas_draw_polygon(canvas, head, ARRAY_SIZE(head), &rect_fg_dsc);
        lv_canvas_draw_rect(canvas, 10, 45, 15, 21, &rect_fg_dsc);
    } else {
        lv_draw_line_dsc_t line_dsc;
        lv_draw_line_dsc_init(&line_dsc);
        line_dsc.color = LVGL_FOREGROUND;
        line_dsc.width = 2;
        line_dsc.round_start = 1;
        line_dsc.round_end = 1;
        lv_canvas_draw_line(canvas, arrow, ARRAY_SIZE(arrow), &line_dsc);
    }

    // Cadenas : anse (demi-cercle + montants) puis corps
    const int cx = 51, r = 8, sw = 3;
    const int bx = 39, by = 46, bw = 25, bh = 20;
    const int ay = locked ? 38 : 32; // centre de l'anse, levée si ouvert

    lv_draw_arc_dsc_t arc_dsc;
    lv_draw_arc_dsc_init(&arc_dsc);
    arc_dsc.color = LVGL_FOREGROUND;
    arc_dsc.width = sw;
    lv_canvas_draw_arc(canvas, cx, ay, r, 180, 360, &arc_dsc);
    lv_canvas_draw_rect(canvas, cx - r, ay, sw, by - ay + 1, &rect_fg_dsc);
    // Montant droit : rentre dans le corps si fermé, s'arrête au-dessus sinon
    lv_canvas_draw_rect(canvas, cx + r - sw + 1, ay, sw, locked ? by - ay + 1 : 5, &rect_fg_dsc);

    lv_draw_rect_dsc_t body_dsc;
    init_rect_dsc(&body_dsc, locked ? LVGL_FOREGROUND : LVGL_BACKGROUND);
    body_dsc.radius = 3;
    body_dsc.border_color = LVGL_FOREGROUND;
    body_dsc.border_width = 2;
    lv_canvas_draw_rect(canvas, bx, by, bw, bh, &body_dsc);

    // Trou de serrure : rond + fente
    lv_draw_rect_dsc_t hole_dsc;
    init_rect_dsc(&hole_dsc, locked ? LVGL_BACKGROUND : LVGL_FOREGROUND);
    hole_dsc.radius = LV_RADIUS_CIRCLE;
    lv_canvas_draw_rect(canvas, cx - 3, by + 5, 7, 7, &hole_dsc);
    hole_dsc.radius = 0;
    lv_canvas_draw_rect(canvas, cx - 1, by + 9, 3, 7, &hole_dsc);
}

static void draw_top(struct typing_screen *widget) {
    lv_obj_t *canvas = widget->top;
    const struct typing_screen_state *state = &widget->state;

    lv_draw_rect_dsc_t rect_bg_dsc;
    init_rect_dsc(&rect_bg_dsc, LVGL_BACKGROUND);

    lv_draw_label_dsc_t status_dsc;
    init_label_dsc(&status_dsc, LVGL_FOREGROUND, &lv_font_montserrat_16, LV_TEXT_ALIGN_RIGHT);

    // Fond
    lv_canvas_draw_rect(canvas, 0, 0, CANVAS_SIZE, CANVAS_SIZE, &rect_bg_dsc);

    // Ligne du haut : batterie + liaison avec la moitié gauche
    draw_battery(canvas, state->battery, state->charging);
    lv_canvas_draw_text(canvas, 0, 0, CANVAS_SIZE, &status_dsc,
                        state->connected ? LV_SYMBOL_WIFI : LV_SYMBOL_CLOSE);

    draw_caps_lock(canvas, state->caps_lock);

    rotate_canvas(canvas, widget->cbuf_top);
}

/* ---- Dessin : couches en pile de feuilles en perspective --------------- */

/*
 * La scène (68 x 92 en portrait) couvre le canvas du milieu (68 lignes) et les
 * 24 lignes visibles du canvas du bas. On la dessine sur un canvas caché, puis
 * on la recopie dans les deux.
 *
 * Une feuille par couche, la couche 0 en haut de la pile. Chaque feuille est un
 * trapèze (le bord arrière plus étroit que le bord avant) avec une tranche
 * noire. Les feuilles au-dessus de la couche active sont soulevées pour
 * découvrir sa face, où est écrit son nom ; au changement de couche, la pile
 * glisse vers la nouvelle position.
 */
#define SHEET_INSET 4  /* retrait du bord arrière, de chaque côté */
#define SHEET_DEPTH 30 /* hauteur de la face */
#define SHEET_THICK 2  /* tranche sous la face */
#define SHEET_SPAN (SHEET_DEPTH + SHEET_THICK + 1)
#define SHEET_LEFT 1
#define SHEET_RIGHT (CANVAS_SIZE - 2)

static const lv_font_t *const layer_fonts[] = {
    &lv_font_montserrat_22, &lv_font_montserrat_18, &lv_font_montserrat_16,
    &lv_font_montserrat_14, &lv_font_montserrat_12,
};

static const char *layer_name(uint8_t layer, char *fallback, size_t len) {
    const char *name = (layer < LAYER_COUNT) ? layer_names[layer] : NULL;
    if (name == NULL || name[0] == '\0') {
        snprintf(fallback, len, "Couche %d", layer);
        name = fallback;
    }
    return name;
}

/* Largeur de la face à la ligne r (0 = bord arrière). */
static int sheet_width_at(int r) {
    const int back = SHEET_RIGHT - SHEET_LEFT + 1 - 2 * SHEET_INSET;
    return back + (2 * SHEET_INSET) * r / SHEET_DEPTH;
}

/* Plus grande police où le nom tient sur la face, à la hauteur où il est écrit. */
static const lv_font_t *name_font(const char *name) {
    for (size_t i = 0; i < ARRAY_SIZE(layer_fonts); i++) {
        const lv_font_t *font = layer_fonts[i];
        const int fh = lv_font_get_line_height(font);
        if (fh > SHEET_DEPTH - 2) {
            continue;
        }
        lv_point_t size;
        lv_txt_get_size(&size, name, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (size.x <= sheet_width_at((SHEET_DEPTH - fh) / 2) - 2) {
            return font;
        }
    }
    return layer_fonts[ARRAY_SIZE(layer_fonts) - 1];
}

static int sheet_gap(void) {
    if (LAYER_COUNT <= 2) {
        return 8;
    }
    return CLAMP((SCENE_HEIGHT - 4 - 2 * SHEET_SPAN - 2) / ((int)LAYER_COUNT - 2), 3, 8);
}

/* Position (haut de la face) de chaque feuille au repos, couche active découverte. */
static void sheets_rest_layout(uint8_t active, int16_t ys[]) {
    const int count = LAYER_COUNT;
    const int gap = sheet_gap();
    const int lift = SHEET_SPAN + 2 - gap;
    const int total = (count >= 2) ? (count - 2) * gap + 2 * SHEET_SPAN + 2 : SHEET_SPAN;
    const int y0 = MIN((SCENE_HEIGHT - total) / 2 + total, SCENE_HEIGHT) - SHEET_SPAN;
    // La couche 0 est en haut de la pile : la feuille i est à la place count - 1 - i
    // en partant du bas.
    const int active_slot = count - 1 - active;
    for (int i = 0; i < count; i++) {
        const int slot = count - 1 - i;
        ys[i] = y0 - slot * gap - ((slot > active_slot) ? lift : 0);
    }
}

static void draw_sheet(lv_obj_t *canvas, int y, const char *name) {
    lv_draw_rect_dsc_t rect_bg_dsc;
    init_rect_dsc(&rect_bg_dsc, LVGL_BACKGROUND);
    lv_draw_rect_dsc_t rect_fg_dsc;
    init_rect_dsc(&rect_fg_dsc, LVGL_FOREGROUND);
    lv_draw_line_dsc_t line_dsc;
    lv_draw_line_dsc_init(&line_dsc);
    line_dsc.color = LVGL_FOREGROUND;
    line_dsc.width = 1;

    const int front = y + SHEET_DEPTH;
    const lv_point_t face[4] = {
        {SHEET_LEFT + SHEET_INSET, y},
        {SHEET_RIGHT - SHEET_INSET, y},
        {SHEET_RIGHT, front},
        {SHEET_LEFT, front},
    };
    lv_canvas_draw_polygon(canvas, face, 4, &rect_bg_dsc);
    // Contour : côté gauche, bord arrière, côté droit (le bord avant est la tranche)
    const lv_point_t outline[4] = {face[3], face[0], face[1], face[2]};
    lv_canvas_draw_line(canvas, outline, 4, &line_dsc);
    // Tranche
    lv_canvas_draw_rect(canvas, SHEET_LEFT, front, SHEET_RIGHT - SHEET_LEFT + 1,
                        SHEET_THICK + 1, &rect_fg_dsc);

    if (name != NULL) {
        const lv_font_t *font = name_font(name);
        lv_draw_label_dsc_t label_dsc;
        init_label_dsc(&label_dsc, LVGL_FOREGROUND, font, LV_TEXT_ALIGN_CENTER);
        const int fh = lv_font_get_line_height(font);
        lv_canvas_draw_text(canvas, 0, y + (SHEET_DEPTH - fh) / 2 + 1, CANVAS_SIZE, &label_dsc,
                            name);
    }
}

static void draw_layers(struct typing_screen *widget) {
    lv_obj_t *canvas = widget->scene;
    const struct typing_screen_state *state = &widget->state;
    char fallback[12];

    lv_draw_rect_dsc_t rect_bg_dsc;
    init_rect_dsc(&rect_bg_dsc, LVGL_BACKGROUND);
    lv_canvas_draw_rect(canvas, 0, 0, CANVAS_SIZE, SCENE_HEIGHT, &rect_bg_dsc);

    if (LAYER_COUNT == 0 || state->layer >= LAYER_COUNT) {
        // Pas de pile possible : juste le nom, centré
        const char *name = layer_name(state->layer, fallback, sizeof(fallback));
        lv_draw_label_dsc_t label_dsc;
        init_label_dsc(&label_dsc, LVGL_FOREGROUND, name_font(name), LV_TEXT_ALIGN_CENTER);
        lv_canvas_draw_text(canvas, 0, SCENE_HEIGHT / 2 - 10, CANVAS_SIZE, &label_dsc, name);
    } else {
        // De bas en haut (dernière couche d'abord) : chaque feuille recouvre
        // l'arrière de celle du dessous.
        for (int i = (int)LAYER_COUNT - 1; i >= 0; i--) {
            const int y = widget->y_from[i] +
                          (widget->y_to[i] - widget->y_from[i]) * widget->progress / ANIM_RANGE;
            const bool named =
                (i == state->layer) || (widget->animating && i == widget->prev_layer);
            draw_sheet(canvas, y, named ? layer_name(i, fallback, sizeof(fallback)) : NULL);
        }
    }

    // Recopie dans les canvas du milieu et du bas, puis rotation
    const size_t middle_px = CANVAS_SIZE * CANVAS_SIZE;
    const size_t bottom_px = CANVAS_SIZE * (SCENE_HEIGHT - CANVAS_SIZE);
    memcpy(widget->cbuf_middle, widget->cbuf_scene, middle_px * sizeof(lv_color_t));
    memcpy(widget->cbuf_bottom, widget->cbuf_scene + middle_px, bottom_px * sizeof(lv_color_t));
    for (size_t i = bottom_px; i < middle_px; i++) {
        widget->cbuf_bottom[i] = LVGL_BACKGROUND;
    }
    rotate_canvas(widget->middle, widget->cbuf_middle);
    rotate_canvas(widget->bottom, widget->cbuf_bottom);
}

static void layers_anim_cb(void *var, int32_t value) {
    struct typing_screen *widget = var;
    widget->progress = value;
    draw_layers(widget);
}

static void layers_anim_ready_cb(lv_anim_t *anim) {
    struct typing_screen *widget = anim->var;
    widget->animating = false;
    draw_layers(widget);
}

/* Passe à une nouvelle couche ; animé sauf au premier affichage. */
static void show_layer(struct typing_screen *widget, uint8_t layer, bool animate) {
    if (LAYER_COUNT == 0 || layer >= LAYER_COUNT || !animate) {
        lv_anim_del(widget, layers_anim_cb);
        widget->state.layer = layer;
        widget->animating = false;
        if (layer < LAYER_COUNT) {
            sheets_rest_layout(layer, widget->y_to);
            memcpy(widget->y_from, widget->y_to, sizeof(widget->y_from));
        }
        widget->progress = ANIM_RANGE;
        draw_layers(widget);
        return;
    }

    // Repart de la position affichée (une animation peut être en cours).
    if (widget->state.layer < LAYER_COUNT) {
        for (int i = 0; i < (int)LAYER_COUNT; i++) {
            widget->y_from[i] = widget->y_from[i] + (widget->y_to[i] - widget->y_from[i]) *
                                                        widget->progress / ANIM_RANGE;
        }
    } else {
        sheets_rest_layout(layer, widget->y_from);
    }
    sheets_rest_layout(layer, widget->y_to);
    widget->prev_layer = widget->state.layer;
    widget->state.layer = layer;
    widget->progress = 0;
    widget->animating = true;

    lv_anim_del(widget, layers_anim_cb);
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, widget);
    lv_anim_set_exec_cb(&anim, layers_anim_cb);
    lv_anim_set_ready_cb(&anim, layers_anim_ready_cb);
    lv_anim_set_values(&anim, 0, ANIM_RANGE);
    lv_anim_set_time(&anim, ANIM_TIME_MS);
    lv_anim_set_path_cb(&anim, lv_anim_path_ease_in_out);
    lv_anim_start(&anim);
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
    show_layer(&screen_widget, layer, true);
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

    screen_widget.scene = lv_canvas_create(screen_widget.obj);
    lv_obj_add_flag(screen_widget.scene, LV_OBJ_FLAG_HIDDEN);
    lv_canvas_set_buffer(screen_widget.scene, screen_widget.cbuf_scene, CANVAS_SIZE,
                         SCENE_HEIGHT, LV_IMG_CF_TRUE_COLOR);

    show_layer(&screen_widget, (uint8_t)atomic_get(&received_layer), false);

    return screen;
}
