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
#include "../engine.h"

#define CHIP_FREQBASE fmFreqBase
#define CHIP_DIVIDER fmDivBase

#define IS_REALLY_MUTED(x) isMuted[x]

double DivPlatformOPN::NOTE_ADPCMB(int note) {
  if (adpcmBChan[0].sample>=0 && adpcmBChan[0].sample<parent->song.sampleLen) {
    double off=65535.0*(double)(parent->getSample(adpcmBChan[0].sample)->centerRate)/parent->getCenterRate();
    return parent->calcBaseFreq((double)chipClock/144,off,note,false);
  }
  return 0;
}

double DivPlatformOPN::NOTE_ADPCMB2(int note) {
  adpcmBChan[0].rawFreq=note&DIV_NOTE_RAW_FLAG;
  if (adpcmBChan[0].rawFreq) {
    return note&(~DIV_NOTE_RAW_FLAG);
  }
  return NOTE_ADPCMB(note);
}

void DivPlatformOPN::tick(bool sysTick) {
  logV("DON'T CALL ME");
}

int DivPlatformOPN::dispatchFM(DivCommand c) {
  switch (c.cmd) {
    case DIV_CMD_NOTE_ON: {
      DivInstrument* ins=parent->getIns(chan[c.chan].ins,DIV_INS_FM);
      if (c.chan>=6) break;
  
      chan[c.chan].macroInit(ins);
      if (!chan[c.chan].std.vol.will) {
        chan[c.chan].outVol=chan[c.chan].vol;
      }
  
      commitState(c.chan,ins);
      chan[c.chan].insChanged=false;
  
      if (c.value!=DIV_NOTE_NULL) {
        chan[c.chan].baseFreq=NOTE_FNUM_BLOCK(c.value,11,chan[c.chan].state.block);
        chan[c.chan].rawFreq=c.value&DIV_NOTE_RAW_FLAG;
        chan[c.chan].portaPause=false;
        chan[c.chan].note=c.value;
        chan[c.chan].freqChanged=true;
      }
      chan[c.chan].keyOn=true;
      chan[c.chan].active=true;
      break;
    }
    case DIV_CMD_NOTE_OFF:
      chan[c.chan].keyOff=true;
      chan[c.chan].keyOn=false;
      chan[c.chan].active=false;
      break;
    case DIV_CMD_NOTE_OFF_ENV:
      chan[c.chan].keyOff=true;
      chan[c.chan].keyOn=false;
      chan[c.chan].active=false;
      chan[c.chan].std.release();
      break;
    case DIV_CMD_ENV_RELEASE:
      chan[c.chan].std.release();
      break;
    case DIV_CMD_VOLUME: {
      chan[c.chan].vol=c.value;
      if (!chan[c.chan].std.vol.has) {
        chan[c.chan].outVol=c.value;
      }
      if (c.chan>=6) break;
      for (int i=0; i<4; i++) {
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
        if (isMuted[c.chan] || !op.enable) {
          rWrite(baseAddr+ADDR_TL,127);
        } else {
          if (KVS(c.chan,i)) {
            rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[c.chan].outVol&0x7f,127));
          } else {
            rWrite(baseAddr+ADDR_TL,op.tl);
          }
        }
      }
      break;
    }
    case DIV_CMD_GET_VOLUME: {
      return chan[c.chan].vol;
      break;
    }
    case DIV_CMD_INSTRUMENT:
      if (chan[c.chan].ins!=c.value || c.value2==1) {
        chan[c.chan].insChanged=true;
      }
      chan[c.chan].ins=c.value;
      break;
    case DIV_CMD_PANNING: {
      if (c.chan>5) c.chan=5;
      if (c.value==0 && c.value2==0) {
        chan[c.chan].pan=3;
      } else {
        chan[c.chan].pan=(c.value2>0)|((c.value>0)<<1);
      }
      rWrite(chanOffs[c.chan]+ADDR_LRAF,(IS_REALLY_MUTED(c.chan)?0:(chan[c.chan].pan<<6))|(chan[c.chan].state.fms&7)|((chan[c.chan].state.ams&3)<<4));
      break;
    }
    case DIV_CMD_PITCH: {
      chan[c.chan].pitch=c.value;
      chan[c.chan].freqChanged=true;
      break;
    }
    case DIV_CMD_NOTE_PORTA: {
      if (parent->song.compatFlags.linearPitch) {
        // TODO: use DivPitchTable.
        int destFreq=(c.value2+chan[c.chan].sampleNoteDelta)<<7;
        bool return2=false;
        if (destFreq>chan[c.chan].baseFreq) {
          chan[c.chan].baseFreq+=c.value;
          if (chan[c.chan].baseFreq>=destFreq) {
            chan[c.chan].baseFreq=destFreq;
            return2=true;
          }
        } else {
          chan[c.chan].baseFreq-=c.value;
          if (chan[c.chan].baseFreq<=destFreq) {
            chan[c.chan].baseFreq=destFreq;
            return2=true;
          }
        }
        chan[c.chan].freqChanged=true;
        if (return2) {
          chan[c.chan].inPorta=false;
          return 2;
        }
        break;
      }
      if (c.chan==csmChan) {
        int destFreq=chan[c.chan].calcBaseFreq(c.value2);
        bool return2=false;
        if (destFreq>chan[c.chan].baseFreq) {
          chan[c.chan].baseFreq+=c.value;
          if (chan[c.chan].baseFreq>=destFreq) {
            chan[c.chan].baseFreq=destFreq;
            return2=true;
          }
        } else {
          chan[c.chan].baseFreq-=c.value;
          if (chan[c.chan].baseFreq<=destFreq) {
            chan[c.chan].baseFreq=destFreq;
            return2=true;
          }
        }
        chan[c.chan].freqChanged=true;
        if (return2) {
          chan[c.chan].inPorta=false;
          return 2;
        }
        break;
      }
      if (c.chan>=5 && chan[c.chan].dacMode) {
        int destFreq=parent->calcBaseFreq(1,1,c.value2+chan[c.chan].sampleNoteDelta,false);
        bool return2=false;
        if (destFreq>chan[c.chan].baseFreq) {
          chan[c.chan].baseFreq+=c.value*16;
          if (chan[c.chan].baseFreq>=destFreq) {
            chan[c.chan].baseFreq=destFreq;
            return2=true;
          }
        } else {
          chan[c.chan].baseFreq-=c.value*16;
          if (chan[c.chan].baseFreq<=destFreq) {
            chan[c.chan].baseFreq=destFreq;
            return2=true;
          }
        }
        chan[c.chan].freqChanged=true;
        if (return2) {
          chan[c.chan].inPorta=false;
          return 2;
        }
        break;
      }
      PLEASE_HELP_ME(chan[c.chan],chan[c.chan].state.block);
      break;
    }
    // TODO: these shouldn't be here
    case DIV_CMD_SAMPLE_MODE: {
      if (c.chan<5) c.chan=5;
      chan[c.chan].dacMode=c.value;
      rWrite(0x2b,c.value<<7);
      break;
    }
    case DIV_CMD_SAMPLE_DIR: {
      if (c.chan<5) c.chan=5;
      chan[c.chan].dacDirection=c.value;
      if (dumpWrites && !isMuted[c.chan]) addWrite(0xffff0003,chan[c.chan].dacDirection);
      break;
    }
    case DIV_CMD_SAMPLE_POS:
      if (c.chan<5) c.chan=5;
      chan[c.chan].dacPos=c.value;
      chan[c.chan].setPos=true;
      if (dumpWrites && !isMuted[c.chan]) addWrite(0xffff0005,chan[c.chan].dacPos);
      break;
    case DIV_CMD_LEGATO: {
      if (c.chan==csmChan) {
        chan[c.chan].baseFreq=chan[c.chan].calcBaseFreq(c.value);
      } else if (c.chan>=5 && chan[c.chan].dacMode) {
        chan[c.chan].baseFreq=parent->calcBaseFreq(1,1,c.value+chan[c.chan].sampleNoteDelta,false);
      } else {
        if (chan[c.chan].insChanged) {
          DivInstrument* ins=parent->getIns(chan[c.chan].ins,DIV_INS_FM);
          commitState(c.chan,ins);
          chan[c.chan].insChanged=false;
        }
        chan[c.chan].baseFreq=NOTE_FNUM_BLOCK(c.value,11,chan[c.chan].state.block);
        chan[c.chan].rawFreq=c.value&DIV_NOTE_RAW_FLAG;
      }
      chan[c.chan].note=c.value;
      chan[c.chan].freqChanged=true;
      break;
    }
    case DIV_CMD_FM_EXTCH: {
      if (extSys) {
        if (extMode==(bool)c.value) break;
        extMode=c.value;
        immWrite(0x27,extMode?0x40:0);
      }
      break;
    }
    case DIV_CMD_FM_LFO: {
      if (c.chan>=6) break;
      lfoValue=(c.value&7)|((c.value>>4)<<3);
      rWrite(0x22,lfoValue);
      break;
    }
    case DIV_CMD_FM_ALG: {
      if (c.chan>=6) break;
      chan[c.chan].state.alg=c.value&7;
      rWrite(ADDR_FB_ALG+chanOffs[c.chan],(chan[c.chan].state.alg&7)|(chan[c.chan].state.fb<<3));
      for (int i=0; i<4; i++) {
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
        if (isMuted[c.chan] || !op.enable) {
          rWrite(baseAddr+ADDR_TL,127);
        } else {
          if (KVS(c.chan,i)) {
            rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[c.chan].outVol&0x7f,127));
          } else {
            rWrite(baseAddr+ADDR_TL,op.tl);
          }
        }
      }
      break;
    }
    case DIV_CMD_FM_FB: {
      if (c.chan>=6) break;
      chan[c.chan].state.fb=c.value&7;
      rWrite(chanOffs[c.chan]+ADDR_FB_ALG,(chan[c.chan].state.alg&7)|(chan[c.chan].state.fb<<3));
      break;
    }
    case DIV_CMD_FM_FMS: {
      if (chipModel==OPN_YM2203) break;
      if (c.chan>=6) break;
      chan[c.chan].state.fms=c.value&7;
      rWrite(chanOffs[c.chan]+ADDR_LRAF,(IS_REALLY_MUTED(c.chan)?0:(chan[c.chan].pan<<6))|(chan[c.chan].state.fms&7)|((chan[c.chan].state.ams&3)<<4));
      break;
    }
    case DIV_CMD_FM_AMS: {
      if (chipModel==OPN_YM2203) break;
      if (c.chan>=6) break;
      chan[c.chan].state.ams=c.value&3;
      rWrite(chanOffs[c.chan]+ADDR_LRAF,(IS_REALLY_MUTED(c.chan)?0:(chan[c.chan].pan<<6))|(chan[c.chan].state.fms&7)|((chan[c.chan].state.ams&3)<<4));
      break;
    }
    case DIV_CMD_FM_MULT: {
      if (c.chan>=6) break;
      unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
      DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
      op.mult=c.value2&15;
      rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
      break;
    }
    case DIV_CMD_FM_TL: {
      if (c.chan>=6) break;
      unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
      DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
      op.tl=c.value2;
      if (isMuted[c.chan] || !op.enable) {
        rWrite(baseAddr+ADDR_TL,127);
      } else {
        if (KVS(c.chan,c.value)) {
          rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[c.chan].outVol&0x7f,127));
        } else {
          rWrite(baseAddr+ADDR_TL,op.tl);
        }
      }
      break;
    }
    case DIV_CMD_FM_AR: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.ar=c.value2&31;
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.ar=c.value2&31;
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
      }
      break;
    }
    case DIV_CMD_FM_RS: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.rs=c.value2&3;
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.rs=c.value2&3;
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
      }
      break;
    }
    case DIV_CMD_FM_AM: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.am=c.value2&1;
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.am=c.value2&1;
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
      }
      break;
    }
    case DIV_CMD_FM_DR: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.dr=c.value2&31;
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.dr=c.value2&31;
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
      }
      break;
    }
    case DIV_CMD_FM_SL: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.sl=c.value2&15;
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.sl=c.value2&15;
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
      }
      break;
    }
    case DIV_CMD_FM_RR: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.rr=c.value2&15;
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.rr=c.value2&15;
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
      }
      break;
    }
    case DIV_CMD_FM_D2R: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.d2r=c.value2&31;
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_DT2_D2R,op.d2r&31);
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.d2r=c.value2&31;
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_DT2_D2R,op.d2r&31);
      }
      break;
    }
    case DIV_CMD_FM_DT: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.dt=c.value&7;
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.dt=c.value2&7;
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
      }
      break;
    }
    case DIV_CMD_FM_SSG: {
      if (c.chan>=6) break;
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
          op.ssgEnv=8^(c.value2&15);
          unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
          rWrite(baseAddr+ADDR_SSG,op.ssgEnv&15);
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[orderedOps[c.value]];
        op.ssgEnv=8^(c.value2&15);
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_SSG,op.ssgEnv&15);
      }
      break;
    }
    case DIV_CMD_FM_OPMASK:
      switch (c.value>>4) {
        case 1:
        case 2:
        case 3:
        case 4:
          chan[c.chan].opMask&=~(1<<((c.value>>4)-1));
          if (c.value&15) {
            chan[c.chan].opMask|=(1<<((c.value>>4)-1));
          }
          break;
        default:
          chan[c.chan].opMask=c.value&15;
          break;
      }
      if (chan[c.chan].active) {
        chan[c.chan].opMaskChanged=true;
      }
      break;
    case DIV_CMD_FM_HARD_RESET:
      if (c.chan>=6) break;
      chan[c.chan].hardReset=c.value;
      break;
    case DIV_CMD_TEST_REG:
      rWrite(c.value,c.value2);
      break;
    case DIV_CMD_MACRO_OFF:
      chan[c.chan].std.mask(c.value,true);
      break;
    case DIV_CMD_MACRO_ON:
      chan[c.chan].std.mask(c.value,false);
      break;
    case DIV_CMD_MACRO_RESTART:
      chan[c.chan].std.restart(c.value);
      break;
    case DIV_CMD_GET_VOLMAX:
      return 127;
      break;
    case DIV_CMD_PRE_PORTA:
      chan[c.chan].inPorta=c.value;
      break;
    case DIV_CMD_PRE_NOTE:
      break;
    default:
      //printf("WARNING: unimplemented command %d\n",c.cmd);
      break;
  }
  return 1;
}

