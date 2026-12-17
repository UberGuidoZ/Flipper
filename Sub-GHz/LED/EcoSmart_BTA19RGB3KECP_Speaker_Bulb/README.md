# EcoSmart BTA19RGB3KECP Color Changing Speaker Bulb remote

433.92 MHz ASK/OOK (AM650) Princeton 24-bit fixed-code captures of the RF remote that ships with the EcoSmart Color Changing Speaker Bulb, model **BTA19RGB3KECP** (Feit Electric; FCC ID SYW-BTARGB3ECP).

Photos, full notes, and the same `.sub` files: https://github.com/GarrickVance/ecosmart-speaker-bulb-remote

Tested only on BTA19RGB3KECP. It likely works for any bulb that uses this same remote, but that is not confirmed.

The bulb does not respond while it is flashing, which appears to be Bluetooth pairing mode after power-up. Wait until it settles to a steady color, then send.

| File | Button / action | Key |
|---|---|---|
| Eco_power.sub | Light On/Off | `...FF FF 55` |
| Eco_vol.sub | Audio On/Off | `...FF FF AA` |
| Eco_dimmer.sub | White Light Dimmer | `...FF FF 99` |
| Eco_cycle.sub | Color Light Cycling | `...FF FF 66` |
| Eco_solid.sub | Color Light Solid | `...FF FF CC` |

Frequency 433920000, preset `FuriHalSubGhzPresetOok650Async`, TE ~401–402, Guard_time 30.
