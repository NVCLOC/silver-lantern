#ifndef SL_OFFLINE_DEVELOP_H
#define SL_OFFLINE_DEVELOP_H

#include "ui.h"
#include "sl_runtime.h"

/* One UI and one headless runtime on the same serialized event loop. The
 * integrator supplies an already selected original and an exclusive output name. */
typedef struct {
    Ui *ui;
    sl_runtime_t *runtime;
    char original[SL_RT_NAME_MAX], output[SL_RT_NAME_MAX];
    uint32_t ticket;
    int job_id;
    sl_status_t status;
    bool cancel;
} UiDevelop;

sl_status_t ui_develop_bind(UiDevelop *, Ui *, sl_runtime_t *, const char *, const char *);
void ui_develop_key(UiDevelop *, uint32_t, UiKey);
/* Called by the owner only during idle time. Revoked jobs are reaped even when ticket is zero. */
void ui_develop_step(UiDevelop *, uint32_t);

#endif
