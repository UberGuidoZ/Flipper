// nerd_eacs.h - Flipper app state and shared declarations.
#pragma once

#include <furi.h>
#include <furi_hal.h>
#include <gui/gui.h>
#include <gui/view_dispatcher.h>
#include <gui/scene_manager.h>
#include <gui/modules/submenu.h>
#include <gui/modules/dialog_ex.h>
#include <gui/modules/text_input.h>
#include <gui/modules/widget.h>

#include "../core/nerd_bridge_proto.h"
#include "../core/nerd_session.h"

#define NERD_TAG "NeRDEACS"

// UART to the BLE bridge module. USART1 == Flipper GPIO pin 13 (TX) / 14 (RX).
#define NERD_UART_BAUD 115200
#define NERD_UART_SERIAL_ID FuriHalSerialIdUsart

#define NERD_MAX_DEVICES 16
#define NERD_NAME_MAX 24
#define NERD_LOG_LINES 7
#define NERD_LOG_WIDTH 40
#define NERD_PIN_MAX 12

typedef struct {
    uint8_t addr_type;
    uint8_t addr[6];
    int8_t rssi;
    char name[NERD_NAME_MAX + 1];
} NerdDevice;

typedef enum {
    NerdViewSubmenu,
    NerdViewDialog,
    NerdViewTextInput,
    NerdViewWidget,
} NerdViewId;

typedef enum {
    NerdEvtRefreshDevices = 100,
    NerdEvtRefreshLog,
    NerdEvtShowPin,
    NerdEvtConnected,
    NerdEvtDisconnected,
    NerdEvtSessionDone,
} NerdCustomEvent;

typedef struct {
    Gui* gui;
    ViewDispatcher* view_dispatcher;
    SceneManager* scene_manager;
    Submenu* submenu;
    DialogEx* dialog;
    TextInput* text_input;
    Widget* widget;

    // UART / bridge link
    FuriHalSerialHandle* serial;
    FuriStreamBuffer* rx_stream;   // raw UART bytes from the bridge
    FuriStreamBuffer* l2cap_rx;    // reassembled L2CAP payload bytes for the session
    FuriThread* uart_thread;       // parses packets off rx_stream
    volatile bool uart_running;

    // Session worker
    FuriThread* session_thread;
    volatile bool session_running;
    FuriEventFlag* link_flags;     // Connected / Disconnected signalling
    nerd_result_t result;

    // PIN handoff (session thread <-> GUI thread)
    FuriSemaphore* pin_sem;
    char pin_input[NERD_PIN_MAX + 1];
    volatile bool pin_cancelled;
    volatile bool pin_delivered;

    // Discovered devices (guarded by mutex)
    FuriMutex* mutex;
    NerdDevice devices[NERD_MAX_DEVICES];
    uint8_t device_count;
    uint8_t selected_device; // index chosen by the operator

    // Progress log (guarded by mutex)
    char log[NERD_LOG_LINES][NERD_LOG_WIDTH + 1];
    uint8_t log_count;

    volatile bool connected;
    volatile bool disconnected;
} NerdApp;

// uart / bridge
void nerd_uart_start(NerdApp* app);
void nerd_uart_stop(NerdApp* app);
void nerd_bridge_send(NerdApp* app, uint8_t type, const uint8_t* payload, size_t len);

// session thread control
void nerd_session_start(NerdApp* app);
void nerd_session_stop(NerdApp* app);

// log helper (thread-safe); pushes a line and asks the GUI to refresh.
void nerd_log_push(NerdApp* app, const char* line);

// scene handler tables (generated from scenes_config.h)
extern void (*const nerd_eacs_scene_on_enter_handlers[])(void*);
extern bool (*const nerd_eacs_scene_on_event_handlers[])(void*, SceneManagerEvent);
extern void (*const nerd_eacs_scene_on_exit_handlers[])(void*);
