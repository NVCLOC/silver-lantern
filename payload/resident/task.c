/* task.c — resident payload task (minimal: LED heartbeat only).
 * No photography features. No framebuffer writes. GPLv2. */
#include "rom30d.h"

#define msleep(ms) ((int (*)(int))ROM_msleep)(ms)

static void lamp(int on) { uint32_t v = MEM(LED_CF); MEM(LED_CF) = on ? (v | 2) : (v & ~2u); }

void sl_task(void *arg) {
    (void)arg;
    for (;;) {
        lamp(1); msleep(200); lamp(0); msleep(800);
    }
}