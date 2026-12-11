/*
 * Moitié gauche (central) : envoie la couche active à la moitié droite.
 *
 * - À chaque changement de couche.
 * - Quelques secondes après chaque (re)connexion de la moitié droite, avec
 *   aussi l'état Verr. Maj : ZMK ne le renvoie pas tout seul à la reconnexion.
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/kernel.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/logging/log.h>
LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#include <zmk/behavior.h>
#include <zmk/event_manager.h>
#include <zmk/events/layer_state_changed.h>
#include <zmk/keymap.h>
#include <zmk/split/central.h>

#if IS_ENABLED(CONFIG_ZMK_SPLIT_PERIPHERAL_HID_INDICATORS)
#include <zmk/hid_indicators.h>
#endif

#include "sofle_status.h"

static void send_message(uint32_t msg, uint32_t value) {
    struct zmk_behavior_binding binding = {
        .behavior_dev = SOFLE_STATUS_BEHAVIOR_NAME,
        .param1 = msg,
        .param2 = value,
    };
    struct zmk_behavior_binding_event event = {
        .timestamp = k_uptime_get(),
    };

    for (uint8_t source = 0; source < ZMK_SPLIT_CENTRAL_PERIPHERAL_COUNT; source++) {
        int err = zmk_split_central_invoke_behavior(source, &binding, event, true);
        if (err) {
            LOG_DBG("sfl_stat: envoi impossible vers %d (%d)", source, err);
        }
    }
}

static void send_layer(void) {
    zmk_keymap_layer_id_t id = zmk_keymap_layer_index_to_id(zmk_keymap_highest_layer_active());
    send_message(SOFLE_STATUS_MSG_LAYER, id);
}

/* ---- Changement de couche ---------------------------------------------- */

static void layer_work_cb(struct k_work *work) { send_layer(); }

static K_WORK_DEFINE(layer_work, layer_work_cb);

static int layer_listener_cb(const zmk_event_t *eh) {
    k_work_submit(&layer_work);
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(sofle_status_relay, layer_listener_cb);
ZMK_SUBSCRIPTION(sofle_status_relay, zmk_layer_state_changed);

/* ---- Resynchronisation après (re)connexion de la moitié droite --------- */

#define RESYNC_ATTEMPTS 3

static int resync_remaining;

static void resync_work_cb(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(resync_work, resync_work_cb);

static void resync_work_cb(struct k_work *work) {
    send_layer();
#if IS_ENABLED(CONFIG_ZMK_SPLIT_PERIPHERAL_HID_INDICATORS)
    zmk_split_central_update_hid_indicator(zmk_hid_indicators_get_current_profile());
#endif

    // La découverte GATT peut prendre un moment : on renvoie plusieurs fois,
    // les messages sont idempotents.
    if (--resync_remaining > 0) {
        k_work_reschedule(&resync_work, K_SECONDS(3));
    }
}

static void on_connected(struct bt_conn *conn, uint8_t err) {
    if (err) {
        return;
    }

    // Le clavier n'est « central » BLE que vis-à-vis de ses moitiés
    // périphériques ; face au PC, il est périphérique.
    struct bt_conn_info info;
    if (bt_conn_get_info(conn, &info) == 0 && info.role == BT_CONN_ROLE_CENTRAL) {
        resync_remaining = RESYNC_ATTEMPTS;
        k_work_reschedule(&resync_work, K_SECONDS(2));
    }
}

BT_CONN_CB_DEFINE(sofle_status_conn_cb) = {
    .connected = on_connected,
};
