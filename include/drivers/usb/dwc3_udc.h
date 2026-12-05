/**
 * Punch BOOT
 *
 * Copyright (C) 2023 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef INCLUDE_DRIVERS_USB_DWC3_UDC_H
#define INCLUDE_DRIVERS_USB_DWC3_UDC_H

#include <stdint.h>

int imx_dwc3_udc_init(uintptr_t base);

#endif // INCLUDE_DRIVERS_USB_DWC3_UDC_H