int DivPlatformOPN::dispatchOp(DivCommand c) {
  int ch=c.chan;
  int ordch=orderedOps[ch];
  if (!extMode) {
    c.chan=2;
    return dispatchFM(c);
  }
  switch (c.cmd) {
    case DIV_CMD_NOTE_ON: {
      DivInstrument* ins=parent->getIns(opChan[ch].ins,DIV_INS_FM);

      if (noExtMacros) {
        opChan[ch].macroInit(NULL);
      } else {
        opChan[ch].macroInit(ins);       
      }
      if (!opChan[ch].std.vol.will) {
        opChan[ch].outVol=opChan[ch].vol;
      }

      commitStateExt(ch,ins);
      opChan[ch].insChanged=false;

      if (c.value!=DIV_NOTE_NULL) {
        opChan[ch].baseFreq=NOTE_FNUM_BLOCK(c.value,11,sharedExtBlock?chan[2].state.block:opChan[ch].block);
        opChan[ch].rawFreq=c.value&DIV_NOTE_RAW_FLAG;
        opChan[ch].portaPause=false;
        opChan[ch].note=c.value;
        opChan[ch].freqChanged=true;
      }
      opChan[ch].keyOn=true;
      opChan[ch].active=true;
      break;
    }
    case DIV_CMD_NOTE_OFF:
      opChan[ch].keyOff=true;
      opChan[ch].keyOn=false;
      opChan[ch].active=false;
      break;
    case DIV_CMD_NOTE_OFF_ENV:
      if (noExtMacros) break;
      opChan[ch].keyOff=true;
      opChan[ch].keyOn=false;
      opChan[ch].active=false;
      opChan[ch].std.release();
      break;
    case DIV_CMD_ENV_RELEASE:
      if (noExtMacros) break;
      opChan[ch].std.release();
      break;
    case DIV_CMD_VOLUME: {
      opChan[ch].vol=c.value;
      if (!opChan[ch].std.vol.has) {
        opChan[ch].outVol=c.value;
      }
      unsigned short baseAddr=chanOffs[2]|opOffs[ordch];
      DivInstrumentFM::Operator& op=chan[2].state.op[ordch];
      if (isOpMuted[ch] || !op.enable) {
        rWrite(baseAddr+0x40,127);
      } else {
        rWrite(baseAddr+0x40,127-VOL_SCALE_LOG_BROKEN(127-op.tl,opChan[ch].outVol&0x7f,127));
      }
      break;
    }
    case DIV_CMD_GET_VOLUME: {
      return opChan[ch].vol;
      break;
    }
    case DIV_CMD_INSTRUMENT:
      if (opChan[ch].ins!=c.value || c.value2==1) {
        opChan[ch].insChanged=true;
      }
      opChan[ch].ins=c.value;
      chan[2].ins=opChan[ch].ins;
      break;
    case DIV_CMD_PANNING: {
      if (c.value==0 && c.value2==0) {
        opChan[ch].pan=3;
      } else {
        opChan[ch].pan=(c.value2>0)|((c.value>0)<<1);
      }
      if (parent->song.compatFlags.sharedExtStat) {
        for (int i=0; i<4; i++) {
          if (ch==i) continue;
          opChan[i].pan=opChan[ch].pan;
        }
      }
      rWrite(chanOffs[2]+0xb4,(IS_EXTCH_MUTED?0:(opChan[ch].pan<<6))|(chan[2].state.fms&7)|((chan[2].state.ams&3)<<4));
      lastExtChPan=opChan[ch].pan;
      break;
    }
    case DIV_CMD_PITCH: {
      opChan[ch].pitch=c.value;
      opChan[ch].freqChanged=true;
      break;
    }
    case DIV_CMD_NOTE_PORTA: {
      if (parent->song.compatFlags.linearPitch) {
        // TODO: use DivPitchTable.
        int destFreq=(c.value2)<<7;
        bool return2=false;
        if (destFreq>opChan[ch].baseFreq) {
          opChan[ch].baseFreq+=c.value;
          if (opChan[ch].baseFreq>=destFreq) {
            opChan[ch].baseFreq=destFreq;
            return2=true;
          }
        } else {
          opChan[ch].baseFreq-=c.value;
          if (opChan[ch].baseFreq<=destFreq) {
            opChan[ch].baseFreq=destFreq;
            return2=true;
          }
        }
        opChan[ch].freqChanged=true;
        if (return2) {
          //opChan[ch].inPorta=false;
          return 2;
        }
        break;
      }
      PLEASE_HELP_ME(opChan[ch],sharedExtBlock?chan[2].state.block:opChan[ch].block);
      break;
    }
    case DIV_CMD_SAMPLE_MODE: {
      if (chipModel!=OPN_YM2612) break;
      // not ignored actually!
      if (!parent->song.compatFlags.ignoreDACModeOutsideIntendedChannel) {
        chan[5].dacMode=c.value;
        rWrite(0x2b,c.value<<7);
      }
      break;
    }
    case DIV_CMD_LEGATO: {
      if (opChan[ch].insChanged) {
        DivInstrument* ins=parent->getIns(opChan[ch].ins,DIV_INS_FM);
        commitStateExt(ch,ins);
        opChan[ch].insChanged=false;
      }
      opChan[ch].baseFreq=NOTE_FNUM_BLOCK(c.value,11,sharedExtBlock?chan[2].state.block:opChan[ch].block);
      opChan[ch].rawFreq=c.value&DIV_NOTE_RAW_FLAG;
      opChan[ch].freqChanged=true;
      break;
    }
    case DIV_CMD_FM_EXTCH: {
      if (extMode==(bool)c.value) break;
      extMode=c.value;
      immWrite(0x27,extMode?0x40:0);
      if (!extMode) {
        for (int i=0; i<4; i++) {
          opChan[i].insChanged=true;
        }
        chan[2].insChanged=true;
      }
      break;
    }
    case DIV_CMD_FM_LFO: {
      lfoValue=(c.value&7)|((c.value>>4)<<3);
      rWrite(0x22,lfoValue);
      break;
    }
    case DIV_CMD_FM_ALG: {
      chan[2].state.alg=c.value&7;
      // TODO: TL compensation?
      rWrite(ADDR_FB_ALG+chanOffs[2],(chan[2].state.alg&7)|(chan[2].state.fb<<3));
      break;
    }
    case DIV_CMD_FM_FB: {
      chan[2].state.fb=c.value&7;
      rWrite(chanOffs[2]+ADDR_FB_ALG,(chan[2].state.alg&7)|(chan[2].state.fb<<3));
      break;
    }
    case DIV_CMD_FM_FMS: {
      if (chipModel==OPN_YM2203) break;
      chan[2].state.fms=c.value&7;
      rWrite(chanOffs[2]+0xb4,(IS_EXTCH_MUTED?0:(opChan[ch].pan<<6))|(chan[2].state.fms&7)|((chan[2].state.ams&3)<<4));
      break;
    }
    case DIV_CMD_FM_AMS: {
      if (chipModel==OPN_YM2203) break;
      chan[2].state.ams=c.value&3;
      rWrite(chanOffs[2]+0xb4,(IS_EXTCH_MUTED?0:(opChan[ch].pan<<6))|(chan[2].state.fms&7)|((chan[2].state.ams&3)<<4));
      break;
    }
    case DIV_CMD_FM_MULT: {
      unsigned short baseAddr=chanOffs[2]|opOffs[orderedOps[c.value]];
      DivInstrumentFM::Operator& op=chan[2].state.op[orderedOps[c.value]];
      op.mult=c.value2&15;
      rWrite(baseAddr+0x30,(op.mult&15)|(dtTable[op.dt&7]<<4));
      break;
    }
    case DIV_CMD_FM_TL: {
      unsigned short baseAddr=chanOffs[2]|opOffs[orderedOps[c.value]];
      DivInstrumentFM::Operator& op=chan[2].state.op[orderedOps[c.value]];
      op.tl=c.value2;
      if (isOpMuted[ch] || !op.enable) {
        rWrite(baseAddr+0x40,127);
      } else if (KVS(2,c.value)) {
        rWrite(baseAddr+0x40,127-VOL_SCALE_LOG_BROKEN(127-op.tl,opChan[ch].outVol&0x7f,127));
      } else {
        rWrite(baseAddr+0x40,op.tl);
      }
      break;
    }
    case DIV_CMD_FM_AR: {
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[2].state.op[i];
          op.ar=c.value2&31;
          unsigned short baseAddr=chanOffs[2]|opOffs[i];
          rWrite(baseAddr+0x50,(op.ar&31)|(op.rs<<6));
        }
      } else {
        DivInstrumentFM::Operator& op=chan[2].state.op[orderedOps[c.value]];
        op.ar=c.value2&31;
        unsigned short baseAddr=chanOffs[2]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+0x50,(op.ar&31)|(op.rs<<6));
      }
      break;
    }
    case DIV_CMD_FM_RS: {
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[2].state.op[i];
          op.rs=c.value2&3;
          unsigned short baseAddr=chanOffs[2]|opOffs[i];
          rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[2].state.op[orderedOps[c.value]];
        op.rs=c.value2&3;
        unsigned short baseAddr=chanOffs[2]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
      }
      break;
    }
    case DIV_CMD_FM_AM: {
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[2].state.op[i];
          op.am=c.value2&1;
          unsigned short baseAddr=chanOffs[2]|opOffs[i];
          rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[2].state.op[orderedOps[c.value]];
        op.am=c.value2&1;
        unsigned short baseAddr=chanOffs[2]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
      }
      break;
    }
    case DIV_CMD_FM_DR: {
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[2].state.op[i];
          op.dr=c.value2&31;
          unsigned short baseAddr=chanOffs[2]|opOffs[i];
          rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[2].state.op[orderedOps[c.value]];
        op.dr=c.value2&31;
        unsigned short baseAddr=chanOffs[2]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
      }
      break;
    }
    case DIV_CMD_FM_SL: {
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[2].state.op[i];
          op.sl=c.value2&15;
          unsigned short baseAddr=chanOffs[2]|opOffs[i];
          rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[2].state.op[orderedOps[c.value]];
        op.sl=c.value2&15;
        unsigned short baseAddr=chanOffs[2]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
      }
      break;
    }
    case DIV_CMD_FM_RR: {
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[2].state.op[i];
          op.rr=c.value2&15;
          unsigned short baseAddr=chanOffs[2]|opOffs[i];
          rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[2].state.op[orderedOps[c.value]];
        op.rr=c.value2&15;
        unsigned short baseAddr=chanOffs[2]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
      }
      break;
    }
    case DIV_CMD_FM_D2R: {
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[2].state.op[i];
          op.d2r=c.value2&31;
          unsigned short baseAddr=chanOffs[2]|opOffs[i];
          rWrite(baseAddr+ADDR_DT2_D2R,op.d2r&31);
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[2].state.op[orderedOps[c.value]];
        op.d2r=c.value2&31;
        unsigned short baseAddr=chanOffs[2]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_DT2_D2R,op.d2r&31);
      }
      break;
    }
    case DIV_CMD_FM_DT: {
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[2].state.op[i];
          op.dt=c.value&7;
          unsigned short baseAddr=chanOffs[2]|opOffs[i];
          rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[2].state.op[orderedOps[c.value]];
        op.dt=c.value2&7;
        unsigned short baseAddr=chanOffs[2]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
      }
      break;
    }
    case DIV_CMD_FM_SSG: {
      if (c.value<0)  {
        for (int i=0; i<4; i++) {
          DivInstrumentFM::Operator& op=chan[2].state.op[i];
          op.ssgEnv=8^(c.value2&15);
          unsigned short baseAddr=chanOffs[2]|opOffs[i];
          rWrite(baseAddr+ADDR_SSG,op.ssgEnv&15);
        }
      } else if (c.value<4) {
        DivInstrumentFM::Operator& op=chan[2].state.op[orderedOps[c.value]];
        op.ssgEnv=8^(c.value2&15);
        unsigned short baseAddr=chanOffs[2]|opOffs[orderedOps[c.value]];
        rWrite(baseAddr+ADDR_SSG,op.ssgEnv&15);
      }
      break;
    }
    case DIV_CMD_FM_HARD_RESET:
      opChan[ch].hardReset=c.value;
      break;
    case DIV_CMD_TEST_REG:
      rWrite(c.value,c.value2);
      break;
    case DIV_CMD_GET_VOLMAX:
      return 127;
      break;
    case DIV_CMD_MACRO_OFF:
      opChan[ch].std.mask(c.value,true);
      break;
    case DIV_CMD_MACRO_ON:
      opChan[ch].std.mask(c.value,false);
      break;
    case DIV_CMD_PRE_PORTA:
      break;
    default:
      //printf("WARNING: unimplemented command %d\n",c.cmd);
      break;
  }
  return 1;
}

