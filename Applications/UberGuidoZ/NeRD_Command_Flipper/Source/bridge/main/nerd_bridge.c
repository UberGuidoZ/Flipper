// nerd_bridge.c - ESP32 (NimBLE) reference BLE-L2CAP <-> UART bridge for the
// Flipper NeRD EACS app.
//
// Role: dumb, transparent relay. It does the radio; the Flipper does all NeRD /
// SRP / OPACK / crypto. Three jobs:
//   1. Scan for Apple recovery-mode advertisers and report them (EVT_DEVICE).
//   2. On CMD_CONNECT: GAP-connect the chosen device, open an L2CAP CoC on
//      PSM 0x82, report EVT_CONNECTED.
//   3. Shuttle bytes both ways: CMD_L2CAP_TX -> channel; channel RX -> EVT_L2CAP_RX.
//
// This is the integration seam. The UART/NBP half is complete and matches the
// Flipper side byte-for-byte (shared nerd_bridge_proto.h). The NimBLE half is a
// working reference; verify pins, PSM behavior and MTU against your board.
//
// Build: ESP-IDF v5.x, target esp32 / esp32s3 / esp32c3 (needs BLE). Enable
// NimBLE and L2CAP COC in menuconfig (see sdkconfig.defaults).

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/ringbuf.h"
#include "esp_log.h"
#include "driver/uart.h"
#include "nvs_flash.h"

#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_l2cap.h"
#include "host/util/util.h"

#include "nerd_bridge_proto.h"

#define TAG "nerd-bridge"

// ---- UART config (match the Flipper wiring doc) ----
#define BRIDGE_UART UART_NUM_1
#define BRIDGE_UART_TX 17 // -> Flipper pin 14 (RX)
#define BRIDGE_UART_RX 16 // <- Flipper pin 13 (TX)
#define BRIDGE_UART_BAUD 115200

#define L2CAP_PSM NBP_L2CAP_PSM
#define L2CAP_MTU 512
#define COC_BUF_COUNT (3 * MYNEWT_VAL(BLE_L2CAP_COC_MAX_NUM))

static uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static struct ble_l2cap_chan* s_chan = NULL;
static bool s_scanning = false;
static ble_addr_t s_target;
static bool s_have_target = false;

static uint8_t s_own_addr_type;
static os_membuf_t s_sdu_mem[OS_MEMPOOL_SIZE(COC_BUF_COUNT, L2CAP_MTU * 2)];
static struct os_mempool s_sdu_mempool;
static struct os_mbuf_pool s_sdu_mbuf_pool;

// -------------------- UART TX (bridge -> Flipper) --------------------
static SemaphoreHandle_t s_tx_lock;

static void bridge_emit(uint8_t type, const uint8_t* payload, size_t len) {
    static uint8_t out[NBP_HEADER_LEN + NBP_MAX_PAYLOAD + 1];
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    size_t off = 0;
    do {
        size_t chunk = len - off;
        if(chunk > NBP_MAX_PAYLOAD) chunk = NBP_MAX_PAYLOAD;
        size_t total = nbp_build(type, payload ? payload + off : NULL, chunk, out, sizeof(out));
        if(total) uart_write_bytes(BRIDGE_UART, (const char*)out, total);
        off += chunk;
    } while(off < len);
    xSemaphoreGive(s_tx_lock);
}

static void emit_status(const char* s) {
    bridge_emit(NBP_EVT_STATUS, (const uint8_t*)s, strlen(s));
}

// -------------------- recovery-advert matcher --------------------
// Mirror of BLE.swift matchesRecovery(): within the Apple manufacturer data
// (company id 0x4C 0x00 already stripped), walk TLVs - type, len, then len
// content bytes - and match type==0x0F with content[1]==0x25.
static bool matches_recovery(const uint8_t* d, int len) {
    int pos = 0;
    while(pos < len) {
        if(len - pos < 2) return false;
        uint8_t type = d[pos];
        int tlen = d[pos + 1];
        int dstart = pos + 2;
        if(tlen > len - dstart) return false;
        if(type == 15 && tlen >= 3 && d[pos + 3] == 37) return true;
        pos = dstart + tlen;
    }
    return false;
}

// -------------------- GAP / scan --------------------
static int bridge_gap_event(struct ble_gap_event* event, void* arg);

static void start_scan(void) {
    struct ble_gap_disc_params dp = {0};
    dp.passive = 0; // active: also grab scan responses
    dp.filter_duplicates = 0;
    dp.itvl = 0;
    dp.window = 0;
    int rc = ble_gap_disc(s_own_addr_type, BLE_HS_FOREVER, &dp, bridge_gap_event, NULL);
    if(rc == 0) {
        s_scanning = true;
        emit_status("scanning");
    } else {
        char m[48];
        snprintf(m, sizeof(m), "scan err %d", rc);
        emit_status(m);
    }
}

