/*
 * Utilitaires de dessin pour le nice!view (160x68, monté en portrait).
 * Adapté de app/boards/shields/nice_view/widgets/util.h
 * Copyright (c) 2023 The ZMK Contributors
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <lvgl.h>
#include <stdbool.h>
#include <stdint.h>

#define CANVAS_SIZE 68

#define LVGL_BACKGROUND                                                                            \
    (IS_ENABLED(CONFIG_NICE_VIEW_WIDGET_INVERTED) ? lv_color_black() : lv_color_white())
#define LVGL_FOREGROUND                                                                            \
    (IS_ENABLED(CONFIG_NICE_VIEW_WIDGET_INVERTED) ? lv_color_white() : lv_color_black())

/* Fait pivoter un canvas de 90° pour un affichage en portrait. */
void rotate_canvas(lv_obj_t *canvas, lv_color_t cbuf[]);
/* Icône de batterie du nice!view d'origine (33 x 14 px) ; draw_battery la place en (0, 0). */
void draw_battery_at(lv_obj_t *canvas, lv_coord_t x, lv_coord_t y, uint8_t level,
                     bool charging);
void draw_battery(lv_obj_t *canvas, uint8_t level, bool charging);
void init_label_dsc(lv_draw_label_dsc_t *label_dsc, lv_color_t color, const lv_font_t *font,
                    lv_text_align_t align);
void init_rect_dsc(lv_draw_rect_dsc_t *rect_dsc, lv_color_t bg_color);
