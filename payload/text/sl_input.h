/* sl_input.h -- Silver Lantern button input on the EOS 30D (fw 1.0.6), flasher dialog context.
 *
 * Source of events: the flasher's MPU dispatcher (0x8B99B8) passes every MPU message whose class
 * byte is 0xA0..0xBF to one key callback, cb(code, param, 0), stored at 0x4534. On the error
 * path Canon registers 0x805D7C there, which only posts message 7 to its message task. That task
 * (0x806420) relays exactly three codes to the GUI, and these are the codes decoded here:
 *
 *   0xA9, 0xAA  dials. param is a signed 8-bit detent count: param > 0x7F gives 256-param GUI
 *               events 0x80B ("previous"), else param events 0x80D ("next").  -> UP / DOWN
 *   0xA6        GUI event 0x812, the event Canon's popup widgets treat as confirm. -> SET
 *
 * MENU is not relayed by Canon here and its code is not in the flasher: SL_KEY_MENU is left
 * unassigned until the key log on hardware shows it (docs/SL_INPUT.md).
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_INPUT_H
#define SL_INPUT_H

#define SL_KEY_SET   0xA6
#define SL_KEY_DIAL1 0xA9   /* which of 0xA9/0xAA is the Quick Control Dial is unverified;  */
#define SL_KEY_DIAL2 0xAA   /* Canon handles both alike, so both navigate                    */
#ifndef SL_KEY_MENU
#define SL_KEY_MENU  (-1)   /* unassigned: no MPU code is negative, so MENU maps to nothing */
#endif

/* Decode one MPU key message into SL_BTN_* events (sl_menu.h), calling sl_input_event() once
 * per event, in order. Mirrors Canon's relay at 0x806420 for the dials and SET. Portable. */
void sl_input_key(int code, int param);

/* Implemented by the client: one decoded button event. */
void sl_input_event(int btn);

/* The key callback installed in place of Canon's 0x805D7C (by tools/sl_input_fir.py). It
 * forwards to Canon's callback unchanged, decodes, then asks the GUI to redraw the dialog. */
void sl_key(int code, int param, int zero);

/* Set by sl_key: the last raw message (code << 8 | param) and the number of messages seen. */
extern unsigned sl_input_raw, sl_input_msgs;

#endif
