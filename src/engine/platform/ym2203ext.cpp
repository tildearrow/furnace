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

#include "ym2203ext.h"
#include "../engine.h"

#define CHIP_FREQBASE fmFreqBase
#define CHIP_DIVIDER fmDivBase

DivDispatchOscBuffer* DivPlatformYM2203Ext::getOscBuffer(int ch) {
  if (ch>=6) return oscBuf[ch-3];
  if (ch<3) return oscBuf[ch];
  return NULL;
}

int DivPlatformYM2203Ext::mapVelocity(int ch, float vel) {
  if (ch>=extChanOffs+4) return DivPlatformOPN::mapVelocity(ch-3,vel);
  if (ch>=extChanOffs) return DivPlatformOPN::mapVelocity(extChanOffs,vel);
  return DivPlatformOPN::mapVelocity(ch,vel);
}

unsigned int DivPlatformYM2203Ext::getMaxFreq(int ch) {
  if (ch>5) return DivPlatformYM2203::getMaxFreq(ch-3);
  return 0x3fff;
}


int DivPlatformYM2203Ext::init(DivEngine* parent, int channels, int sugRate, const DivConfig& flags) {
  DivPlatformYM2203::init(parent,channels,sugRate,flags);
  for (int i=0; i<4; i++) {
    isOpMuted[i]=false;
  }
  extSys=true;

  reset();
  return 3+2+4+isCSM; // 3xPSG + 2xFM + 4xOP + optional CSM
}

void DivPlatformYM2203Ext::quit() {
  DivPlatformYM2203::quit();
}

void DivPlatformYM2203Ext::setCSM(bool isCSM) {
  this->isCSM=isCSM?1:0;
  if (isCSM) {
    csmChan=3;
  } else {
    csmChan=6;
  }
}

DivPlatformYM2203Ext::~DivPlatformYM2203Ext() {
}
