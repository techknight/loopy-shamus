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
// Battery-backed save RAM access (first written for loopy-sopwith).
//

#ifndef __LP_SAVE_H__
#define __LP_SAVE_H__

#include <stdbool.h>
#include <stdint.h>

// Fixed offsets within the 8 KB of SRAM for each saved block.
//
// The high score takes the last 16 bytes: a block's header (magic and
// length, 8 bytes with the struct's padding) and its 8-byte payload. Everything below it is the profile builds' log
// (lp_proflog.c), which ends at LP_SAVE_LOG_END so that neither can touch
// the other.
#define LP_SAVE_OFF_HIGH  0x1FF0
#define LP_SAVE_LOG_END   LP_SAVE_OFF_HIGH

// Reads a previously saved block. Returns false (leaving dst untouched) if no
// block of exactly this length has been written at this offset.
bool LP_SaveRead(uint32_t offset, void *dst, uint16_t len);

void LP_SaveWrite(uint32_t offset, const void *src, uint16_t len);

#endif