int DivPlatformOPN::dispatchSSG(DivCommand c) {
  // pass command to DivPlatformAY
  return ay->dispatch(c);
}

int DivPlatformOPN::dispatchFMDAC(DivCommand c) {
  switch (c.cmd) {
    case DIV_CMD_NOTE_ON: {
      DivInstrument* ins=parent->getIns(chan[c.chan].ins,DIV_INS_FM);
      if (c.chan>=5) {
        if (ins->type==DIV_INS_AMIGA) {
          chan[c.chan].dacMode=1;
          rWrite(0x2b,1<<7);
        } else {
          chan[c.chan].dacMode=0;
          rWrite(0x2b,0<<7);
          chan[c.chan].sampleNote=DIV_NOTE_NULL;
          chan[c.chan].sampleNoteDelta=0;
        }
      }
      if (c.chan>=5 && chan[c.chan].dacMode) {
        //if (skipRegisterWrites) break;
        if (c.value!=DIV_NOTE_NULL) {
          chan[c.chan].dacSample=ins->amiga.getSample(c.value);
          chan[c.chan].sampleNote=c.value;
          c.value=ins->amiga.getFreq(c.value);
          chan[c.chan].sampleNoteDelta=c.value-chan[c.chan].sampleNote;
        } else if (chan[c.chan].sampleNote!=DIV_NOTE_NULL) {
          chan[c.chan].dacSample=ins->amiga.getSample(chan[c.chan].sampleNote);
          c.value=ins->amiga.getFreq(chan[c.chan].sampleNote);
        }
        if (chan[c.chan].dacSample<0 || chan[c.chan].dacSample>=parent->song.sampleLen) {
          chan[c.chan].dacSample=-1;
          if (dumpWrites && !isMuted[c.chan]) addWrite(0xffff0002,0);
          break;
        } else {
          rWrite(0x2b,1<<7);
          if (dumpWrites && !isMuted[c.chan]) {
            addWrite(0xffff0000,chan[c.chan].dacSample);
            addWrite(0xffff0003,chan[c.chan].dacDirection);
          }
        }
        if (chan[c.chan].setPos) {
          chan[c.chan].setPos=false;
        } else {
          chan[c.chan].dacPos=0;
        }
        chan[c.chan].dacPeriod=0;
        if (c.value!=DIV_NOTE_NULL) {
          chan[c.chan].baseFreq=parent->calcBaseFreq(1,1,c.value,false);
          chan[c.chan].portaPause=false;
          chan[c.chan].note=c.value;
          chan[c.chan].freqChanged=true;
        }
  
        chan[c.chan].macroInit(ins);
        if (!chan[c.chan].std.vol.will) {
          chan[c.chan].outVol=chan[c.chan].vol;
        }
  
        // ???
        //chan[c.chan].keyOn=true;
        chan[c.chan].active=true;
        break;
      }
      if (c.chan>=6) break;

      // I am getting so bored!
      return dispatchFM(c);
      break;
    }
    case DIV_CMD_NOTE_OFF:
      if (c.chan>=5 && c.chan<csmChan) {
        chan[c.chan].dacSample=-1;
        if (dumpWrites && !isMuted[c.chan]) addWrite(0xffff0002,0);
        if (parent->song.compatFlags.brokenDACMode) {
          rWrite(0x2b,0);
          if (chan[c.chan].dacMode) break;
        }
      }
      return dispatchFM(c);
      break;
    case DIV_CMD_NOTE_OFF_ENV:
      if (c.chan>=5) {
        chan[c.chan].dacSample=-1;
        if (dumpWrites && !isMuted[c.chan]) addWrite(0xffff0002,0);
      }
      return dispatchFM(c);
      break;
    case DIV_CMD_NOTE_PORTA: {
      if (parent->song.compatFlags.linearPitch) {
        // TODO: use DivPitchTable.
        int destFreq=(c.value2+chan[c.chan].sampleNoteDelta)<<7;
        bool return2=false;
        if (destFreq>chan[c.chan].baseFreq) {
          chan[c.chan].baseFreq+=c.value;
          if (chan[c.chan].baseFreq>=destFreq) {
            chan[c.chan].baseFreq=destFreq;
            return2=true;
          }
        } else {
          chan[c.chan].baseFreq-=c.value;
          if (chan[c.chan].baseFreq<=destFreq) {
            chan[c.chan].baseFreq=destFreq;
            return2=true;
          }
        }
        chan[c.chan].freqChanged=true;
        if (return2) {
          chan[c.chan].inPorta=false;
          return 2;
        }
        break;
      }
      if (c.chan>=5 && chan[c.chan].dacMode) {
        int destFreq=parent->calcBaseFreq(1,1,c.value2+chan[c.chan].sampleNoteDelta,false);
        bool return2=false;
        if (destFreq>chan[c.chan].baseFreq) {
          chan[c.chan].baseFreq+=c.value*16;
          if (chan[c.chan].baseFreq>=destFreq) {
            chan[c.chan].baseFreq=destFreq;
            return2=true;
          }
        } else {
          chan[c.chan].baseFreq-=c.value*16;
          if (chan[c.chan].baseFreq<=destFreq) {
            chan[c.chan].baseFreq=destFreq;
            return2=true;
          }
        }
        chan[c.chan].freqChanged=true;
        if (return2) {
          chan[c.chan].inPorta=false;
          return 2;
        }
        break;
      }
      return dispatchFM(c);
      break;
    }
    case DIV_CMD_SAMPLE_MODE: {
      if (c.chan<5) c.chan=5;
      chan[c.chan].dacMode=c.value;
      rWrite(0x2b,c.value<<7);
      break;
    }
    case DIV_CMD_SAMPLE_DIR: {
      if (c.chan<5) c.chan=5;
      chan[c.chan].dacDirection=c.value;
      if (dumpWrites && !isMuted[c.chan]) addWrite(0xffff0003,chan[c.chan].dacDirection);
      break;
    }
    case DIV_CMD_SAMPLE_POS:
      if (c.chan<5) c.chan=5;
      chan[c.chan].dacPos=c.value;
      chan[c.chan].setPos=true;
      if (dumpWrites && !isMuted[c.chan]) addWrite(0xffff0005,chan[c.chan].dacPos);
      break;
    case DIV_CMD_LEGATO: {
      if (c.chan>=5 && chan[c.chan].dacMode) {
        chan[c.chan].baseFreq=parent->calcBaseFreq(1,1,c.value+chan[c.chan].sampleNoteDelta,false);
      } else {
        return dispatchFM(c);
      }
      chan[c.chan].note=c.value;
      chan[c.chan].freqChanged=true;
      break;
    }
    default:
      return dispatchFM(c);
      break;
  }
  return 1;
}

