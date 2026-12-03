/* ft_host.c - the host reference entry for the freestanding runtime's own scenario.
 *
 * The host build compiles the same product, emulated platform, entry and support sources to
 * provide an independent reference transcript and LCD frame.  It uses the platform's libm
 * for pow (ft_math.c is not linked) so the pow table digests are a genuine comparison.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include "ft_support.h"

int main(void) {
    return ft_main();
}
