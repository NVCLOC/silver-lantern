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
#define SL_KEY_DIAL1 0xA9   /* not seen on hardware: the Main Dial sent nothing in this mode */
#define SL_KEY_DIAL2 0xAA   /* the Quick Control Dial (hardware, 2026-11-30): CW 01, CCW FF  */
#ifndef SL_KEY_MENU
#define SL_KEY_MENU  (-1)   /* unassigned: no MPU code is negative, so MENU maps to nothing */
#endif

/* Decode one MPU key message into SL_BTN_* events (sl_menu.h), calling sl_input_event() once
 * per event, in order. Mirrors Canon's relay at 0x806420 for the dials and SET. Portable. */
void sl_input_key(int code, int param);

/* Implemented by the client: one decoded button event. */
void sl_input_event(int btn);

/* Runs in Canon's message task (0x806210), never in the SIO3 interrupt that calls the MPU key
 * callback. Canon's callback 0x805D7C stays installed and posts every key message as {7, code,
 * param}. tools/sl_input_fir.py points the task's case-7 jump-table word (0x806280) at sl_msg7,
 * which calls sl_msg(msg) and then continues into Canon's case 7 (0x806420). sl_msg records the
 * message, decodes it, and asks the GUI to redraw the dialog. */
void sl_msg(const int *msg);
void sl_msg7(void);

/* Set by sl_msg: the last raw message (code << 8 | param) and the number of messages seen. */
extern unsigned sl_input_raw, sl_input_msgs;

#endif