static void stop_scan(void) {
    if(s_scanning) {
        ble_gap_disc_cancel();
        s_scanning = false;
    }
}

static void report_device(const struct ble_gap_disc_desc* disc, const char* name, int name_len) {
    uint8_t pl[9 + NBP_MAX_PAYLOAD];
    pl[0] = disc->addr.type;
    // NimBLE stores addr little-endian; report big-endian (human/MSB-first).
    for(int i = 0; i < 6; i++) pl[1 + i] = disc->addr.val[5 - i];
    pl[7] = (uint8_t)disc->rssi;
    if(name_len > NBP_MAX_PAYLOAD - 9) name_len = NBP_MAX_PAYLOAD - 9;
    pl[8] = (uint8_t)(name_len < 0 ? 0 : name_len);
    if(name_len > 0) memcpy(pl + 9, name, name_len);
    bridge_emit(NBP_EVT_DEVICE, pl, 9 + (name_len > 0 ? name_len : 0));
}

// -------------------- L2CAP --------------------
static int l2cap_event(struct ble_l2cap_event* event, void* arg) {
    switch(event->type) {
    case BLE_L2CAP_EVENT_COC_CONNECTED:
        if(event->connect.status == 0) {
            s_chan = event->connect.chan;
            bridge_emit(NBP_EVT_CONNECTED, NULL, 0);
            emit_status("l2cap up");
        } else {
            uint8_t reason = (uint8_t)event->connect.status;
            bridge_emit(NBP_EVT_DISCONNECTED, &reason, 1);
        }
        return 0;

    case BLE_L2CAP_EVENT_COC_DISCONNECTED: {
        s_chan = NULL;
        uint8_t reason = 0;
        bridge_emit(NBP_EVT_DISCONNECTED, &reason, 1);
        return 0;
    }

    case BLE_L2CAP_EVENT_COC_DATA_RECEIVED: {
        struct os_mbuf* om = event->receive.sdu_rx;
        if(om) {
            uint16_t tot = OS_MBUF_PKTLEN(om);
            static uint8_t rxbuf[NBP_MAX_PAYLOAD];
            uint16_t off = 0;
            while(off < tot) {
                uint16_t n = tot - off;
                if(n > sizeof(rxbuf)) n = sizeof(rxbuf);
                ble_hs_mbuf_to_flat(om, rxbuf, n, NULL); // copies first n bytes
                bridge_emit(NBP_EVT_L2CAP_RX, rxbuf, n);
                off += n;
                if(n < tot) os_mbuf_adj(om, n); // advance for the next slice
            }
        }
        // hand a fresh SDU back and replenish credits
        struct os_mbuf* next = os_mbuf_get_pkthdr(&s_sdu_mbuf_pool, 0);
        ble_l2cap_recv_ready(event->receive.chan, next);
        return 0;
    }

    case BLE_L2CAP_EVENT_COC_TX_UNSTALLED:
        return 0;
    default:
        return 0;
    }
}

static void open_l2cap(void) {
    struct os_mbuf* sdu = os_mbuf_get_pkthdr(&s_sdu_mbuf_pool, 0);
    int rc = ble_l2cap_connect(s_conn_handle, L2CAP_PSM, L2CAP_MTU, sdu, l2cap_event, NULL);
    if(rc != 0) {
        char m[48];
        snprintf(m, sizeof(m), "l2cap connect err %d", rc);
        emit_status(m);
        uint8_t reason = (uint8_t)rc;
        bridge_emit(NBP_EVT_DISCONNECTED, &reason, 1);
    }
}

static int bridge_gap_event(struct ble_gap_event* event, void* arg) {
    switch(event->type) {
    case BLE_GAP_EVENT_DISC: {
        struct ble_hs_adv_fields fields;
        ble_hs_adv_parse_fields(&fields, event->disc.data, event->disc.length_data);
        // manufacturer data: company id 0x4C 0x00 then TLVs.
        if(fields.mfg_data && fields.mfg_data_len >= 2 && fields.mfg_data[0] == 0x4C &&
           fields.mfg_data[1] == 0x00) {
            if(matches_recovery(fields.mfg_data + 2, fields.mfg_data_len - 2)) {
                const char* nm = (const char*)fields.name;
                report_device(&event->disc, nm, fields.name_is_complete ? fields.name_len : fields.name_len);
            }
        }
        return 0;
    }
    case BLE_GAP_EVENT_CONNECT:
        if(event->connect.status == 0) {
            s_conn_handle = event->connect.conn_handle;
            emit_status("gap connected");
            open_l2cap();
        } else {
            uint8_t reason = (uint8_t)event->connect.status;
            bridge_emit(NBP_EVT_DISCONNECTED, &reason, 1);
            if(s_have_target) start_scan();
        }
        return 0;
    case BLE_GAP_EVENT_DISCONNECT: {
        s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        s_chan = NULL;
        uint8_t reason = (uint8_t)event->disconnect.reason;
        bridge_emit(NBP_EVT_DISCONNECTED, &reason, 1);
        return 0;
    }
    default:
        return 0;
    }
}

