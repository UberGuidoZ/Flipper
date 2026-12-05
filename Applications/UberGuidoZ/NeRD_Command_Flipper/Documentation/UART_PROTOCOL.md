# Flipper ↔ BLE bridge UART protocol (NBP)

This is the contract between the Flipper app (brains) and your BLE module (radio). The authoritative definition - including the incremental parser and CRC - is the shared header [`core/nerd_bridge_proto.h`](../core/nerd_bridge_proto.h), compiled into **both** sides. If you change one, change the header.

The Flipper runs the entire NeRD / SRP-6a / OPACK / ChaCha20-Poly1305 stack. The bridge never inspects that payload - it only moves bytes and manages the radio.

## Link

- UART, **115200 8N1**, no flow control.
- Default pins: Flipper USART1 - pin **13 = TX**, pin **14 = RX**, pin **18 = GND**.
  (See [WIRING.md](WIRING.md).)

## Packet framing

```
0xA5 0x5A    magic
type         1 byte
len          2 bytes, little-endian   (payload length, 0..2048)
payload      len bytes
crc8         1 byte  (poly 0x07, init 0x00, over type + len + payload)
```

Receivers resync by scanning for the magic; packets failing CRC are dropped.

## Flipper → bridge (commands, type < 0x80)

| type | name            | payload                                   |
|------|-----------------|-------------------------------------------|
| 0x01 | `CMD_PING`      | -                                         |
| 0x02 | `CMD_SCAN_START`| -                                         |
| 0x03 | `CMD_SCAN_STOP` | -                                         |
| 0x04 | `CMD_CONNECT`   | `[addr_type:1][addr:6 MSB-first]`         |
| 0x05 | `CMD_DISCONNECT`| -                                         |
| 0x06 | `CMD_L2CAP_TX`  | raw L2CAP bytes to write to the device    |
| 0x07 | `CMD_RESET`     | -                                         |

## Bridge → Flipper (events, type ≥ 0x80)

| type | name               | payload                                             |
|------|--------------------|-----------------------------------------------------|
| 0x81 | `EVT_PONG`         | ascii info string                                   |
| 0x82 | `EVT_DEVICE`       | `[addr_type:1][addr:6 MSB][rssi:int8][nlen:1][name]`|
| 0x83 | `EVT_CONNECTED`    | - (GAP connected **and** L2CAP PSM 0x82 open)       |
| 0x84 | `EVT_DISCONNECTED` | `[reason:1]`                                        |
| 0x85 | `EVT_L2CAP_RX`     | raw L2CAP bytes received from the device            |
| 0x86 | `EVT_STATUS`       | ascii status line (shown in the Flipper log)        |
| 0x87 | `EVT_ERROR`        | `[code:1]` + ascii                                  |

The `addr` in `EVT_DEVICE` is echoed verbatim in `CMD_CONNECT`, so the Flipper
never needs to understand address formats.

## What the bridge must do

1. **Scan.** On `CMD_SCAN_START`, scan (active) and, for each advertiser whose
   Apple manufacturer data (company id `0x4C 0x00`) contains a recovery TLV,
   emit `EVT_DEVICE`. The match, mirrored from the original tool: walk the TLVs
   after the company id - `type, len, len·bytes` - and match **`type == 0x0F`
   and the 2nd content byte `== 0x25`**. (See `matches_recovery()` in the
   reference bridge.) De-duping is optional; the Flipper de-dupes by address.
2. **Connect + L2CAP.** On `CMD_CONNECT`, stop scanning, GAP-connect, then open
   an L2CAP connection-oriented channel on **PSM 0x82**. Emit `EVT_CONNECTED`
   only once the channel is open and ready.
3. **Shuttle bytes.** `CMD_L2CAP_TX` payload → channel. Channel RX → one or more
   `EVT_L2CAP_RX`. Byte order and boundaries don't matter: the Flipper reorders
   nothing and reassembles by byte count, exactly like the original's
   `L2CAPStream`. Return credits after each receive.
4. **Teardown.** On `CMD_DISCONNECT`/`CMD_RESET`, drop the link; emit
   `EVT_DISCONNECTED`.

That's the whole job. Anything that speaks this protocol and does those four things works - ESP32, nRF, a USB dongle behind a host, whatever you wire up.
