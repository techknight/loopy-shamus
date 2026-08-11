//
// Copyright(C) 2026 Derek Quenneville
//
// You can redistribute and/or modify this program under the terms of the
// GNU General Public License version 2 as published by the Free Software
// Foundation, or any later version. This program is distributed WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
// FITNESS FOR A PARTICULAR PURPOSE.
//
//
// Battery-backed save RAM access for the Casio Loopy build of Sopwith.
//

#ifndef __LP_SAVE_H__
#define __LP_SAVE_H__

#include <stdbool.h>
#include <stdint.h>

// Fixed offsets within SRAM for each saved block.
#define LP_SAVE_OFF_CONFIG   0x0000
#define LP_SAVE_OFF_HISCORES 0x0100

// Reads a previously saved block. Returns false (leaving dst untouched) if no
// block of exactly this length has been written at this offset.
bool LP_SaveRead(uint32_t offset, void *dst, uint16_t len);

void LP_SaveWrite(uint32_t offset, const void *src, uint16_t len);

#endif
