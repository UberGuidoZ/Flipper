// nerd_eacs_uart.c — UART link to the external BLE bridge module.
//
// Uses the firmware serial manager (furi_hal_serial_*). An async RX callback
// copies incoming bytes into rx_stream; a worker thread runs them through the
// shared packet parser and dispatches bridge events. TX builds framed packets
// and writes them synchronously.
#include "nerd_eacs.h"

static void nerd_uart_rx_cb(FuriHalSerialHandle* handle, FuriHalSerialRxEvent ev, void* ctx) {
    NerdApp* app = ctx;
    if(ev & FuriHalSerialRxEventData) {
        uint8_t b = furi_hal_serial_async_rx(handle);
        furi_stream_buffer_send(app->rx_stream, &b, 1, 0);
    }
}

static void nerd_add_device(NerdApp* app, const uint8_t* pl, size_t len) {
    if(len < 9) return; // addr_type + addr(6) + rssi + name_len
    uint8_t addr_type = pl[0];
    const uint8_t* addr = pl + 1;
    int8_t rssi = (int8_t)pl[7];
    uint8_t nlen = pl[8];
    if(9u + nlen > len) nlen = (uint8_t)(len - 9);
    if(nlen > NERD_NAME_MAX) nlen = NERD_NAME_MAX;

    furi_mutex_acquire(app->mutex, FuriWaitForever);
    // dedupe by address
    int found = -1;
    for(int i = 0; i < app->device_count; i++) {
        if(app->devices[i].addr_type == addr_type &&
           memcmp(app->devices[i].addr, addr, 6) == 0) {
            found = i;
            break;
        }
    }
    if(found < 0 && app->device_count < NERD_MAX_DEVICES) {
        found = app->device_count++;
        app->devices[found].addr_type = addr_type;
        memcpy(app->devices[found].addr, addr, 6);
    }
    if(found >= 0) {
        app->devices[found].rssi = rssi;
        memcpy(app->devices[found].name, pl + 9, nlen);
        app->devices[found].name[nlen] = '\0';
    }
    furi_mutex_release(app->mutex);
    view_dispatcher_send_custom_event(app->view_dispatcher, NerdEvtRefreshDevices);
}

static void nerd_handle_packet(NerdApp* app, nbp_packet_t* pkt) {
    switch(pkt->type) {
    case NBP_EVT_DEVICE:
        nerd_add_device(app, pkt->payload, pkt->len);
        break;
    case NBP_EVT_CONNECTED:
        app->connected = true;
        app->disconnected = false;
        furi_event_flag_set(app->link_flags, 0x1);
        view_dispatcher_send_custom_event(app->view_dispatcher, NerdEvtConnected);
        break;
    case NBP_EVT_DISCONNECTED:
        app->disconnected = true;
        app->connected = false;
        furi_event_flag_set(app->link_flags, 0x2);
        view_dispatcher_send_custom_event(app->view_dispatcher, NerdEvtDisconnected);
        break;
    case NBP_EVT_L2CAP_RX:
        furi_stream_buffer_send(app->l2cap_rx, pkt->payload, pkt->len, FuriWaitForever);
        break;
    case NBP_EVT_STATUS: {
        char line[NERD_LOG_WIDTH + 1];
        size_t n = pkt->len < NERD_LOG_WIDTH ? pkt->len : NERD_LOG_WIDTH;
        memcpy(line, pkt->payload, n);
        line[n] = '\0';
        nerd_log_push(app, line);
        break;
    }
    case NBP_EVT_ERROR: {
        char line[NERD_LOG_WIDTH + 1];
        line[0] = 'E';
        line[1] = ':';
        size_t n = pkt->len > 1 ? pkt->len - 1 : 0;
        if(n > NERD_LOG_WIDTH - 2) n = NERD_LOG_WIDTH - 2;
        memcpy(line + 2, pkt->payload + 1, n);
        line[2 + n] = '\0';
        nerd_log_push(app, line);
        break;
    }
    case NBP_EVT_PONG:
        nerd_log_push(app, "bridge online");
        break;
    default:
        break;
    }
}

static int32_t nerd_uart_worker(void* ctx) {
    NerdApp* app = ctx;
    nbp_parser_t parser;
    nbp_parser_init(&parser);
    uint8_t buf[128];
    while(app->uart_running) {
        size_t n = furi_stream_buffer_receive(app->rx_stream, buf, sizeof(buf), 50);
        for(size_t i = 0; i < n; i++) {
            if(nbp_parser_push(&parser, buf[i])) {
                nerd_handle_packet(app, &parser.pkt);
            }
        }
    }
    return 0;
}

void nerd_bridge_send(NerdApp* app, uint8_t type, const uint8_t* payload, size_t len) {
    if(!app->serial) return;
    static uint8_t out[NBP_HEADER_LEN + NBP_MAX_PAYLOAD + 1];
    // chunk oversized payloads (L2CAP frames here are well under NBP_MAX_PAYLOAD)
    size_t off = 0;
    do {
        size_t chunk = len - off;
        if(chunk > NBP_MAX_PAYLOAD) chunk = NBP_MAX_PAYLOAD;
        size_t total = nbp_build(type, payload ? payload + off : NULL, chunk, out, sizeof(out));
        if(total) furi_hal_serial_tx(app->serial, out, total);
        off += chunk;
    } while(off < len);
}

void nerd_uart_start(NerdApp* app) {
    app->serial = furi_hal_serial_control_acquire(NERD_UART_SERIAL_ID);
    if(!app->serial) {
        nerd_log_push(app, "UART busy/unavailable");
        return;
    }
    furi_hal_serial_init(app->serial, NERD_UART_BAUD);
    app->uart_running = true;
    app->uart_thread = furi_thread_alloc_ex("NerdUart", 2048, nerd_uart_worker, app);
    furi_thread_start(app->uart_thread);
    furi_hal_serial_async_rx_start(app->serial, nerd_uart_rx_cb, app, false);
}

void nerd_uart_stop(NerdApp* app) {
    if(app->serial) {
        furi_hal_serial_async_rx_stop(app->serial);
    }
    if(app->uart_running) {
        app->uart_running = false;
        furi_thread_join(app->uart_thread);
        furi_thread_free(app->uart_thread);
        app->uart_thread = NULL;
    }
    if(app->serial) {
        furi_hal_serial_deinit(app->serial);
        furi_hal_serial_control_release(app->serial);
        app->serial = NULL;
    }
}
