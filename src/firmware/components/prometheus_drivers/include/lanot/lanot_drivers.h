/* The device drivers, as modules on the core C interface. */
#ifndef LANOT_DRIVERS_H
#define LANOT_DRIVERS_H

#include "lanot/lanot_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Registers all drivers. Call it after core_init and before the configuration is loaded. Returns the first error. */
lanot_err_t lanot_drivers_register(void);

#ifdef __cplusplus
}
#endif

#endif
