# Wiring: Flipper ↔ BLE module

The Flipper talks to the bridge over USART1 on the top GPIO header.

| Signal        | Flipper pin | Notes                                  |
|---------------|-------------|----------------------------------------|
| UART TX       | **13** (TX) | → module RX                            |
| UART RX       | **14** (RX) | ← module TX                            |
| GND           | **18** (GND)| common ground (required)               |
| 3V3 out       | **9**       | powers a 3.3V module (≤ ~? check load) |

Cross TX↔RX: Flipper **TX (13)** goes to the module **RX**; Flipper **RX (14)** to the module **TX**. Share ground. Both sides at **115200 8N1**.

## ESP32 reference bridge pins

In [`bridge/main/nerd_bridge.c`](../bridge/main/nerd_bridge.c):

```
#define BRIDGE_UART_TX 17   // -> Flipper pin 14 (RX)
#define BRIDGE_UART_RX 16   // <- Flipper pin 13 (TX)
```

So: Flipper 13 → ESP 16, Flipper 14 ← ESP 17, GND ↔ GND. Change the ESP pins to suit your board (avoid strapping/flash pins). On an ESP32-S3 dev board you can also power it from its own USB and just share GND + the two data lines with the Flipper.

## Power

- A 3.3V module can run off Flipper pin 9 (3V3) if its draw is modest; BLE TX
  bursts are spiky, so if scanning/connecting is flaky, power the module
  separately and keep only GND + the two UART lines shared.
- 5V is available on pin 1 if your module needs it, but level-shift the UART if
  the module is 5V I/O (the Flipper GPIO is **3.3V tolerant only**).

## Sanity check

With the module powered and wired, launch the app. The Scan screen sends `CMD_PING`; the bridge should answer `EVT_PONG` and the log shows **"bridge online"**. If it never appears, check TX/RX aren't swapped and both ends are at 115200.