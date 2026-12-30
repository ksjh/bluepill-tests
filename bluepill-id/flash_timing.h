// SPDX-License-Identifier: GPL-3.0-or-later
//
// Does the flash really wait? ST's flash does. Many clones ignore this setting.
#ifndef FLASH_TIMING_H
#define FLASH_TIMING_H

#include <stdint.h>

// CPU cycles for a fixed number of reads from the first 16 KiB of the flash. Only
// for clocks up to 24 MHz: above, 0 wait states are too few for ST's flash.
uint32_t time_flash_reads(uint32_t wait_states);

#endif
