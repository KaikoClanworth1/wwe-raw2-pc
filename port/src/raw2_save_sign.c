/* raw2_save_sign - saved games from a real Xbox (and from xemu, or downloaded) load here too.
 *
 * The game signs each saved file: a 0x1C-byte header (the signature, 20 bytes, then the size and the version 0x7D6), made with
 * XCalculateSignatureBegin(0) / Update / End, "roamable": the key is the console's XboxSignatureKey mixed with the title's key
 * from default.xbe. Loading (0x0002DFD0) works the signature out again and compares it with the stored one (0x0002E169); when they
 * differ the save is "damaged" (state 4) and the game will not load it.
 *
 * XboxSignatureKey is Microsoft's, in the console's own system software, not on the disc: this port does not have it and must not
 * ship it (xboxrecomp/src/kernel: 16 zero bytes). So a save made here is signed with another key than a console's, and a
 * console's save failed here (Kaiko's Ports report 20261217-192202, 17 Dec 2026: "works in xemu but not the recomp").
 *
 * Here: when the load's check (the call that returns to 0x0002E15A) finds another signature, the stored one is handed back, so
 * the comparison passes, and the log says so. The game's own checks stay: the header's size against the file's, and the
 * version. A save signed here still loads here only; on a console or in xemu it shows as damaged (the key again).
 */
#include <stdint.h>
#include <string.h>
#include "recomp_types.h"
#include "raw2.h"

#define LOAD_CHECK_RETURN 0x0002E15Au      /* sub_0002DFD0: after the call, repe cmpsd [esp+0x34] (worked out) with [esp+0x1C] (stored) */

void XCalculateSignatureEnd_0014B645_orig(void);

/* DWORD XCalculateSignatureEnd(HANDLE, XCALCSIG_SIGNATURE *) (stdcall) */
void XCalculateSignatureEnd_0014B645(void)
{
    static int s_said;
    uint32_t back = MEM32(g_esp), out = MEM32(g_esp + 8);
    XCalculateSignatureEnd_0014B645_orig();
    if (back == LOAD_CHECK_RETURN && out) {
        uint8_t *made = (uint8_t *)XBOX_PTR(out), *stored = (uint8_t *)XBOX_PTR(out - 0x18);
        if (memcmp(made, stored, 20)) {
            memcpy(made, stored, 20);
            if (s_said++ < 20)
                raw2_log("save", "a saved file signed on another machine (a console, xemu): taken as it is");
        }
    }
}