// TODO:
// - RSS should behave differently
int DivPlatformOPN::dispatchADPCMA(DivCommand c) {
  switch (c.cmd) {
    case DIV_CMD_NOTE_ON: {
      DivInstrument* ins=parent->getIns(adpcmAChan[c.chan].ins,DIV_INS_FM);
      adpcmAChan[c.chan].macroVolMul=(ins->type==DIV_INS_AMIGA)?64:31;
      if (skipRegisterWrites) break;
      adpcmAChan[c.chan].macroInit(ins);
      if (!adpcmAChan[c.chan].std.vol.will) {
        adpcmAChan[c.chan].outVol=adpcmAChan[c.chan].vol;
        if (chipModel==OPN_YM2608) {
          immWrite(0x18+c.chan,isAMuted[c.chan]?0:((adpcmAChan[c.chan].pan<<6)|adpcmAChan[c.chan].outVol));
        }
      }
      if (chipModel==OPN_YM2608) {
        adpcmAChan[c.chan].active=true;
        adpcmAChan[c.chan].keyOn=true;
      } else {
        if (c.value!=DIV_NOTE_NULL) adpcmAChan[c.chan].sample=ins->amiga.getSample(c.value);
        if (adpcmAChan[c.chan].sample>=0 && adpcmAChan[c.chan].sample<parent->song.sampleLen) {
          DivSample* s=parent->getSample(adpcmAChan[c.chan].sample);
          immWrite(0x110+c.chan,(sampleOffA[adpcmAChan[c.chan].sample]>>8)&0xff);
          immWrite(0x118+c.chan,sampleOffA[adpcmAChan[c.chan].sample]>>16);
          int end=sampleOffA[adpcmAChan[c.chan].sample]+s->lengthA-1;
          immWrite(0x120+c.chan,(end>>8)&0xff);
          immWrite(0x128+c.chan,end>>16);
          immWrite(0x108+c.chan,isAMuted[c.chan]?0:((adpcmAChan[c.chan].pan<<6)|adpcmAChan[c.chan].outVol));
          if (c.value!=DIV_NOTE_NULL) {
            adpcmAChan[c.chan].note=c.value;
            adpcmAChan[c.chan].baseFreq=0;
            adpcmAChan[c.chan].freqChanged=true;
          }
          adpcmAChan[c.chan].active=true;
          adpcmAChan[c.chan].keyOn=true;
        } else {
          writeADPCMAOff|=(1<<(c.chan));
          immWrite(0x110+c.chan,0);
          immWrite(0x118+c.chan,0);
          immWrite(0x120+c.chan,0);
          immWrite(0x128+c.chan,0);
          break;
        }
      }
      break;
    }
    case DIV_CMD_NOTE_OFF:
      adpcmAChan[c.chan].keyOff=true;
      adpcmAChan[c.chan].keyOn=false;
      adpcmAChan[c.chan].active=false;
      if (parent->song.compatFlags.brokenFMOff) adpcmAChan[c.chan].macroInit(NULL);
      break;
    case DIV_CMD_NOTE_OFF_ENV:
      adpcmAChan[c.chan].keyOff=true;
      adpcmAChan[c.chan].keyOn=false;
      adpcmAChan[c.chan].active=false;
      adpcmAChan[c.chan].std.release();
      break;
    case DIV_CMD_ENV_RELEASE:
      adpcmAChan[c.chan].std.release();
      break;
    case DIV_CMD_VOLUME: {
      adpcmAChan[c.chan].vol=c.value;
      if (!adpcmAChan[c.chan].std.vol.has) {
        adpcmAChan[c.chan].outVol=c.value;
      }
      if (chipModel==OPN_YM2608) {
        immWrite(0x18+(c.chan),isAMuted[c.chan]?0:((adpcmAChan[c.chan].pan<<6)|adpcmAChan[c.chan].outVol));
      } else {
        immWrite(0x108+(c.chan),isAMuted[c.chan]?0:((adpcmAChan[c.chan].pan<<6)|adpcmAChan[c.chan].outVol));
      }
      break;
    }
    case DIV_CMD_ADPCMA_GLOBAL_VOLUME: {
      if (globalADPCMAVolume!=(c.value&0x3f)) {
        globalADPCMAVolume=c.value&0x3f;
        if (chipModel==OPN_YM2608) {
          immWrite(0x11,globalADPCMAVolume&0x3f);
        } else {
          immWrite(0x101,globalADPCMAVolume&0x3f);
        }
      }
      break;
    }
    case DIV_CMD_GET_VOLUME: {
      return adpcmAChan[c.chan].vol;
      break;
    }
    case DIV_CMD_INSTRUMENT:
      if (adpcmAChan[c.chan].ins!=c.value || c.value2==1) {
        adpcmAChan[c.chan].insChanged=true;
      }
      adpcmAChan[c.chan].ins=c.value;
      break;
    case DIV_CMD_PANNING: {
      if (c.value==0 && c.value2==0) {
        adpcmAChan[c.chan].pan=3;
      } else {
        adpcmAChan[c.chan].pan=(c.value2>0)|((c.value>0)<<1);
      }
      immWrite(0x108+(c.chan),isAMuted[c.chan]?0:((adpcmAChan[c.chan].pan<<6)|adpcmAChan[c.chan].outVol));
      break;
      break;
    }
    case DIV_CMD_PITCH: {
      adpcmAChan[c.chan].pitch=c.value;
      adpcmAChan[c.chan].freqChanged=true;
      break;
    }
    case DIV_CMD_NOTE_PORTA: {
      // ADPCM-A lacks pitch control
      adpcmAChan[c.chan].freqChanged=true;
      adpcmAChan[c.chan].inPorta=false;
      return 2;
      break;
    }
    case DIV_CMD_LEGATO: {
      adpcmAChan[c.chan].baseFreq=0;
      adpcmAChan[c.chan].freqChanged=true;
      break;
    }
    case DIV_CMD_TEST_REG:
      rWrite(c.value,c.value2);
      break;
    case DIV_CMD_MACRO_OFF:
      adpcmAChan[c.chan].std.mask(c.value,true);
      break;
    case DIV_CMD_MACRO_ON:
      adpcmAChan[c.chan].std.mask(c.value,false);
      break;
    case DIV_CMD_MACRO_RESTART:
      adpcmAChan[c.chan].std.restart(c.value);
      break;
    case DIV_CMD_GET_VOLMAX:
      return 31;
      break;
    case DIV_CMD_PRE_PORTA:
      if (adpcmAChan[c.chan].active && c.value2) {
        if (parent->song.compatFlags.resetMacroOnPorta) adpcmAChan[c.chan].macroInit(parent->getIns(adpcmAChan[c.chan].ins,DIV_INS_FM));
      }
      adpcmAChan[c.chan].inPorta=c.value;
      break;
    case DIV_CMD_PRE_NOTE:
      break;
    default:
      //printf("WARNING: unimplemented command %d\n",c.cmd);
      break;
  }
  return 1;
}

