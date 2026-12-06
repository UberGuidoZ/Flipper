// nerd_eacs_session.c - runs nerd_session_run() on a worker thread, bridging
// its transport/PIN/log callbacks to the UART link and the GUI.
#include "nerd_eacs.h"

// link_flags bits
#define FLAG_CONNECTED 0x1
#define FLAG_DISCONNECTED 0x2
#define FLAG_ABORT 0x4

static int io_write_all(void* ctx, const uint8_t* buf, size_t n) {
    NerdApp* app = ctx;
    uint32_t f = furi_event_flag_get(app->link_flags);
    if(f & (FLAG_DISCONNECTED | FLAG_ABORT)) return -1;
    nerd_bridge_send(app, NBP_CMD_L2CAP_TX, buf, n);
    return 0;
}

static int io_read_exact(void* ctx, uint8_t* buf, size_t n) {
    NerdApp* app = ctx;
    size_t got = 0;
    uint32_t waited = 0;
    const uint32_t budget_ms = 30000; // mirrors the macOS stream read timeout
    while(got < n) {
        uint32_t f = furi_event_flag_get(app->link_flags);
        if(f & (FLAG_DISCONNECTED | FLAG_ABORT)) return -1;
        size_t r = furi_stream_buffer_receive(app->l2cap_rx, buf + got, n - got, 100);
        if(r == 0) {
            waited += 100;
            if(waited >= budget_ms) return -1;
            continue;
        }
        got += r;
        waited = 0;
    }
    return 0;
}

static int io_get_pin(void* ctx, char* pin, size_t cap) {
    NerdApp* app = ctx;
    app->pin_cancelled = false;
    memset(app->pin_input, 0, sizeof(app->pin_input));
    // ask the GUI thread to show the PIN keyboard
    view_dispatcher_send_custom_event(app->view_dispatcher, NerdEvtShowPin);

    // wait for the GUI to post the PIN (or Back/abort)
    for(;;) {
        uint32_t f = furi_event_flag_get(app->link_flags);
        if(f & (FLAG_DISCONNECTED | FLAG_ABORT)) return -1;
        if(furi_semaphore_acquire(app->pin_sem, 100) == FuriStatusOk) break;
    }
    if(app->pin_cancelled) return -1;
    strncpy(pin, app->pin_input, cap - 1);
    pin[cap - 1] = '\0';
    return 0;
}

static void io_log(void* ctx, const char* msg) {
    nerd_log_push((NerdApp*)ctx, msg);
}

static int32_t nerd_session_worker(void* ctx) {
    NerdApp* app = ctx;

    // Wait for the bridge to report L2CAP open.
    if(!app->connected) {
        uint32_t f = furi_event_flag_wait(
            app->link_flags, FLAG_CONNECTED | FLAG_DISCONNECTED | FLAG_ABORT,
            FuriFlagWaitAny, 20000);
        if(!(f & FLAG_CONNECTED)) {
            app->result.code = NERD_RESULT_FAILURE;
            app->result.eacs_sent = 0;
            strncpy(app->result.message, "bridge did not connect", sizeof(app->result.message) - 1);
            app->result.message[sizeof(app->result.message) - 1] = '\0';
            app->session_running = false;
            view_dispatcher_send_custom_event(app->view_dispatcher, NerdEvtSessionDone);
            return 0;
        }
    }

    nerd_io_t io = {
        .read_exact = io_read_exact,
        .write_all = io_write_all,
        .get_pin = io_get_pin,
        .log = io_log,
        .ctx = app,
    };
    nerd_session_run(&io, &app->result);

    // Always tell the bridge to tear down the link.
    nerd_bridge_send(app, NBP_CMD_DISCONNECT, NULL, 0);

    app->session_running = false;
    view_dispatcher_send_custom_event(app->view_dispatcher, NerdEvtSessionDone);
    return 0;
}

void nerd_session_start(NerdApp* app) {
    if(app->session_running) return;
    // reset link state
    furi_event_flag_clear(app->link_flags, FLAG_CONNECTED | FLAG_DISCONNECTED | FLAG_ABORT);
    app->connected = false;
    app->disconnected = false;
    // drain any stale L2CAP bytes
    uint8_t scratch[64];
    while(furi_stream_buffer_receive(app->l2cap_rx, scratch, sizeof(scratch), 0) > 0) {
    }

    app->session_running = true;
    app->session_thread = furi_thread_alloc_ex("NerdSession", 16384, nerd_session_worker, app);
    furi_thread_start(app->session_thread);
}

void nerd_session_stop(NerdApp* app) {
    if(!app->session_thread) return;
    furi_event_flag_set(app->link_flags, FLAG_ABORT);
    // unblock get_pin if it is waiting
    app->pin_cancelled = true;
    furi_semaphore_release(app->pin_sem);
    furi_thread_join(app->session_thread);
    furi_thread_free(app->session_thread);
    app->session_thread = NULL;
    app->session_running = false;
}
