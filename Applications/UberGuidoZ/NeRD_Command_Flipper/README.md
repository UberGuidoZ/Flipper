# Flipper NeRD EACS

A Flipper Zero port of [`sophada/NeRDCommandEACS`](https://github.com/sophada/NeRDCommandEACS): the recovery-mode tool that pairs with an Apple device in recovery over BLE L2CAP (SRP-6a Pair-Setup with the on-screen 6-digit code), then issues the `NeRDCommandEACS` event to trigger **Erase All Content and Settings**.

Check out further documentation: [UART Protocol](https://github.com/UberGuidoZ/Flipper/blob/main/Applications/UberGuidoZ/NeRD_Command_Flipper/Documentation/UART_PROTOCOL.md), [GPIO Wiring](https://github.com/UberGuidoZ/Flipper/blob/main/Applications/UberGuidoZ/NeRD_Command_Flipper/Documentation/WIRING.md), and [ESP32-S3 Bridge Setup](https://github.com/UberGuidoZ/Flipper/blob/main/Applications/UberGuidoZ/NeRD_Command_Flipper/Documentation/WROOM_ESP32-S3.md)

> ⚠️ **This erases the target device.** It only works against a device already
> in recovery mode, and only with the 6-digit code that device displays on its
> own screen - there is no bypass of that code and no Activation Lock bypass.
> There is no undo once the command is acknowledged. Use it only on devices you
> own or are authorized to wipe. The app opens with a confirmation screen, keeps
> the original's "command already sent - do not retry" safety, and validates the
> target's config before sending.

## Why it's split across two chips

The Flipper's built-in radio (STM32WB55, ST "light" BLE stack) does **not** do the BLE **central** role or **L2CAP CoC** that this protocol needs. Stock Flipper BLE only advertises as a peripheral. So the design puts the radio on an external BLE module and the brains on the Flipper:

```
  ┌─────────────────────────┐        UART 115200           ┌─────────────────────────┐
  │        Flipper Zero      │  (NBP packet protocol)      │   BLE bridge module     │
  │  NeRD EACS FAP           │ <────────────────────────>  │  (ESP32 / NimBLE, etc.) │
  │                          │                             │                         │
  │  • UI (scan/PIN/result)  │  CMD_L2CAP_TX  ─────────▶  │  • scan recovery adv.   │
  │  • nerd-core:            │  EVT_L2CAP_RX  ◀─────────  │  • connect + L2CAP 0x82 │
  │    SRP-6a / OPACK / TLV8 │                             │  • shuttle raw bytes    │
  │    ChaCha20-Poly1305     │                             │                         │
  │    Pair-Setup M1..M4     │                             │   (no crypto, no NeRD)  │
  │    + EACS state machine  │                             │                         │
  └─────────────────────────┘                              └─────────────────────────┘
```

All NeRD/crypto logic lives on the Flipper in portable C (`Source/core/`). The bridge is a transparent BLE-L2CAP↔UART relay - it does the radio and nothing else.

## Layout

```
Documentation/          UART_PROTOCOL.md, WIRING.md
Release/                built .fap / release assets
Screenshots/            app screenshots
Source/
  core/                 portable, device-independent protocol + crypto (host-testable)
    nerd_crypto.*       SHA-512, HKDF-SHA512, ChaCha20-Poly1305 (mbedTLS adapter)
    nerd_srp.*          SRP-6a client (RFC 5054 3072-bit, g=5, H=SHA-512)
    nerd_opack.*        OPACK encoder + no-heap recursive parser (with UID interning)
    nerd_tlv8.*         Pair-Setup TLV8 (255-byte fragmentation)
    nerd_frame.*        4-byte frame header
    nerd_session.*      M1..M4 + _bsCf + NeRDCommandEACS state machine (injected IO)
    nerd_bridge_proto.h NBP UART packet protocol (shared with the bridge)
  flipper/              the FAP (scene manager, UART worker, session thread)
  bridge/               reference ESP32 (NimBLE) BLE↔UART bridge  ← connectivity seam
  test/                 host self-test (byte-exact vectors + full loopback)
```

## Verification status

The core is proven against the original repo's own `--selftest` vectors, plus a full in-process loopback of the whole session. Run it on any Linux host with mbedTLS:

```bash
sudo apt-get install -y libmbedtls-dev
cd Source/test && make run
```

- `test_vectors` - OPACK round-trip, TLV8 fragmentation, **SRP-6a 3072-bit
  vector matching the original's A/M1/M2/S_hash byte-for-byte**, ChaCha20-Poly1305
  seal/open + tamper, HKDF, nonce carry, NBP framing + CRC.
- `test_session` - drives `nerd_session.c` end-to-end against a mock "device"
  that plays the server side (SRP M1..M4 verified, encrypted `_bsCf`, EACS
  success).

This is the part most likely to be subtly wrong in a port, so it's the part that's pinned down with tests before any hardware is involved.

## Build

### Flipper app (FAP)

Uses [`ufbt`](https://github.com/flipperdevices/flipperzero-ufbt):

```bash
python3 -m pip install --upgrade ufbt
cd Source/flipper
ufbt            # build
ufbt launch     # build, upload to a connected Flipper, and run
```

The FAP compiles the `core/` sources directly (see `application.fam`). It uses mbedTLS from the Flipper firmware for SHA-512 / HKDF / ChaCha20-Poly1305 / bignum.

> **SDK drift:** `furi_hal_serial_*`, the GUI modules and `furi_thread_*` are
> stable but do shift occasionally between firmware releases. If `ufbt` flags a
> renamed call (most likely in `nerd_eacs_uart.c`), it's a mechanical fix - the
> structure doesn't change. Built against the current OFW API set.

### BLE bridge (your side)

The `Source/bridge/` ESP32 reference is **ESP-IDF v5.x**:

```bash
cd Source/bridge
idf.py set-target esp32s3   # or esp32 / esp32c3 - any part with BLE
idf.py build flash monitor
```

It implements the full NBP contract and the NimBLE scan/connect/L2CAP flow. It's the integration seam you own - swap pins in `main/nerd_bridge.c`, or replace the whole thing with any module that speaks NBP (see `Documentation/UART_PROTOCOL.md`).

## Flow on the Flipper

1. Confirmation screen (this erases the target).
2. Scan - pick the recovery device from the live list.
3. Connect + L2CAP PSM 0x82 (handled by the bridge).
4. Pair-Setup M1..M4; enter the 6-digit code shown on the target.
5. Stream up → `_bsCf` config check → `NeRDCommandEACS` → wait for device ack.
6. Result screen.

> **Expect a short pause after entering the code.** The SRP step runs three
> 3072-bit modular exponentiations in software on the 64 MHz MCU, so pairing
> takes a few seconds of "computing" before it continues. That is normal, not
> a hang.

## Attribution

Protocol, constants and message layout ported from `sophada/NeRDCommandEACS` (Swift), itself a port of the Android `stpEACS` app.

This repo re-implements that stack in portable C and splits the transport across the Flipper + an external BLE module.