// TODO: everything.
int DivPlatformOPN::dispatchADPCMB(DivCommand c) {
  switch (c.cmd) {
    case DIV_CMD_NOTE_ON: {
      DivInstrument* ins=parent->getIns(adpcmBChan[c.chan].ins,DIV_INS_FM);
      adpcmBChan[c.chan].macroVolMul=(ins->type==DIV_INS_AMIGA)?64:255;
      if (skipRegisterWrites) break;
      adpcmBChan[c.chan].macroInit(ins);
      if (!adpcmBChan[c.chan].std.vol.will) {
        adpcmBChan[c.chan].outVol=adpcmBChan[c.chan].vol;
        immWrite(0x1b,adpcmBChan[c.chan].outVol);
      }
      if (c.value!=DIV_NOTE_NULL) {
        adpcmBChan[c.chan].sample=ins->amiga.getSample(c.value);
        adpcmBChan[c.chan].sampleNote=c.value;
        c.value=ins->amiga.getFreq(c.value);
        adpcmBChan[c.chan].sampleNoteDelta=c.value-adpcmBChan[c.chan].sampleNote;
      }
      if (adpcmBChan[c.chan].sample>=0 && adpcmBChan[c.chan].sample<parent->song.sampleLen) {
        DivSample* s=parent->getSample(adpcmBChan[c.chan].sample);
        immWrite(0x12,(sampleOffB[adpcmBChan[c.chan].sample]>>8)&0xff);
        immWrite(0x13,sampleOffB[adpcmBChan[c.chan].sample]>>16);
        int end=sampleOffB[adpcmBChan[c.chan].sample]+s->lengthB-1;
        immWrite(0x14,(end>>8)&0xff);
        immWrite(0x15,end>>16);
        immWrite(0x11,isBMuted[c.chan]?0:(adpcmBChan[c.chan].pan<<6));
        if (c.value!=DIV_NOTE_NULL) {
          adpcmBChan[c.chan].note=c.value;
          adpcmBChan[c.chan].rawFreq=c.value&DIV_NOTE_RAW_FLAG;
          if (adpcmBChan[c.chan].rawFreq) {
            adpcmBChan[c.chan].baseFreq=adpcmBChan[c.chan].note&(~DIV_NOTE_RAW_FLAG);
          } else {
            adpcmBChan[c.chan].baseFreq=NOTE_ADPCMB(adpcmBChan[c.chan].note);
          }
          adpcmBChan[c.chan].freqChanged=true;
        }
        adpcmBChan[c.chan].active=true;
        adpcmBChan[c.chan].keyOn=true;
      } else {
        immWrite(0x10,0x01); // reset
        immWrite(0x12,0);
        immWrite(0x13,0);
        immWrite(0x14,0);
        immWrite(0x15,0);
        break;
      }
      break;
    }
    case DIV_CMD_NOTE_OFF:
      adpcmBChan[c.chan].keyOff=true;
      adpcmBChan[c.chan].keyOn=false;
      adpcmBChan[c.chan].active=false;
      if (parent->song.compatFlags.brokenFMOff) adpcmBChan[c.chan].macroInit(NULL);
      break;
    case DIV_CMD_NOTE_OFF_ENV:
      adpcmBChan[c.chan].keyOff=true;
      adpcmBChan[c.chan].keyOn=false;
      adpcmBChan[c.chan].active=false;
      adpcmBChan[c.chan].std.release();
      break;
    case DIV_CMD_ENV_RELEASE:
      adpcmBChan[c.chan].std.release();
      break;
    case DIV_CMD_VOLUME: {
      adpcmBChan[c.chan].vol=c.value;
      if (!adpcmBChan[c.chan].std.vol.has) {
        adpcmBChan[c.chan].outVol=c.value;
      }
      immWrite(0x1b,adpcmBChan[c.chan].outVol);
      break;
    }
    case DIV_CMD_GET_VOLUME: {
      return adpcmBChan[c.chan].vol;
      break;
    }
    case DIV_CMD_INSTRUMENT:
      if (adpcmBChan[c.chan].ins!=c.value || c.value2==1) {
        adpcmBChan[c.chan].insChanged=true;
      }
      adpcmBChan[c.chan].ins=c.value;
      break;
    case DIV_CMD_PANNING: {
      if (c.value==0 && c.value2==0) {
        adpcmBChan[c.chan].pan=3;
      } else {
        adpcmBChan[c.chan].pan=(c.value2>0)|((c.value>0)<<1);
      }
      immWrite(0x11,isBMuted[c.chan]?0:(adpcmBChan[c.chan].pan<<6));
      break;
    }
    case DIV_CMD_PITCH: {
      adpcmBChan[c.chan].pitch=c.value;
      adpcmBChan[c.chan].freqChanged=true;
      break;
    }
    case DIV_CMD_NOTE_PORTA: {
      int destFreq=NOTE_ADPCMB2(c.value2+adpcmBChan[c.chan].sampleNoteDelta);
      bool return2=false;
      if (destFreq>adpcmBChan[c.chan].baseFreq) {
        adpcmBChan[c.chan].baseFreq+=c.value;
        if (adpcmBChan[c.chan].baseFreq>=destFreq) {
          adpcmBChan[c.chan].baseFreq=destFreq;
          return2=true;
        }
      } else {
        adpcmBChan[c.chan].baseFreq-=c.value;
        if (adpcmBChan[c.chan].baseFreq<=destFreq) {
          adpcmBChan[c.chan].baseFreq=destFreq;
          return2=true;
        }
      }
      adpcmBChan[c.chan].freqChanged=true;
      if (return2) {
        adpcmBChan[c.chan].inPorta=false;
        return 2;
      }
      break;
    }
    case DIV_CMD_LEGATO: {
      adpcmBChan[c.chan].baseFreq=NOTE_ADPCMB2(c.value+adpcmBChan[c.chan].sampleNoteDelta);
      adpcmBChan[c.chan].freqChanged=true;
      break;
    }
    case DIV_CMD_TEST_REG:
      rWrite(c.value,c.value2);
      break;
    case DIV_CMD_MACRO_OFF:
      adpcmBChan[c.chan].std.mask(c.value,true);
      break;
    case DIV_CMD_MACRO_ON:
      adpcmBChan[c.chan].std.mask(c.value,false);
      break;
    case DIV_CMD_MACRO_RESTART:
      adpcmBChan[c.chan].std.restart(c.value);
      break;
    case DIV_CMD_GET_VOLMAX:
      return 255;
      break;
    case DIV_CMD_PRE_PORTA:
      if (adpcmBChan[c.chan].active && c.value2) {
        if (parent->song.compatFlags.resetMacroOnPorta) adpcmBChan[c.chan].macroInit(parent->getIns(adpcmBChan[c.chan].ins,DIV_INS_FM));
      }
      adpcmBChan[c.chan].inPorta=c.value;
      break;
    case DIV_CMD_PRE_NOTE:
      break;
    default:
      break;
  }
  return 1;
}

