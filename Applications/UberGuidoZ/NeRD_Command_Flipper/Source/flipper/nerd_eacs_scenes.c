// nerd_eacs_scenes.c - all scene handlers.
#include "nerd_eacs.h"
#include "nerd_eacs_scenes.h"

// ============================ Warning ==================================

static void warning_dialog_cb(DialogExResult result, void* context) {
    NerdApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, (uint32_t)result);
}

void nerd_eacs_scene_warning_on_enter(void* context) {
    NerdApp* app = context;
    DialogEx* d = app->dialog;
    dialog_ex_reset(d);
    dialog_ex_set_header(d, "NeRD EACS", 64, 2, AlignCenter, AlignTop);
    dialog_ex_set_text(
        d,
        "ERASES the target device\n(Erase All Content & Settings).\n"
        "Recovery mode + on-screen\ncode required. No undo.",
        64, 30, AlignCenter, AlignCenter);
    dialog_ex_set_left_button_text(d, "Cancel");
    dialog_ex_set_right_button_text(d, "Proceed");
    dialog_ex_set_result_callback(d, warning_dialog_cb);
    dialog_ex_set_context(d, app);
    view_dispatcher_switch_to_view(app->view_dispatcher, NerdViewDialog);
}

bool nerd_eacs_scene_warning_on_event(void* context, SceneManagerEvent event) {
    NerdApp* app = context;
    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == DialogExResultRight) {
            scene_manager_next_scene(app->scene_manager, NerdEacsSceneScan);
            return true;
        } else if(event.event == DialogExResultLeft) {
            view_dispatcher_stop(app->view_dispatcher);
            return true;
        }
    }
    return false;
}

void nerd_eacs_scene_warning_on_exit(void* context) {
    UNUSED(context);
}

// ============================== Scan ===================================

static void scan_submenu_cb(void* context, uint32_t index) {
    NerdApp* app = context;
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    if(index >= app->device_count) {
        furi_mutex_release(app->mutex);
        return;
    }
    app->selected_device = (uint8_t)index;
    uint8_t payload[7];
    payload[0] = app->devices[index].addr_type;
    memcpy(payload + 1, app->devices[index].addr, 6);
    furi_mutex_release(app->mutex);

    nerd_bridge_send(app, NBP_CMD_SCAN_STOP, NULL, 0);
    nerd_bridge_send(app, NBP_CMD_CONNECT, payload, sizeof(payload));
    scene_manager_next_scene(app->scene_manager, NerdEacsSceneWork);
}

static void scan_rebuild(NerdApp* app) {
    submenu_reset(app->submenu);
    submenu_set_header(app->submenu, "Scanning - pick target");
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    for(int i = 0; i < app->device_count; i++) {
        char label[40];
        const char* nm = app->devices[i].name[0] ? app->devices[i].name : "(unnamed)";
        snprintf(label, sizeof(label), "%02X%02X%02X %s %ddBm",
                 app->devices[i].addr[3], app->devices[i].addr[4], app->devices[i].addr[5], nm,
                 app->devices[i].rssi);
        submenu_add_item(app->submenu, label, (uint32_t)i, scan_submenu_cb, app);
    }
    furi_mutex_release(app->mutex);
}

void nerd_eacs_scene_scan_on_enter(void* context) {
    NerdApp* app = context;
    app->device_count = 0;
    scan_rebuild(app);
    nerd_bridge_send(app, NBP_CMD_PING, NULL, 0);
    nerd_bridge_send(app, NBP_CMD_SCAN_START, NULL, 0);
    view_dispatcher_switch_to_view(app->view_dispatcher, NerdViewSubmenu);
}

bool nerd_eacs_scene_scan_on_event(void* context, SceneManagerEvent event) {
    NerdApp* app = context;
    if(event.type == SceneManagerEventTypeCustom && event.event == NerdEvtRefreshDevices) {
        uint32_t sel = submenu_get_selected_item(app->submenu);
        scan_rebuild(app);
        submenu_set_selected_item(app->submenu, sel);
        return true;
    }
    return false;
}

void nerd_eacs_scene_scan_on_exit(void* context) {
    NerdApp* app = context;
    nerd_bridge_send(app, NBP_CMD_SCAN_STOP, NULL, 0);
    submenu_reset(app->submenu);
}

// =============================== Pin ===================================

static void pin_commit_cb(void* context) {
    NerdApp* app = context;
    app->pin_delivered = true;
    furi_semaphore_release(app->pin_sem); // hand the PIN to the session thread
    scene_manager_previous_scene(app->scene_manager); // back to Work
}

