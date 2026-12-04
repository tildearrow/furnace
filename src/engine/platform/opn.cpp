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

#include "fmshared_OPN.h"

void DivPlatformOPN::setCombo(unsigned char combo) {
  useCombo=combo;
}

unsigned int DivPlatformOPN::getMaxFreq(int ch) {
  switch (chTypes[ch]) {
    case OPN_CH_FM:
    case OPN_CH_EXTCH:
      return 0x3fff;
    case OPN_CH_PSG:
      return 0xfff;
    case OPN_CH_ADPCM_A:
      return 0;
    case OPN_CH_ADPCM_B:
      return 0xffff;
    case OPN_CH_FM_DAC:
      return 0x3ffff;
    case OPN_CH_CSM:
      return 0x3ff;
  }
  // fallback
  return 0xffff;
}

int DivPlatformOPN::mapVelocity(int ch, float vel) {
  switch (chTypes[ch]) {
    case OPN_CH_FM:
    case OPN_CH_FM_DAC:
    case OPN_CH_EXTCH:
      return DivPlatformFMBase::mapVelocity(ch,vel);
    case OPN_CH_PSG:
      return round(15.0*pow(vel,0.33));
    case OPN_CH_ADPCM_A:
      if (vel==0) return 0;
      if (vel>=1.0) return 31;
      return CLAMP(round(32.0-(56.0-log2(vel*127.0)*8.0)),0,31);
    case OPN_CH_ADPCM_B:
      return vel*255.0;
    case OPN_CH_CSM:
      return vel*127.0;
  }
  return vel*127.0;
}

float DivPlatformOPN::getGain(int ch, int vol) {
  if (vol==0) return 0;

  switch (chTypes[ch]) {
    case OPN_CH_FM:
    case OPN_CH_FM_DAC:
    case OPN_CH_EXTCH:
      return DivPlatformFMBase::getGain(ch,vol);
    case OPN_CH_PSG:
      return 1.0/pow(10.0,(float)(15-vol)*1.5/20.0);
    case OPN_CH_ADPCM_A:
      return 1.0/pow(10.0,(float)(31-vol)*0.75/20.0);
    case OPN_CH_ADPCM_B:
      return (float)vol/255.0;
    case OPN_CH_CSM:
      return 1.0;
  }
  return 1.0;
}

SharedChannel* DivPlatformOPN::getChanState(int ch) {
  switch (chTypes[ch]) {
    case OPN_CH_FM:
    case OPN_CH_FM_DAC:
      return &chan[chSubIndexes[ch]];
      break;
    case OPN_CH_EXTCH:
      return &opChan[chSubIndexes[ch]];
      break;
    case OPN_CH_PSG:
      return ay->getChanState(chSubIndexes[ch]);
      break;
    case OPN_CH_ADPCM_A:
      return &adpcmAChan[chSubIndexes[ch]];
      break;
    case OPN_CH_ADPCM_B:
      return &adpcmBChan[chSubIndexes[ch]];
      break;
    case OPN_CH_CSM:
      return &csmChanActual[chSubIndexes[ch]];
      break;
  }
  
  return NULL;
}

DivMacroInt* DivPlatformOPN::getChanMacroInt(int ch) {
  switch (chTypes[ch]) {
    case OPN_CH_FM:
    case OPN_CH_FM_DAC:
      return &chan[chSubIndexes[ch]].std;
      break;
    case OPN_CH_EXTCH:
      return &opChan[chSubIndexes[ch]].std;
      break;
    case OPN_CH_PSG:
      return ay->getChanMacroInt(chSubIndexes[ch]);
      break;
    case OPN_CH_ADPCM_A:
      return &adpcmAChan[chSubIndexes[ch]].std;
      break;
    case OPN_CH_ADPCM_B:
      return &adpcmBChan[chSubIndexes[ch]].std;
      break;
    case OPN_CH_CSM: // no panning
      return &csmChanActual[chSubIndexes[ch]].std;
      break;
  }

  return NULL;
}

unsigned short DivPlatformOPN::getPan(int ch) {
  if (isMono) return 0;

  switch (chTypes[ch]) {
    case OPN_CH_FM:
      return ((chan[chSubIndexes[ch]].pan&2)<<7)|(chan[chSubIndexes[ch]].pan&1);
      break;
    case OPN_CH_FM_DAC: // always FM 6
      return ((chan[5].pan&2)<<7)|(chan[5].pan&1);
      break;
    case OPN_CH_EXTCH: // always FM 3
      return ((chan[2].pan&2)<<7)|(chan[2].pan&1);
      break;
    case OPN_CH_PSG: // no panning
      return 0;
      break;
    case OPN_CH_ADPCM_A:
      return ((adpcmAChan[chSubIndexes[ch]].pan&2)<<7)|(adpcmAChan[chSubIndexes[ch]].pan&1);
      break;
    case OPN_CH_ADPCM_B:
      return ((adpcmBChan[chSubIndexes[ch]].pan&2)<<7)|(adpcmBChan[chSubIndexes[ch]].pan&1);
      break;
    case OPN_CH_CSM: // no panning
      return 0;
      break;
  }
  return 0;
}

bool DivPlatformOPN::keyOffAffectsArp(int ch) {
  switch (chTypes[ch]) {
    case OPN_CH_FM:
      return false;
      break;
    case OPN_CH_FM_DAC: // exclusively DAC channels
      return (chSubIndexes[ch]>5);
      break;
    case OPN_CH_EXTCH:
      return false;
      break;
    case OPN_CH_PSG:
    case OPN_CH_ADPCM_A:
    case OPN_CH_ADPCM_B:
    case OPN_CH_CSM:
      return true;
      break;
  }
  return false;
}

bool DivPlatformOPN::keyOffAffectsPorta(int ch) {
  // strange. only YM2612 implements this, and only in the secondary DAC channels.
  // this is here for compatibility I guess.
  return (chTypes[ch]==OPN_CH_FM_DAC && chSubIndexes[ch]>5);
}

void DivPlatformOPN::poke(unsigned int addr, unsigned short val) {
  immWrite(addr,val);
}

void DivPlatformOPN::poke(std::vector<DivRegWrite>& wlist) {
  for (DivRegWrite& i: wlist) immWrite(i.addr,i.val);
}