int DivPlatformOPN::dispatchCSM(DivCommand c) {
  switch (c.cmd) {
    case DIV_CMD_NOTE_ON: {
      DivInstrument* ins=parent->getIns(csmChanActual[c.chan].ins,DIV_INS_FM);
      if (!extMode) break;
      csmChanActual[c.chan].macroInit(ins);
      csmChanActual[c.chan].insChanged=false;

      if (c.value!=DIV_NOTE_NULL) {
        csmChanActual[c.chan].baseFreq=csmChanActual[c.chan].calcBaseFreq(c.value);
        csmChanActual[c.chan].portaPause=false;
        csmChanActual[c.chan].note=c.value;
        csmChanActual[c.chan].freqChanged=true;
      }
      csmChanActual[c.chan].keyOn=true;
      csmChanActual[c.chan].active=true;
      break;
    }
    case DIV_CMD_NOTE_OFF:
      csmChanActual[c.chan].keyOff=true;
      csmChanActual[c.chan].keyOn=false;
      csmChanActual[c.chan].active=false;
      break;
    case DIV_CMD_NOTE_OFF_ENV:
      csmChanActual[c.chan].keyOff=true;
      csmChanActual[c.chan].keyOn=false;
      csmChanActual[c.chan].active=false;
      csmChanActual[c.chan].std.release();
      break;
    case DIV_CMD_ENV_RELEASE:
      csmChanActual[c.chan].std.release();
      break;
    case DIV_CMD_VOLUME: {
      csmChanActual[c.chan].vol=c.value;
      if (!csmChanActual[c.chan].std.vol.has) {
        csmChanActual[c.chan].outVol=c.value;
      }
      break;
    }
    case DIV_CMD_GET_VOLUME: {
      return csmChanActual[c.chan].vol;
      break;
    }
    case DIV_CMD_INSTRUMENT:
      if (csmChanActual[c.chan].ins!=c.value || c.value2==1) {
        csmChanActual[c.chan].insChanged=true;
      }
      csmChanActual[c.chan].ins=c.value;
      break;
    case DIV_CMD_PITCH: {
      csmChanActual[c.chan].pitch=c.value;
      csmChanActual[c.chan].freqChanged=true;
      break;
    }
    case DIV_CMD_NOTE_PORTA: {
      int destFreq=csmChanActual[c.chan].calcBaseFreq(c.value2);
      bool return2=false;
      if (destFreq>csmChanActual[c.chan].baseFreq) {
        csmChanActual[c.chan].baseFreq+=c.value;
        if (csmChanActual[c.chan].baseFreq>=destFreq) {
          csmChanActual[c.chan].baseFreq=destFreq;
          return2=true;
        }
      } else {
        csmChanActual[c.chan].baseFreq-=c.value;
        if (csmChanActual[c.chan].baseFreq<=destFreq) {
          csmChanActual[c.chan].baseFreq=destFreq;
          return2=true;
        }
      }
      csmChanActual[c.chan].freqChanged=true;
      if (return2) {
        csmChanActual[c.chan].inPorta=false;
        return 2;
      }
      break;
    }
    case DIV_CMD_LEGATO: {
      csmChanActual[c.chan].baseFreq=csmChanActual[c.chan].calcBaseFreq(c.value);
      csmChanActual[c.chan].note=c.value;
      csmChanActual[c.chan].freqChanged=true;
      break;
    }
    case DIV_CMD_TEST_REG:
      rWrite(c.value,c.value2);
      break;
    case DIV_CMD_MACRO_OFF:
      csmChanActual[c.chan].std.mask(c.value,true);
      break;
    case DIV_CMD_MACRO_ON:
      csmChanActual[c.chan].std.mask(c.value,false);
      break;
    case DIV_CMD_MACRO_RESTART:
      csmChanActual[c.chan].std.restart(c.value);
      break;
    case DIV_CMD_GET_VOLMAX:
      return 127;
      break;
    case DIV_CMD_PRE_PORTA:
      csmChanActual[c.chan].inPorta=c.value;
      break;
    case DIV_CMD_PRE_NOTE:
      break;
    default:
      //printf("WARNING: unimplemented command %d\n",c.cmd);
      break;
  }
  return 1;
}

static const char* chTypeNames[]={
  "FM", "ExtCh", "SSG", "ADPCM-A", "ADPCM-B", "FMDAC", "CSM"
};

int DivPlatformOPN::dispatch(DivCommand c) {
  int ch=c.chan;
  c.chan=chSubIndexes[ch];
  logV("dispatch: %d -> %s:%d",ch,chTypeNames[chTypes[ch]],c.chan);
  switch (chTypes[ch]) {
    case OPN_CH_FM:
      return dispatchFM(c);
      break;
    case OPN_CH_EXTCH:
      return dispatchOp(c);
      break;
    case OPN_CH_PSG:
      return dispatchSSG(c);
      break;
    case OPN_CH_ADPCM_A:
      return dispatchADPCMA(c);
      break;
    case OPN_CH_ADPCM_B:
      return dispatchADPCMB(c);
      break;
    case OPN_CH_FM_DAC:
      return dispatchFMDAC(c);
      break;
    case OPN_CH_CSM:
      return dispatchCSM(c);
      break;
  }
  return 0;
}

void DivPlatformOPN::commitState(int ch, DivInstrument* ins) {
  logV("state commit (%d)",ch);
  if (chan[ch].insChanged) {
    chan[ch].state=ins->fm;
    chan[ch].opMask=
      (chan[ch].state.op[0].enable?1:0)|
      (chan[ch].state.op[2].enable?2:0)|
      (chan[ch].state.op[1].enable?4:0)|
      (chan[ch].state.op[3].enable?8:0);
  }
  
  for (int i=0; i<4; i++) {
    unsigned short baseAddr=chanOffs[ch]|opOffs[i];
    DivInstrumentFM::Operator& op=chan[ch].state.op[i];
    if (isMuted[ch] || !op.enable) {
      rWrite(baseAddr+ADDR_TL,127);
    } else {
      if (KVS(ch,i)) {
        if (!chan[ch].active || chan[ch].insChanged) {
          rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[ch].outVol&0x7f,127));
        }
      } else {
        if (chan[ch].insChanged) {
          rWrite(baseAddr+ADDR_TL,op.tl);
        }
      }
    }
    if (chan[ch].insChanged) {
      rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
      rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
      rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
      rWrite(baseAddr+ADDR_DT2_D2R,op.d2r&31);
      rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
      rWrite(baseAddr+ADDR_SSG,op.ssgEnv&15);
    }
  }
  if (chan[ch].insChanged) {
    rWrite(chanOffs[ch]+ADDR_FB_ALG,(chan[ch].state.alg&7)|(chan[ch].state.fb<<3));
    if (chipModel!=OPN_YM2203) {
      logV("LRAF");
      rWrite(chanOffs[ch]+ADDR_LRAF,(IS_REALLY_MUTED(ch)?0:(chan[ch].pan<<6))|(chan[ch].state.fms&7)|((chan[ch].state.ams&3)<<4));
    }
  }
}

