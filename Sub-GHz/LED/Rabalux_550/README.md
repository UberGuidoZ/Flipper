# Rabalux 550 lamp remote

All 21 buttons of the Rabalux 550 remote, which comes with lamps such as the Rabalux Jocker 76023.

Signals captured by: [orbman7](https://github.com/orbman7)

![Remote](remote.jpg)

433.92 MHz, AM650, Princeton 24-bit, fixed code: a 16-bit address (`02B3`) and the button number.

| | Left | Middle | Right |
| --- | --- | --- | --- |
| Row 1 | `01` On | `02` Music | `03` Off |
| Row 2 | `04` Dim - | `05` Mode + | `06` Dim + |
| Row 3 | `07` Speed + | `08` Auto | `09` Speed - |
| Row 4 | `0A` Pink | `0B` Mode - | `0C` Purple |
| Row 5 | `0D` Red | `0E` Green | `0F` Dark blue |
| Row 6 | `10` Orange | `11` Light green | `12` Blue |
| Row 7 | `13` White | `14` Yellow | `15` Light blue |

All buttons were tested with a Jocker 76023 lamp. It ignores the address and needs no pairing, so these files may also work with other lamps that use this remote.

Flipper app with all the buttons on one screen, and protocol notes: [orbman7/rabalux-550](https://github.com/orbman7/rabalux-550)
