/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "sdkconfig.h"

/* PM options describe the parent RTOS. Its ISR hooks must not run on the
 * bare-metal subcore, which has no FreeRTOS scheduler or per-core PM state.
 */
#undef CONFIG_PM_ENABLE
#undef CONFIG_PM_TRACE
#include "vectors.S"
