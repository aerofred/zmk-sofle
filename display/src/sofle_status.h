/*
 * Relais d'état de la moitié gauche (central) vers la moitié droite (périphérique).
 *
 * La gauche invoque à distance le behavior « sfl_stat » de la droite
 * (même mécanisme que les commandes RGB), avec :
 *   param1 = type de message, param2 = valeur.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdint.h>

/* Nom du nœud devicetree du behavior (8 caractères max, limite du split ZMK). */
#define SOFLE_STATUS_BEHAVIOR_NAME "sfl_stat"

enum sofle_status_msg {
    /* param2 = identifiant de la couche active la plus haute */
    SOFLE_STATUS_MSG_LAYER = 1,
};

/* Côté droit : appelé par le behavior à la réception d'un message. */
void sofle_typing_screen_handle_status(uint32_t msg, uint32_t value);
