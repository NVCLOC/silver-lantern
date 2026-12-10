/* sl_text.h -- Silver Lantern text output on the EOS 30D LCD (fw 1.0.6).
 *
 * Text is drawn by Canon's own 1.0.6 updater GUI ("flasher"), from inside the draw callback
 * of its 560x200 dialog box. The flasher calls sl_draw() whenever the box is (re)drawn;
 * sl_draw() clears the box, then calls sl_text_render(), which the client implements and
 * which composes its text at run time and draws it with sl_text_line().
 * See docs/SL_TEXT.md. GPLv2. Part of Silver Lantern.
 */
#ifndef SL_TEXT_H
#define SL_TEXT_H

#define SL_TEXT_LINES 3   /* line slots in the box, 50 px apart (Canon's layout)           */
#define SL_TEXT_COLS  23  /* chars per line: 22 px font cells, as Canon's longest line here */

/* Draw `s` on line slot 0..2. Longer text is cut to SL_TEXT_COLS; bytes outside printable
 * ASCII become '?'. Only valid while sl_text_render() runs (Canon's GUI task, box drawing). */
void sl_text_line(int line, const char *s);

/* Small formatters for building lines in a caller buffer. Each returns the new end and
 * NUL-terminates. The caller sizes the buffer; SL_TEXT_COLS + 1 covers a line only when the
 * formatters are not chained with wider literals (sl_hex writes up to `digits` + 3 bytes). */
char *sl_str(char *p, const char *s);
char *sl_hex(char *p, unsigned v, int digits);

/* Implemented by the client. (x, y, w, h) is the area Canon asked to redraw, relative to the
 * box: (0, 0, 560, 200) for a full draw. */
void sl_text_render(int x, int y, int w, int h);

#endif
