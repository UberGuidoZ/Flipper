# NeRD EACS BLE bridge - ESP32-S3-WROOM

Setup notes for running the reference BLE-L2CAP <-> UART bridge (`Source/bridge/`) on an ESP32-S3-WROOM-1 dev board. The bridge does the radio; the Flipper runs all the NeRD / crypto logic. For the full UART packet contract see [UART_PROTOCOL.md](UART_PROTOCOL.md); for the Flipper-side pins see [WIRING.md](WIRING.md).

## Why the S3

The bridge needs BLE **central** + **L2CAP CoC**, which the Flipper's own radio can't do. The ESP32-S3 has BLE 5.0 (LE) and runs NimBLE, so it covers it. (The ESP32-S2 has no Bluetooth and will not work.) Any WROOM-1 variant is fine, including the octal-PSRAM N16R8 - the UART pins below avoid the PSRAM pins.

## Wiring (Flipper <-> S3)

Both sides are 3.3V, so wire directly - no level shifter.

| Flipper pin      | direction | ESP32-S3 WROOM-1 |
|------------------|-----------|------------------|
| 13 (USART TX)    |    ->     | GPIO16 (bridge RX) |
| 14 (USART RX)    |    <-     | GPIO17 (bridge TX) |
| 18 (GND)         |   ---     | GND              |

- UART is **115200 8N1**, no flow control.
- Power, flash and view logs over the board's USB-UART port (one cable does all
  three). The Flipper link is a separate UART (UART1 on GPIO16/17), so it never
  conflicts with the console.
- These pins match the defaults in `Source/bridge/main/nerd_bridge.c`
  (`BRIDGE_UART_RX 16`, `BRIDGE_UART_TX 17`).

## Build and flash

Requires ESP-IDF v5.x.

```bash
cd Source/bridge
idf.py set-target esp32s3
idf.py build flash monitor
```

NimBLE and L2CAP CoC are already enabled in `sdkconfig.defaults`.

## First smoke test (no BLE yet)

1. Wire the three lines above and power the S3.
2. Launch the NeRD EACS app on the Flipper and go to the Scan screen.
3. The app sends a ping; you should see **"bridge online"** in the Flipper log.

That confirms the UART link before any radio is involved. If it does not appear, it is almost always TX/RX swapped (Flipper 13 must reach S3 GPIO16, and Flipper 14 must reach S3 GPIO17), or a baud mismatch.

## Changing pins

If you need different GPIOs, edit `BRIDGE_UART_RX` / `BRIDGE_UART_TX` in
`Source/bridge/main/nerd_bridge.c`. On the S3, avoid:

- Strapping pins: **0, 45, 46**
- Native USB: **19, 20** (D- / D+)
- Octal-PSRAM / octal-flash modules: **35, 36, 37**

Safe general-purpose choices include 4, 5, 6, 7, 15, 16, 17, 18.