static void do_connect(const uint8_t* pl, int len) {
    if(len < 7) return;
    stop_scan();
    s_target.type = pl[0];
    for(int i = 0; i < 6; i++) s_target.val[i] = pl[6 - i]; // back to little-endian
    s_have_target = true;
    int rc = ble_gap_connect(s_own_addr_type, &s_target, 10000, NULL, bridge_gap_event, NULL);
    if(rc != 0) {
        char m[48];
        snprintf(m, sizeof(m), "connect err %d", rc);
        emit_status(m);
    }
}

static void do_l2cap_tx(const uint8_t* pl, int len) {
    if(!s_chan || len <= 0) return;
    struct os_mbuf* sdu = os_mbuf_get_pkthdr(&s_sdu_mbuf_pool, 0);
    if(!sdu) return;
    if(os_mbuf_append(sdu, pl, len) != 0) {
        os_mbuf_free_chain(sdu);
        return;
    }
    int rc = ble_l2cap_send(s_chan, sdu);
    if(rc != 0 && rc != BLE_HS_ESTALLED) {
        os_mbuf_free_chain(sdu);
    }
}

// -------------------- command dispatch --------------------
static void handle_cmd(const nbp_packet_t* pkt) {
    switch(pkt->type) {
    case NBP_CMD_PING: {
        const char* info = "NERDBRIDGE v1 nimble";
        bridge_emit(NBP_EVT_PONG, (const uint8_t*)info, strlen(info));
        break;
    }
    case NBP_CMD_SCAN_START:
        start_scan();
        break;
    case NBP_CMD_SCAN_STOP:
        stop_scan();
        break;
    case NBP_CMD_CONNECT:
        do_connect(pkt->payload, pkt->len);
        break;
    case NBP_CMD_DISCONNECT:
        if(s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
            ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        }
        s_have_target = false;
        break;
    case NBP_CMD_L2CAP_TX:
        do_l2cap_tx(pkt->payload, pkt->len);
        break;
    case NBP_CMD_RESET:
        stop_scan();
        if(s_conn_handle != BLE_HS_CONN_HANDLE_NONE)
            ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        s_have_target = false;
        break;
    default:
        break;
    }
}

// -------------------- UART RX task --------------------
static void uart_rx_task(void* arg) {
    nbp_parser_t parser;
    nbp_parser_init(&parser);
    uint8_t buf[256];
    for(;;) {
        int n = uart_read_bytes(BRIDGE_UART, buf, sizeof(buf), pdMS_TO_TICKS(20));
        for(int i = 0; i < n; i++) {
            if(nbp_parser_push(&parser, buf[i])) handle_cmd(&parser.pkt);
        }
    }
}

// -------------------- NimBLE host --------------------
static void on_sync(void) {
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &s_own_addr_type);
    emit_status("ble ready");
}
static void on_reset(int reason) {
    char m[32];
    snprintf(m, sizeof(m), "ble reset %d", reason);
    emit_status(m);
}
static void host_task(void* param) {
    nimble_port_run();
    nimble_port_freertos_deinit();
}

void app_main(void) {
    ESP_ERROR_CHECK(nvs_flash_init());

    uart_config_t uc = {
        .baud_rate = BRIDGE_UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(BRIDGE_UART, 4096, 4096, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(BRIDGE_UART, &uc));
    ESP_ERROR_CHECK(uart_set_pin(
        BRIDGE_UART, BRIDGE_UART_TX, BRIDGE_UART_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));

    s_tx_lock = xSemaphoreCreateMutex();

    int rc = os_mempool_init(&s_sdu_mempool, COC_BUF_COUNT, L2CAP_MTU, s_sdu_mem, "nerd_sdu");
    if(rc != 0) ESP_LOGE(TAG, "mempool init %d", rc);
    rc = os_mbuf_pool_init(&s_sdu_mbuf_pool, &s_sdu_mempool, L2CAP_MTU, COC_BUF_COUNT);
    if(rc != 0) ESP_LOGE(TAG, "mbuf pool init %d", rc);

    ESP_ERROR_CHECK(nimble_port_init());
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;

    xTaskCreate(uart_rx_task, "nerd_uart", 4096, NULL, 10, NULL);
    nimble_port_freertos_init(host_task);
}
