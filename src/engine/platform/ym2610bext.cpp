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

#include "ym2610bext.h"
#include <math.h>

DivDispatchOscBuffer* DivPlatformYM2610BExt::getOscBuffer(int ch) {
  if (ch>=(extChanOffs+4)) return oscBuf[ch-3];
  if (ch<(extChanOffs+1)) return oscBuf[ch];
  return NULL;
}

int DivPlatformYM2610BExt::mapVelocity(int ch, float vel) {
  if (ch>=extChanOffs+4) return DivPlatformOPN::mapVelocity(ch-3,vel);
  if (ch>=extChanOffs) return DivPlatformOPN::mapVelocity(extChanOffs,vel);
  return DivPlatformOPN::mapVelocity(ch,vel);
}

unsigned int DivPlatformYM2610BExt::getMaxFreq(int ch) {
  if (ch>5) return DivPlatformYM2610B::getMaxFreq(ch-3);
  return 0x3fff;
}


int DivPlatformYM2610BExt::init(DivEngine* parent, int channels, int sugRate, const DivConfig& flags) {
  DivPlatformYM2610B::init(parent,channels,sugRate,flags);
  for (int i=0; i<4; i++) {
    isOpMuted[i]=false;
  }
  extSys=true;

  reset();
  return 20;
}

void DivPlatformYM2610BExt::quit() {
  DivPlatformYM2610B::quit();
}

DivPlatformYM2610BExt::~DivPlatformYM2610BExt() {
}