void DivPlatformOPN::commitStateExt(int ch, DivInstrument* ins) {
  int ordch=orderedOps[ch];

  if (opChan[ch].insChanged) {
    chan[2].state.alg=ins->fm.alg;
    if (ch==0 || fbAllOps) {
      chan[2].state.fb=ins->fm.fb;
    }
    chan[2].state.fms=ins->fm.fms;
    chan[2].state.ams=ins->fm.ams;
    opChan[ch].block=ins->fm.block;
    // for compatibility
    chan[2].state.block=ins->fm.block;
    chan[2].state.op[ordch]=ins->fm.op[ordch];
  }

  unsigned short baseAddr=chanOffs[2]|opOffs[ordch];
  DivInstrumentFM::Operator& op=chan[2].state.op[ordch];
  // TODO: how does this work?!
  if (isOpMuted[ch] || !op.enable) {
    rWrite(baseAddr+0x40,127);
  } else {
    if (opChan[ch].insChanged) {
      rWrite(baseAddr+0x40,127-VOL_SCALE_LOG_BROKEN(127-op.tl,opChan[ch].outVol&0x7f,127));
    }
  }
  if (opChan[ch].insChanged) {
    rWrite(baseAddr+0x30,(op.mult&15)|(dtTable[op.dt&7]<<4));
    rWrite(baseAddr+0x50,(op.ar&31)|(op.rs<<6));
    rWrite(baseAddr+0x60,(op.dr&31)|(op.am<<7));
    rWrite(baseAddr+0x70,op.d2r&31);
    rWrite(baseAddr+0x80,(op.rr&15)|(op.sl<<4));
    rWrite(baseAddr+0x90,op.ssgEnv&15);
    opChan[ch].mask=op.enable;
  }
  if (opChan[ch].insChanged) { // TODO how does this work?
    rWrite(chanOffs[2]+0xb0,(chan[2].state.alg&7)|(chan[2].state.fb<<3));
    if (chipModel!=OPN_YM2203) {
      rWrite(chanOffs[2]+0xb4,(IS_EXTCH_MUTED?0:(opChan[ch].pan<<6))|(chan[2].state.fms&7)|((chan[2].state.ams&3)<<4));
    }
  }
}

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
  if (chipModel==OPN_YM2203) return 0;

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

unsigned char* DivPlatformOPN::getRegisterPool() {
  return regPool;
}

int DivPlatformOPN::getRegisterPoolSize() {
  return (chipModel==OPN_YM2203)?256:512;
}

void DivPlatformOPN::softReset() {
  if (chipModel!=OPN_YM2612) {
    // reset AY
    immWrite(7,0x3f);
    immWrite(8,0);
    immWrite(9,0);
    immWrite(10,0);
  }

  // reset OPN
  for (int i=0; i<3; i++) { // set SL and RR to highest
    immWrite(0x80+i,0xff);
    immWrite(0x84+i,0xff);
    immWrite(0x88+i,0xff);
    immWrite(0x8c+i,0xff);
  }
  for (int i=0; i<3; i++) { // note off
    immWrite(0x28,i);
  }

  if (chipModel!=OPN_YM2203) {
    // reset OPN2
    for (int i=0; i<3; i++) { // set SL and RR to highest
      immWrite(0x180+i,0xff);
      immWrite(0x184+i,0xff);
      immWrite(0x188+i,0xff);
      immWrite(0x18c+i,0xff);
    }
    for (int i=0; i<3; i++) { // note off
      immWrite(0x28,4+i);
    }
  }

  if (chipModel==OPN_YM2610) {
    // reset sample
    immWrite(0x100,0xbf);
  }

  if (chipModel==OPN_YM2612) {
    immWrite(0x2b,0); // disable DAC
  }
}


void DivPlatformOPN::reset() {
  writes.clear();
  memset(regPool,0,512);
  if (dumpWrites) {
    softReset();
  }

  // FM reset
  for (int i=0; i<10; i++) {
    chan[i]=OPNChannel(parent->song.compatFlags.linearPitch);
    chan[i].std.setEngine(parent);
    chan[i].vol=0x7f;
    chan[i].outVol=0x7f;
  }

  // ExtCh reset
  for (int i=0; i<4; i++) {
    opChan[i]=DivPlatformOPN::OPNOpChannel();
    opChan[i].std.setEngine(parent);
    opChan[i].vol=127;
    opChan[i].outVol=127;
  }

  lastExtChPan=3;

  // SSG reset
  ay->reset();
  ay->getRegisterWrites().clear();
  ay->flushWrites();

  // ADPCM-A reset
  for (int i=0; i<6; i++) {
    adpcmAChan[i]=DivPlatformOPN::OPNChannel();
    adpcmAChan[i].std.setEngine(parent);
    adpcmAChan[i].vol=0x1f;
  }
  writeADPCMAOff=0;
  writeADPCMAOn=0;
  globalADPCMAVolume=0x3f;

  // CSM reset
  csmChanActual[0]=DivPlatformOPN::OPNChannel();
  csmChanActual[0].pitchTable=&csmPitchTable;
  csmChanActual[0].std.setEngine(parent);

  // ADPCM-B reset
  adpcmBChan[0]=DivPlatformOPN::OPNChannel();
  adpcmBChan[0].std.setEngine(parent);
  adpcmBChan[0].vol=0xff;

  for (int i=0; i<512; i++) {
    oldWrites[i]=-1;
    pendingWrites[i]=-1;
  }

  lfoValue=8;
  extMode=extSys;
  delay=0;

  // channel 3 mode
  if (extMode) {
    immWrite(0x27,0x40);
  }

  // LFO
  if (chipModel!=OPN_YM2203) {
    immWrite(0x22,lfoValue);
  }

  // ADPCM state
  if (chipModel==OPN_YM2608) {
    // PCM volume
    immWrite(0x11,globalADPCMAVolume); // A
    immWrite(0x10b,0xff); // B

    // ADPCM limit
    immWrite(0x10d,0xff);
    immWrite(0x10c,0xff);
  } else if (chipModel==OPN_YM2610) {
    // PCM volume
    immWrite(0x101,globalADPCMAVolume); // A
    immWrite(0x1b,0xff); // B
  }

  // YM2203/2608-specific init
  if (chipModel==OPN_YM2608) {
    // enable 6 channel mode
    immWrite(0x29,0x80);
  }

  if (chipModel==OPN_YM2203 || chipModel==OPN_YM2608) {
    // set prescaler
    immWrite(0x2d,0xff);
    immWrite(prescale,0xff);
  }
}

#define DRSLD2R(x) \
  if (chan[i].state.op[x].dr<dr) dr=chan[i].state.op[x].dr; \
  if (chan[i].state.op[x].sl<sl) sl=chan[i].state.op[x].sl; \
  if (chan[i].state.op[x].d2r<d2r) d2r=chan[i].state.op[x].d2r;

