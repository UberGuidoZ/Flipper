// nerd_eacs.c — app lifecycle, view dispatcher wiring, entry point.
#include "nerd_eacs.h"
#include "nerd_eacs_scenes.h"

extern const SceneManagerHandlers nerd_eacs_scene_handlers;

static bool nerd_custom_event_callback(void* context, uint32_t event) {
    NerdApp* app = context;
    return scene_manager_handle_custom_event(app->scene_manager, event);
}

static bool nerd_back_event_callback(void* context) {
    NerdApp* app = context;
    return scene_manager_handle_back_event(app->scene_manager);
}

void nerd_log_push(NerdApp* app, const char* line) {
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    if(app->log_count < NERD_LOG_LINES) {
        strncpy(app->log[app->log_count], line, NERD_LOG_WIDTH);
        app->log[app->log_count][NERD_LOG_WIDTH] = '\0';
        app->log_count++;
    } else {
        // scroll up
        for(int i = 1; i < NERD_LOG_LINES; i++) {
            memcpy(app->log[i - 1], app->log[i], NERD_LOG_WIDTH + 1);
        }
        strncpy(app->log[NERD_LOG_LINES - 1], line, NERD_LOG_WIDTH);
        app->log[NERD_LOG_LINES - 1][NERD_LOG_WIDTH] = '\0';
    }
    furi_mutex_release(app->mutex);
    view_dispatcher_send_custom_event(app->view_dispatcher, NerdEvtRefreshLog);
}

static NerdApp* nerd_app_alloc(void) {
    NerdApp* app = malloc(sizeof(NerdApp));
    memset(app, 0, sizeof(NerdApp));

    app->gui = furi_record_open(RECORD_GUI);
    app->view_dispatcher = view_dispatcher_alloc();
    app->scene_manager = scene_manager_alloc(&nerd_eacs_scene_handlers, app);

    view_dispatcher_enable_queue(app->view_dispatcher);
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_custom_event_callback(app->view_dispatcher, nerd_custom_event_callback);
    view_dispatcher_set_navigation_event_callback(app->view_dispatcher, nerd_back_event_callback);

    app->submenu = submenu_alloc();
    app->dialog = dialog_ex_alloc();
    app->text_input = text_input_alloc();
    app->widget = widget_alloc();

    view_dispatcher_add_view(app->view_dispatcher, NerdViewSubmenu, submenu_get_view(app->submenu));
    view_dispatcher_add_view(app->view_dispatcher, NerdViewDialog, dialog_ex_get_view(app->dialog));
    view_dispatcher_add_view(
        app->view_dispatcher, NerdViewTextInput, text_input_get_view(app->text_input));
    view_dispatcher_add_view(app->view_dispatcher, NerdViewWidget, widget_get_view(app->widget));

    app->mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    app->link_flags = furi_event_flag_alloc();
    app->pin_sem = furi_semaphore_alloc(8, 0); // starts empty; headroom avoids over-release asserts
    app->rx_stream = furi_stream_buffer_alloc(2048, 1);
    app->l2cap_rx = furi_stream_buffer_alloc(8192, 1);

    view_dispatcher_attach_to_gui(app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);
    return app;
}

static void nerd_app_free(NerdApp* app) {
    nerd_session_stop(app);
    nerd_uart_stop(app);

    view_dispatcher_remove_view(app->view_dispatcher, NerdViewSubmenu);
    view_dispatcher_remove_view(app->view_dispatcher, NerdViewDialog);
    view_dispatcher_remove_view(app->view_dispatcher, NerdViewTextInput);
    view_dispatcher_remove_view(app->view_dispatcher, NerdViewWidget);

    submenu_free(app->submenu);
    dialog_ex_free(app->dialog);
    text_input_free(app->text_input);
    widget_free(app->widget);

    scene_manager_free(app->scene_manager);
    view_dispatcher_free(app->view_dispatcher);
    furi_record_close(RECORD_GUI);

    furi_stream_buffer_free(app->rx_stream);
    furi_stream_buffer_free(app->l2cap_rx);
    furi_semaphore_free(app->pin_sem);
    furi_event_flag_free(app->link_flags);
    furi_mutex_free(app->mutex);
    free(app);
}

int32_t nerd_eacs_app(void* p) {
    UNUSED(p);
    NerdApp* app = nerd_app_alloc();

    nerd_uart_start(app);
    scene_manager_next_scene(app->scene_manager, NerdEacsSceneWarning);
    view_dispatcher_run(app->view_dispatcher);

    nerd_app_free(app);
    return 0;
}
