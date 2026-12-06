// nerd_core_unity.c - unity include of the portable core.
//
// The Flipper fbt build only compiles sources inside this app directory (it
// globs them from a VariantDir of this folder and cannot reach ../core). This
// single translation unit pulls the shared core in so it compiles with the FAP
// without moving or duplicating the files. The same core still builds normally
// for the host tests (Source/test) and the ESP32 bridge (Source/bridge).
//
// NERD_PLATFORM_FLIPPER selects furi_hal_random for the RNG inside nerd_crypto.c.
#define NERD_PLATFORM_FLIPPER 1
#include "../core/nerd_crypto.c"
#include "../core/nerd_hex.c"
#include "../core/nerd_frame.c"
#include "../core/nerd_tlv8.c"
#include "../core/nerd_opack.c"
#include "../core/nerd_bn.c"
#include "../core/nerd_srp.c"
#include "../core/nerd_session.c"
