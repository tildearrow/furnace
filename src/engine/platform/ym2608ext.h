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

#ifndef _YM2608EXT_H
#define _YM2608EXT_H

#include "../dispatch.h"

#include "ym2608.h"

class DivPlatformYM2608Ext: public DivPlatformYM2608 {
  friend void putDispatchChip(void*,int);
  inline void commitStateExt(int ch, DivInstrument* ins);
  public:
    int dispatch(DivCommand c);
    DivDispatchOscBuffer* getOscBuffer(int chan);
    int mapVelocity(int ch, float vel);
    void reset();
    void forceIns();
    void tick(bool sysTick=true);
    void muteChannel(int ch, bool mute);
    void notifyInsChange(int ins);
    void notifyInsDeletion(void* ins);
    unsigned int getMaxFreq(int ch);
    int init(DivEngine* parent, int channels, int sugRate, const DivConfig& flags);
    void quit();
    DivPlatformYM2608Ext():
      DivPlatformYM2608(
        {
          {OPN_CH_FM,      0},
          {OPN_CH_FM,      1},
          {OPN_CH_EXTCH,   0},
          {OPN_CH_EXTCH,   1},
          {OPN_CH_EXTCH,   2},
          {OPN_CH_EXTCH,   3},
          {OPN_CH_CSM,     0},
          {OPN_CH_FM,      3},
          {OPN_CH_FM,      4},
          {OPN_CH_FM,      5},
          {OPN_CH_PSG,     0},
          {OPN_CH_PSG,     1},
          {OPN_CH_PSG,     2},
          {OPN_CH_ADPCM_A, 0},
          {OPN_CH_ADPCM_A, 1},
          {OPN_CH_ADPCM_A, 2},
          {OPN_CH_ADPCM_A, 3},
          {OPN_CH_ADPCM_A, 4},
          {OPN_CH_ADPCM_A, 5},
          {OPN_CH_ADPCM_B, 0}
        }
      ) {}
    ~DivPlatformYM2608Ext();
};

#endif