void nerd_eacs_scene_pin_on_enter(void* context) {
    NerdApp* app = context;
    app->pin_delivered = false;
    TextInput* ti = app->text_input;
    text_input_reset(ti);
    text_input_set_header_text(ti, "Enter the 6-digit code");
    text_input_set_minimum_length(ti, 1);
    text_input_set_result_callback(
        ti, pin_commit_cb, app, app->pin_input, NERD_PIN_MAX + 1, true);
    view_dispatcher_switch_to_view(app->view_dispatcher, NerdViewTextInput);
}

bool nerd_eacs_scene_pin_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}

void nerd_eacs_scene_pin_on_exit(void* context) {
    NerdApp* app = context;
    if(!app->pin_delivered) {
        // operator backed out -> cancel the pairing
        app->pin_cancelled = true;
        furi_semaphore_release(app->pin_sem);
    }
}

// =============================== Work ==================================

static void work_redraw(NerdApp* app) {
    widget_reset(app->widget);
    widget_add_string_element(app->widget, 2, 2, AlignLeft, AlignTop, FontPrimary, "Working...");
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    for(int i = 0; i < app->log_count; i++) {
        widget_add_string_element(
            app->widget, 2, 14 + i * 7, AlignLeft, AlignTop, FontSecondary, app->log[i]);
    }
    furi_mutex_release(app->mutex);
}

void nerd_eacs_scene_work_on_enter(void* context) {
    NerdApp* app = context;
    work_redraw(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, NerdViewWidget);
    if(!app->session_running && !app->session_thread) {
        nerd_session_start(app);
    }
}

bool nerd_eacs_scene_work_on_event(void* context, SceneManagerEvent event) {
    NerdApp* app = context;
    if(event.type == SceneManagerEventTypeCustom) {
        switch(event.event) {
        case NerdEvtRefreshLog:
        case NerdEvtConnected:
        case NerdEvtDisconnected:
            work_redraw(app);
            return true;
        case NerdEvtShowPin:
            scene_manager_next_scene(app->scene_manager, NerdEacsScenePin);
            return true;
        case NerdEvtSessionDone:
            scene_manager_next_scene(app->scene_manager, NerdEacsSceneResult);
            return true;
        default:
            break;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        // abort the in-flight session, then let the manager pop to Scan
        nerd_session_stop(app);
        nerd_bridge_send(app, NBP_CMD_DISCONNECT, NULL, 0);
        return false;
    }
    return false;
}

void nerd_eacs_scene_work_on_exit(void* context) {
    UNUSED(context);
    // Do NOT stop the session here: Work->Pin transitions pass through on_exit
    // while the session is blocked waiting for the PIN.
}

// ============================= Result ==================================

void nerd_eacs_scene_result_on_enter(void* context) {
    NerdApp* app = context;
    bool ok = (app->result.code == NERD_RESULT_SUCCESS);
    widget_reset(app->widget);
    widget_add_string_element(
        app->widget, 64, 4, AlignCenter, AlignTop, FontPrimary, ok ? "SUCCESS" : "FAILED");
    // wrap the message across lines
    const char* m = app->result.message;
    char line[36];
    int y = 22;
    size_t len = strlen(m);
    size_t pos = 0;
    while(pos < len && y < 56) {
        size_t n = len - pos;
        if(n > 32) n = 32;
        memcpy(line, m + pos, n);
        line[n] = '\0';
        widget_add_string_element(app->widget, 2, y, AlignLeft, AlignTop, FontSecondary, line);
        pos += n;
        y += 10;
    }
    if(app->result.eacs_sent && !ok) {
        widget_add_string_element(
            app->widget, 2, y, AlignLeft, AlignTop, FontSecondary, "cmd sent: do NOT retry");
    }
    widget_add_string_element(app->widget, 64, 56, AlignCenter, AlignTop, FontSecondary,
                              "Back to exit");
    view_dispatcher_switch_to_view(app->view_dispatcher, NerdViewWidget);
}

bool nerd_eacs_scene_result_on_event(void* context, SceneManagerEvent event) {
    NerdApp* app = context;
    if(event.type == SceneManagerEventTypeBack) {
        view_dispatcher_stop(app->view_dispatcher);
        return true;
    }
    return false;
}

void nerd_eacs_scene_result_on_exit(void* context) {
    UNUSED(context);
}
