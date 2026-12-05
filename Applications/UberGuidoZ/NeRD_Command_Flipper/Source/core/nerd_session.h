// nerd_session.h - the Pair-Setup (M1..M4) + BasicConfig + NeRDCommandEACS
// state machine. Faithful port of RecoverySession.swift / RecoverySession.java.
//
// Device-independent: the transport (byte read/write over the already-open
// L2CAP channel) and the 6-digit PIN entry are supplied as callbacks, so the
// same engine runs on a host test, on the Flipper (bytes shuttled to the BLE
// bridge over UART) or anywhere else.
//
// *** This triggers "Erase All Content and Settings" on the paired target. ***
// It only works against a device already in recovery mode, and only with the
// 6-digit code that device shows on its own screen. There is no undo once the
// command is acknowledged.
#ifndef NERD_SESSION_H
#define NERD_SESSION_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    // Read exactly n bytes into buf. Return 0 on success, <0 on
    // disconnect/timeout/error.
    int (*read_exact)(void* ctx, uint8_t* buf, size_t n);
    // Write all n bytes. Return 0 on success, <0 on error.
    int (*write_all)(void* ctx, const uint8_t* buf, size_t n);
    // Prompt the operator for the 6-digit code shown on the target. Fill pin
    // as a NUL-terminated string (cap includes the NUL). Return 0 on success,
    // <0 if the operator cancelled.
    int (*get_pin)(void* ctx, char* pin, size_t cap);
    // Optional progress log (may be NULL). Strings are short + stable so a UI
    // can map them to steps.
    void (*log)(void* ctx, const char* msg);
    void* ctx;
} nerd_io_t;

typedef enum {
    NERD_RESULT_SUCCESS,
    NERD_RESULT_FAILURE,
} nerd_result_code_t;

typedef struct {
    nerd_result_code_t code;
    int eacs_sent;        // 1 if the EACS command was actually transmitted
    char message[96];     // human-readable outcome
} nerd_result_t;

// Runs the full session against an already-connected L2CAP transport (PSM
// 0x82). Blocking: it drives the exchange to a terminal result, calling the IO
// callbacks as needed. Allocates a scratch buffer internally (via malloc).
void nerd_session_run(const nerd_io_t* io, nerd_result_t* out);

#endif // NERD_SESSION_H
