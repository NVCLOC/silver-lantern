/* Standalone host component. All calls run on one serialized event loop.
 * The adapter supplies a fresh nonzero ticket for each eligible window and
 * zero on revocation. It checks that ticket again at each row submission.
 * These functions neither grant a window nor dispatch/consume stock input. */
#ifndef SL_OFFLINE_UI_H
#define SL_OFFLINE_UI_H

#include <stdbool.h>
#include <stdint.h>

enum { UI_WIDTH = 320, UI_HEIGHT = 240, UI_ROW_BYTES = 160, UI_STEPS = 16 };
typedef enum { UI_HOME, UI_PAGE, UI_DETAIL, UI_LIVE_VIEW, UI_JOB } UiScreen;
typedef enum { UI_IDLE, UI_WORKING, UI_DONE, UI_ERROR } UiJob;
typedef enum { UI_REAR_CCW, UI_REAR_CW, UI_SET } UiKey;

typedef struct {
    uint32_t ticket;
    uint8_t screen, tile, row, draft, job, completed;
    uint8_t values[6][6];
    uint8_t strip[UI_STEPS];
    uint8_t dirty_first, dirty_end;  /* half-open row interval */
    bool develops_files;
} Ui;

void ui_init(Ui *ui);
void ui_window(Ui *ui, uint32_t ticket);
void ui_key(Ui *ui, uint32_t ticket, UiKey key);
/* Consume at most four samples per call. NULL or wrong size is an input error.
 * The adapter keeps one stable reference for the job and supplies idle time. */
void ui_step(Ui *ui, uint32_t ticket, const uint8_t *reference, unsigned size);
/* Report one job's progress or final status from the bound file developer. */
void ui_develop_status(Ui *ui, uint32_t ticket, UiJob job, unsigned completed);

/* Palette roles for the host preview. Integration would need an evidenced
 * mapping into the stock palette. The UI never installs a palette. */
enum { UI_BG, UI_PANEL, UI_FOCUS, UI_TEXT, UI_DIM, UI_AMBER, UI_RULE, UI_WARN, UI_OK };
typedef bool (*UiRowSink)(void *ctx, uint32_t ticket, unsigned y,
                          const uint8_t row[UI_ROW_BYTES]);
/* Low nibble is the even pixel. The sink copies a borrowed row immediately
 * inside its own valid drawing context. False aborts and retains damage.
 * force replays all rows on a compositor expose. The caller supplies a
 * dedicated 160-byte scratch row to keep it off the draw stack. Returns
 * rows accepted. The scratch row must not alias the destination or Ui. */
unsigned ui_draw(Ui *ui, uint32_t ticket, bool force, uint8_t scratch[UI_ROW_BYTES],
                 UiRowSink sink, void *ctx);

#endif