void DivPlatformOPN::forceIns() {
  // FM
  for (int i=0; i<((chipModel==OPN_YM2203)?3:6); i++) {
    for (int j=0; j<4; j++) {
      unsigned short baseAddr=chanOffs[i]|opOffs[j];
      DivInstrumentFM::Operator& op=chan[i].state.op[j];

      if (i==2 && extMode) { // extended channel
        if (isOpMuted[orderedOps[j]] || !op.enable) {
          rWrite(baseAddr+0x40,127);
        } else {
          rWrite(baseAddr+0x40,127-VOL_SCALE_LOG_BROKEN(127-op.tl,opChan[orderedOps[j]].outVol&0x7f,127));
        }
      } else {
        if (isMuted[i] || !op.enable) {
          rWrite(baseAddr+ADDR_TL,127);
        } else {
          if (KVS(i,j)) {
            rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[i].outVol&0x7f,127));
          } else {
            rWrite(baseAddr+ADDR_TL,op.tl);
          }
        }
      }

      rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
      rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
      rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
      rWrite(baseAddr+ADDR_DT2_D2R,op.d2r&31);
      rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
      rWrite(baseAddr+ADDR_SSG,op.ssgEnv&15);
    }
    rWrite(chanOffs[i]+ADDR_FB_ALG,(chan[i].state.alg&7)|(chan[i].state.fb<<3));

    if (chipModel!=OPN_YM2203) {
      if (i==2 && extMode) {
        rWrite(chanOffs[i]+ADDR_LRAF,(IS_EXTCH_MUTED?0:(lastExtChPan<<6))|(chan[i].state.fms&7)|((chan[i].state.ams&3)<<4));
      } else {
       rWrite(chanOffs[i]+ADDR_LRAF,(IS_REALLY_MUTED(i)?0:(chan[i].pan<<6))|(chan[i].state.fms&7)|((chan[i].state.ams&3)<<4));
      }
    }

    if (chan[i].active) {
      bool sustained=false;
      unsigned char dr=chan[i].state.op[3].dr;
      unsigned char sl=chan[i].state.op[3].sl;
      unsigned char d2r=chan[i].state.op[3].d2r;

      switch (chan[i].state.alg&7) {
        case 4:
          DRSLD2R(2);
          break;
        case 5:
        case 6:
          DRSLD2R(2);
          DRSLD2R(1);
          break;
        case 7:
          DRSLD2R(2);
          DRSLD2R(1);
          DRSLD2R(3);
          break;
      }

      if (dr<2 || (sl<15 && d2r<2)) sustained=true;
      if ((i<5 || !chan[i].dacMode) && sustained) {
        chan[i].keyOn=true;
        chan[i].freqChanged=true;
      }
    }
  }

  if (extSys) {
    for (int i=0; i<4; i++) {
      opChan[i].insChanged=true;
      if (opChan[i].active) {
        opChan[i].keyOn=true;
        opChan[i].freqChanged=true;
      }
    }
    if (extMode && csmChanActual[0].active) { // CSM
      csmChanActual[0].insChanged=true;
      csmChanActual[0].freqChanged=true;
      csmChanActual[0].keyOn=true;
    }
    if (!extMode) {
      immWrite(0x27,0x00);
    }
  }

  if (chipModel==OPN_YM2608) {
    // RSS
    immWrite(0x11,globalADPCMAVolume&0x3f);
    for (int i=0; i<6; i++) {
      adpcmAChan[i].insChanged=true;
      immWrite(0x18+i,isAMuted[i]?0:((adpcmAChan[i].pan<<6)|adpcmAChan[i].outVol));
    }

    // ADPCM
    adpcmBChan[0].insChanged=true;
    immWrite(0x10b,adpcmBChan[0].outVol);
  }

  if (chipModel==OPN_YM2610) {
    immWrite(0x101,globalADPCMAVolume&0x3f);
    for (int i=0; i<6; i++) {
      adpcmAChan[i].insChanged=true;
    }

    // TODO: ADPCM-B state should be forced as well
  }

  if (chipModel==OPN_YM2612) {
    // reset DAC
    immWrite(0x2b,0x00);
    if (chan[5].dacMode) {
      chan[5].dacSample=-1;
      chan[6].dacSample=-1;
    }
  } else {
    // SSG
    ay->forceIns();
    ay->flushWrites();
    for (DivRegWrite& i: ay->getRegisterWrites()) {
      if (i.addr>15) continue;
      immWrite(i.addr&15,i.val);
    }
    ay->getRegisterWrites().clear();
  }

  if (chipModel==OPN_YM2203) {
    immWrite(0x22,lfoValue);
  }
  flushFirst=true;
}

void DivPlatformOPN::muteChannelFM(int ch, bool mute) {
  isMuted[ch]=mute;
  if (ch<6) {
    if (ch==5 && chipModel==OPN_YM2612) immWrite(0x2a,0x80);
    for (int j=0; j<4; j++) {
      unsigned short baseAddr=chanOffs[ch]|opOffs[j];
      DivInstrumentFM::Operator& op=chan[ch].state.op[j];
      if (isMuted[ch] || !op.enable) {
        rWrite(baseAddr+ADDR_TL,127);
      } else {
        if (KVS(ch,j)) {
          rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[ch].outVol&0x7f,127));
        } else {
          rWrite(baseAddr+ADDR_TL,op.tl);
        }
      }
    }
  } else {
    ch=5;
  }
  if (chipModel!=OPN_YM2203) {
    rWrite(chanOffs[ch]+ADDR_LRAF,(IS_REALLY_MUTED(ch)?0:(chan[ch].pan<<6))|(chan[ch].state.fms&7)|((chan[ch].state.ams&3)<<4));
  }
}

void DivPlatformOPN::muteChannel(int rootch, bool mute) {
  int ch=chSubIndexes[rootch];
  switch (chTypes[rootch]) {
    case OPN_CH_FM:
    case OPN_CH_FM_DAC:
      muteChannelFM(ch,mute);
      break;
    case OPN_CH_EXTCH:
      isOpMuted[ch]=mute;
      muteChannelFM(2,IS_EXTCH_MUTED);
      if (extMode) {
        for (int i=0; i<4; i++) {
          int ordch=orderedOps[i];
          unsigned short baseAddr=chanOffs[2]|opOffs[ordch];
          DivInstrumentFM::Operator op=chan[2].state.op[ordch];
          if (isOpMuted[i] || !op.enable) {
            rWrite(baseAddr+0x40,127);
          } else {
            rWrite(baseAddr+0x40,127-VOL_SCALE_LOG_BROKEN(127-op.tl,opChan[i].outVol&0x7f,127));
          }
        }

        if (chipModel!=OPN_YM2203) {
          rWrite(chanOffs[2]+0xb4,(IS_EXTCH_MUTED?0:(opChan[ch].pan<<6))|(chan[2].state.fms&7)|((chan[2].state.ams&3)<<4));
        }
      }
      break;
    case OPN_CH_PSG:
      ay->muteChannel(ch,mute);
      break;
    case OPN_CH_ADPCM_A:
      isAMuted[ch]=mute;
      if (chipModel==OPN_YM2608) {
        immWrite(0x18+ch,isAMuted[ch]?0:((adpcmAChan[ch].pan<<6)|adpcmAChan[ch].outVol));
      } else {
        immWrite(0x108+ch,isAMuted[ch]?0:((adpcmAChan[ch].pan<<6)|adpcmAChan[ch].outVol));
      }
      break;
    case OPN_CH_ADPCM_B:
      isBMuted[ch]=mute;
      if (chipModel==OPN_YM2608) {
        immWrite(0x101,(isBMuted[ch]?0:(adpcmBChan[ch].pan<<6))|memConfig);
      } else {
        immWrite(0x11,isBMuted[ch]?0:(adpcmBChan[ch].pan<<6));
      }
      break;
    case OPN_CH_CSM:
      // CSM can't be muted
      break;
  }
}

void DivPlatformOPN::notifyInsChange(int ins) {
  // FM
  for (int i=0; i<10; i++) {
    if (chan[i].ins==ins) {
      chan[i].insChanged=true;
    }
  }
  // ExtCh
  for (int i=0; i<4; i++) {
    if (opChan[i].ins==ins) {
      opChan[i].insChanged=true;
    }
  }
  // SSG
  ay->notifyInsChange(ins);
  // ADPCM-A
  for (int i=0; i<6; i++) {
    if (adpcmAChan[i].ins==ins) {
      adpcmAChan[i].insChanged=true;
    }
  }
  // ADPCM-B
  if (adpcmBChan[0].ins==ins) {
    adpcmBChan[0].insChanged=true;
  }
  // CSM
  if (csmChanActual[0].ins==ins) {
    csmChanActual[0].insChanged=true;
  }
}

void DivPlatformOPN::notifyInsDeletion(void* ins) {
  // FM
  for (int i=0; i<10; i++) {
    chan[i].std.notifyInsDeletion((DivInstrument*)ins);
  }
  // ExtCh
  for (int i=0; i<4; i++) {
    opChan[i].std.notifyInsDeletion((DivInstrument*)ins);
  }
  // SSG
  ay->notifyInsDeletion(ins);
  // ADPCM-A
  for (int i=0; i<6; i++) {
    adpcmAChan[i].std.notifyInsDeletion((DivInstrument*)ins);
  }
  // ADPCM-B
  adpcmBChan[0].std.notifyInsDeletion((DivInstrument*)ins);
  // CSM
  csmChanActual[0].std.notifyInsDeletion((DivInstrument*)ins);
}

void DivPlatformOPN::notifyPitchTable(int sample) {
  csmPitchTable.init(parent->song.tuning,chipClock,CHIP_DIVIDER,0x400,true,parent->song.compatFlags.linearPitch);
  dacSamplePitchTable.update<OPNChannel>(chan,10,parent->song.tuning,1,1,0x3ffff,false,parent->song.compatFlags.linearPitch,sample);
  ay->notifyPitchTable(sample);
}

int DivPlatformOPN::init(DivEngine* p, int channels, int sugRate, const DivConfig& flags) {
  ayFlags.set("chipType",1);
  parent=p;
  dacSamplePitchTable.init(parent);

  // set mute status
  for (int i=0; i<10; i++) {
    isMuted[i]=false;
  }
  for (int i=0; i<4; i++) {
    isOpMuted[i]=false;
  }
  for (int i=0; i<6; i++) {
    isAMuted[i]=false;
  }
  isBMuted[0]=false;
  
  // start SSG dispatch
  // TODO: YM2610 uses chipClock,32,144. check?
  ay=new DivPlatformAY8910(true,chipClock,ayDiv);
  ay->setCore(0);
  ay->init(p,3,sugRate,ayFlags);
  ay->toggleRegisterDump(true);
  return chanNum;
}

void DivPlatformOPN::quit() {
  ay->quit();
  delete ay;
  dacSamplePitchTable.destroy<OPNChannel>(chan,10);
}
