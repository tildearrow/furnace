/**
 * Furnace Tracker - multi-system chiptune tracker
 * Copyright (C) 2021-2026 tildearrow and contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include "genesisext.h"
#include "../engine.h"
#include "../../ta-log.h"
#include <math.h>

#define CHIP_FREQBASE fmFreqBase
#define CHIP_DIVIDER fmDivBase

#define IS_REALLY_MUTED(x) (isMuted[x] && (x<5 || !softPCM || (isMuted[5] && isMuted[6])))

DivDispatchOscBuffer* DivPlatformGenesisExt::getOscBuffer(int ch) {
  if (ch>=6) return oscBuf[ch-3];
  if (ch<3) return oscBuf[ch];
  return NULL;
}

int DivPlatformGenesisExt::mapVelocity(int ch, float vel) {
  if (ch>=extChanOffs+4) return DivPlatformGenesis::mapVelocity(ch-3,vel);
  if (ch>=extChanOffs) return DivPlatformGenesis::mapVelocity(extChanOffs,vel);
  return DivPlatformGenesis::mapVelocity(ch,vel);
}

unsigned int DivPlatformGenesisExt::getMaxFreq(int ch) {
  if (ch>5) return DivPlatformGenesis::getMaxFreq(ch-3);
  return 0x3fff;
}

int DivPlatformGenesisExt::getPortaFloor(int ch) {
  return (ch>8)?72:60;
}

void DivPlatformGenesisExt::setCSMChannel(unsigned char ch) {
  csmChan=ch;
}

DivPlatformGenesisExt::~DivPlatformGenesisExt() {
}
