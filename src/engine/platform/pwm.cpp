/**
 * Furnace Tracker - multi-system chiptune tracker
 * Copyright (C) 2021-2027 tildearrow and contributors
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

#define _USE_MATH_DEFINES
#include "pwm.h"
#include "../engine.h"
#include <math.h>

#define CHIP_FREQBASE 65536

#define rWrite(a,v) if (!skipRegisterWrites) {pwm.writeReg(a,v); if (dumpWrites) {addWrite(a,v);} }

unsigned short DivPlatformPWM::PWMChip::FIFO::get() {
  if (posIn==posOut) posIn--;
  unsigned short ret=in[posIn&3];
  posIn++;
  return ret;
}

void DivPlatformPWM::PWMChip::FIFO::put(unsigned short val) {
  in[(posOut++)&3]=val;
  if (posOut==posIn) posOut--;
}

void DivPlatformPWM::PWMChip::FIFO::reset() {
  in[0]=0;
  in[1]=0;
  in[2]=0;
  in[3]=0;
  posIn=0;
  posOut=0;
}

void DivPlatformPWM::PWMChip::writeReg(unsigned char addr, unsigned short val) {
  switch (addr) {
    case 0:
      control=val;
      break;
    case 1:
      length=val&0xfff;
      break;
    case 2:
      fifo0.put(val&0xfff);
      break;
    case 3:
      fifo1.put(val&0xfff);
      break;
    case 4:
      fifo0.put(val&0xfff);
      fifo1.put(val&0xfff);
      break;
  }
}

void DivPlatformPWM::PWMChip::reset() {
  control=0;
  length=0;
  out0=0;
  out1=0;
  cycle=1;
  fifo0.reset();
  fifo1.reset();
}

void DivPlatformPWM::acquireDirect(blip_buffer_t** bb, size_t len) {
  short newOut0=0, newOut1=0;
  // do not process if our channels are null
  if (chan==NULL) {
    return;
  }

  for (int i=0; i<chans; i++) {
    oscBuf[i].begin(len);
  }

  for (size_t h=0; h<len; h++) {
    // check how much to advance
    int advance=pwm.cycle;
    if ((int)(len-h)<advance) advance=len-h;
    int left0=pwm.cycle-pwm.out0;
    int left1=pwm.cycle-pwm.out1;
    if (left0>0 && left0<advance) advance=left0;
    if (left1>0 && left1<advance) advance=left1;
    if (advance<1) advance=1;

    // emulate PWM
    pwm.cycle-=advance;
    if (pwm.cycle<=0) {
      pwm.cycle=pwm.length+1;
      // flush FIFO
      pwm.out0=pwm.fifo0.get();
      pwm.out1=pwm.fifo1.get();

      // mix channels and write new output
      for (int i=0; i<chans; i++) {
        if (chan[i].sample>=0 && chan[i].sample<parent->song.sampleLen) {
          chan[i].audSub+=chan[i].freq;
          while (chan[i].audSub>=0x10000) {
            int out=0;
            DivSample* s=parent->getSample(chan[i].sample);

            chan[i].audSub-=0x10000;

            if (s->samples>0) {
              if (chan[i].audPos>=0 && chan[i].audPos<(int)s->samples) {
                out=((unsigned short)(s->data16[chan[i].audPos]^0x8000)*outMax)>>16;
                oscBuf[i].putSample(h,s->data16[chan[i].audPos]);
                chan[i].audPos++;
                if (s->isLoopable()) {
                  if (chan[i].audPos>=s->loopEnd) {
                    chan[i].audPos=s->loopStart;
                  }
                }
              } else {
                chan[i].sample=-1;
              }
            } else {
              chan[i].sample=-1;
              chan[i].audSub=0;
              chan[i].audPos=0;
            }

            if (chans==1) {
              pwm.writeReg(4,out);
            } else {
              pwm.writeReg(2+i,out);
            }
          }
        }
      }
    }

    h+=advance-1;

    // calculate output
    if (pwm.control&1) {
      newOut1=(pwm.cycle>pwm.out0)?32767:-32767;
    }
    if (pwm.control&2) {
      newOut0=(pwm.cycle>pwm.out0)?32767:-32767;
    }
    if (pwm.control&4) {
      newOut1=(pwm.cycle>pwm.out1)?32767:-32767;
    }
    if (pwm.control&8) {
      newOut0=(pwm.cycle>pwm.out1)?32767:-32767;
    }

    blip_add_delta(bb[0],h,newOut0-lastOut0);
    blip_add_delta(bb[1],h,newOut1-lastOut1);

    lastOut0=newOut0;
    lastOut1=newOut1;
  }

  for (int i=0; i<chans; i++) {
    oscBuf[i].end(len);
  }
}

void DivPlatformPWM::postProcess(short* buf, int outIndex, size_t len, int sampleRate) {
  // TODO: apply a filter to reduce hissing
}

void DivPlatformPWM::writeControl() {
  unsigned short ctrl=0;

  if (chans==1) {
    if (!isMuted[0]) {
      ctrl=6;
    }
  } else {
    if (!isMuted[0]) {
      ctrl|=2;
    }
    if (!isMuted[1]) {
      ctrl|=4;
    }
  }

  rWrite(0,ctrl);
}

void DivPlatformPWM::tick(bool sysTick) {
  for (int i=0; i<chans; i++) {
    chan[i].std.next();
    if (chan[i].std.vol.had) {
      chan[i].outVol=chan[i].std.vol.val;
    }
    if (NEW_ARP_STRAT) {
      chan[i].handleArp();
    } else if (chan[i].std.arp.had && !chan[i].rawFreq) {
      if (!chan[i].inPorta) {
        chan[i].baseFreq=chan[i].calcBaseFreq(parent->calcArp(chan[i].note,chan[i].std.arp.val));
      }
      chan[i].freqChanged=true;
    }
    if (chan[i].std.pitch.had) {
      if (chan[i].std.pitch.mode) {
        chan[i].pitch2+=chan[i].std.pitch.val;
        CLAMP_VAR(chan[i].pitch2,-32768,32767);
      } else {
        chan[i].pitch2=chan[i].std.pitch.val;
      }
      chan[i].freqChanged=true;
    }
    if (chan[i].std.panL.had) {
      int val=chan[i].std.panL.val&0x7f;
      chan[i].panL=val*2;
    }
    if (chan[i].std.panR.had) {
      int val=chan[i].std.panR.val&0x7f;
      chan[i].panR=val*2;
    }
    if (chan[i].std.phaseReset.had) {
      if (chan[i].std.phaseReset.val==1) {
        chan[i].audPos=0;
      }
    }
    if (chan[i].freqChanged || chan[i].keyOn || chan[i].keyOff) {
      chan[i].freq=chan[i].calcFreq();
      if (!chan[i].rawFreq) {
        if (chan[i].freq>16777215) chan[i].freq=16777215;
      }
      if (dumpWrites) {
        int finalRate=round(((double)chan[i].freq/65536.0)*((double)rate/(outMax+1)));
        addWrite(0xffff0001+(i<<8),finalRate);
      }
      if (chan[i].keyOn) {
        chan[i].keyOn=false;
      }
      if (chan[i].keyOff) {
        chan[i].keyOff=false;
      }
      chan[i].freqChanged=false;
    }
  }
}

int DivPlatformPWM::dispatch(DivCommand c) {
  if (c.chan>=chans) return 0;
  switch (c.cmd) {
    case DIV_CMD_NOTE_ON: {
      DivInstrument* ins=parent->getIns(chan[c.chan].ins,DIV_INS_AMIGA);
      if (c.value!=DIV_NOTE_NULL) {
        chan[c.chan].sample=ins->amiga.getSample(c.value);
        chan[c.chan].pitchTable=samplePitchTable.get(chan[c.chan].sample);
        chan[c.chan].sampleNote=c.value;
        c.value=ins->amiga.getFreq(c.value);
        chan[c.chan].sampleNoteDelta=c.value-chan[c.chan].sampleNote;
      } else if (chan[c.chan].sampleNote!=DIV_NOTE_NULL) {
        chan[c.chan].sample=ins->amiga.getSample(chan[c.chan].sampleNote);
        chan[c.chan].pitchTable=samplePitchTable.get(chan[c.chan].sample);
        c.value=ins->amiga.getFreq(chan[c.chan].sampleNote);
      }
      if (c.value!=DIV_NOTE_NULL) {
        chan[c.chan].baseFreq=chan[c.chan].calcBaseFreq(c.value);
      }
      if (chan[c.chan].sample<0 || chan[c.chan].sample>=parent->song.sampleLen) {
        chan[c.chan].sample=-1;
        chan[c.chan].sampleNote=DIV_NOTE_NULL;
        chan[c.chan].sampleNoteDelta=0;
        if (dumpWrites) {
          addWrite(0xffff0002+(c.chan<<8),0);
        }
      } else {
        if (dumpWrites) {
          addWrite(0xffff0000+(c.chan<<8),chan[c.chan].sample);
        }
      }
      if (chan[c.chan].setPos) {
        chan[c.chan].setPos=false;
      } else {
        chan[c.chan].audPos=0;
      }
      chan[c.chan].audSub=0;
      if (c.value!=DIV_NOTE_NULL) {
        chan[c.chan].freqChanged=true;
        chan[c.chan].note=c.value;
      }
      chan[c.chan].active=true;
      chan[c.chan].keyOn=true;
      chan[c.chan].macroInit(ins);
      if (!parent->song.compatFlags.brokenOutVol && !chan[c.chan].std.vol.will) {
        chan[c.chan].outVol=chan[c.chan].vol;
      }
      chan[c.chan].insChanged=false;
      break;
    }
    case DIV_CMD_NOTE_OFF:
      chan[c.chan].sample=-1;
      chan[c.chan].active=false;
      chan[c.chan].keyOff=true;
      chan[c.chan].macroInit(NULL);
      break;
    case DIV_CMD_NOTE_OFF_ENV:
    case DIV_CMD_ENV_RELEASE:
      chan[c.chan].std.release();
      break;
    case DIV_CMD_INSTRUMENT:
      if (chan[c.chan].ins!=c.value || c.value2==1) {
        chan[c.chan].ins=c.value;
        chan[c.chan].insChanged=true;
      }
      break;
    case DIV_CMD_VOLUME:
      if (chan[c.chan].vol!=c.value) {
        chan[c.chan].vol=c.value;
        if (!chan[c.chan].std.vol.has) {
          chan[c.chan].outVol=chan[c.chan].vol;
        }
      }
      break;
    case DIV_CMD_GET_VOLUME:
      return chan[c.chan].vol;
      break;
    case DIV_CMD_PANNING:
      chan[c.chan].panL=c.value;
      chan[c.chan].panR=c.value2;
      break;
    case DIV_CMD_PITCH:
      chan[c.chan].pitch=c.value;
      chan[c.chan].freqChanged=true;
      break;
    case DIV_CMD_NOTE_PORTA: {
      int destFreq=chan[c.chan].calcBaseFreq(c.value2+chan[c.chan].sampleNoteDelta);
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
    case DIV_CMD_LEGATO: {
      chan[c.chan].baseFreq=chan[c.chan].calcBaseFreq(c.value+chan[c.chan].sampleNoteDelta+((HACKY_LEGATO_MESS)?(chan[c.chan].std.arp.val):(0)));
      chan[c.chan].freqChanged=true;
      chan[c.chan].note=c.value;
      break;
    }
    case DIV_CMD_PRE_PORTA:
      if (chan[c.chan].active && c.value2) {
        if (parent->song.compatFlags.resetMacroOnPorta) chan[c.chan].macroInit(parent->getIns(chan[c.chan].ins,DIV_INS_AMIGA));
      }
      chan[c.chan].inPorta=c.value;
      break;
    case DIV_CMD_SAMPLE_POS:
      chan[c.chan].audPos=c.value;
      chan[c.chan].setPos=true;
      break;
    case DIV_CMD_GET_VOLMAX:
      return volMax;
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
    default:
      break;
  }
  return 1;
}

void DivPlatformPWM::muteChannel(int ch, bool mute) {
  if (ch>=chans) return;
  isMuted[ch]=mute;

  writeControl();
}

void DivPlatformPWM::forceIns() {
  for (int i=0; i<chans; i++) {
    chan[i].insChanged=true;
    chan[i].freqChanged=true;
    chan[i].audPos=0;
    chan[i].sample=-1;
  }
  writeControl();
}

SharedChannel* DivPlatformPWM::getChanState(int ch) {
  if (ch>=chans) return NULL;
  return &chan[ch];
}

DivDispatchOscBuffer* DivPlatformPWM::getOscBuffer(int ch) {
  if (ch>=chans) return NULL;
  return &oscBuf[ch];
}

void DivPlatformPWM::reset() {
  for (int i=0; i<chans; i++) {
    chan[i]=DivPlatformPWM::Channel(parent->song.compatFlags.linearPitch);
    chan[i].pitchTable=samplePitchTable.get(-1);
    chan[i].std.setEngine(parent);
  }

  pwm.reset();

  lastOut0=0;
  lastOut1=0;

  // initialize PWM state
  rWrite(1,outMax);
  // push a center sample
  rWrite(4,outMax>>1);
  // enable output
  writeControl();
}

int DivPlatformPWM::getOutputCount() {
  return 2;
}

bool DivPlatformPWM::hasAcquireDirect() {
  return true;
}

bool DivPlatformPWM::hasSoftPan(int ch) {
  return false;
}

DivMacroInt* DivPlatformPWM::getChanMacroInt(int ch) {
  if (ch>=chans) return NULL;
  return &chan[ch].std;
}

unsigned short DivPlatformPWM::getPan(int ch) {
  if (ch>=chans) return 0;
  return (chan[ch].panL<<8)|chan[ch].panR;
}

DivSamplePos DivPlatformPWM::getSamplePos(int ch) {
  if (ch>=chans) return DivSamplePos();
  return DivSamplePos(
    chan[ch].sample,
    chan[ch].audPos,
    chan[ch].freq
  );
}

void DivPlatformPWM::notifyInsChange(int ins) {
  for (int i=0; i<chans; i++) {
    if (chan[i].ins==ins) {
      chan[i].insChanged=true;
    }
  }
}

void DivPlatformPWM::notifyInsDeletion(void* ins) {
  for (int i=0; i<chans; i++) {
    chan[i].std.notifyInsDeletion((DivInstrument*)ins);
  }
}

void DivPlatformPWM::notifyPitchTable(int sample) {
  samplePitchTable.update<Channel>(chan,chans,parent->song.tuning,chipClock/(double)(outMax+1),CHIP_FREQBASE,0xffffff,false,parent->song.compatFlags.linearPitch,sample);
}

unsigned int DivPlatformPWM::getMaxFreq(int ch) {
  return 0xffffff;
}

void DivPlatformPWM::setFlags(const DivConfig& flags) {
  // ~23011363Hz
  chipClock=(COLOR_NTSC*45.0)/7.0;
  CHECK_CUSTOM_CLOCK;

  rate=chipClock;
  outMax=CLAMP(flags.getInt("outMax",255),1,4095);
  for (int i=0; i<chans; i++) {
    oscBuf[i].setRate(rate);
  }

  notifyPitchTable();
}

int DivPlatformPWM::init(DivEngine* p, int channels, int sugRate, const DivConfig& flags) {
  // do not try to enable more channels.
  // I will not be supporting that until emoji man calms down.
  if (channels>2) channels=2;
  volMax=1;

  parent=p;
  samplePitchTable.init(parent);
  dumpWrites=false;
  skipRegisterWrites=false;
  oscBuf=new DivDispatchOscBuffer[channels];
  chan=new Channel[channels];
  isMuted=new bool[channels];
  chans=channels;
  for (int i=0; i<channels; i++) {
    isMuted[i]=false;
  }
  setFlags(flags);
  reset();
  return 1;
}

void DivPlatformPWM::quit() {
  samplePitchTable.destroy<Channel>(chan,chans);
  delete[] chan;
  delete[] isMuted;
  delete[] oscBuf;
  chan=NULL;
  isMuted=NULL;
  oscBuf=NULL;
  chans=0;
}
