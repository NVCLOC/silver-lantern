/* platform_host.h — host-side test doubles for the platform contract.
 * GPLv2. Part of Silver Lantern. */
#ifndef SL_PLATFORM_HOST_H
#define SL_PLATFORM_HOST_H

#include "platform.h"

void platform_host_reset(void);
void platform_host_set_input_queue(const InputEvent *q, int n);
void platform_host_set_exposure(const ExposureInfo *e);
void platform_host_set_free_ram(size_t bytes);

#endif /* SL_PLATFORM_HOST_H */