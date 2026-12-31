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

#include "snes.h"
#include "../engine.h"
#include "../../ta-log.h"
#include "furIcons.h"
#include <math.h>

#define CHIP_FREQBASE 131072

#define rWrite(a,v) if (!skipRegisterWrites) {writes.push(QueuedWrite(a,v)); if (dumpWrites) {addWrite(a,v);} }
#define chWrite(c,a,v) {rWrite((a)+(c)*16,v)}
#define rWriteDelay(a,v,d) if (!skipRegisterWrites) {writes.push(QueuedWrite(a,v,d)); if (dumpWrites) {addWrite(a,v);} }
#define chWriteDelay(c,a,v,d) {rWrite((a)+(c)*16,v,d)}
#define sampleTableAddr(c) (sampleTableBase+(c)*4)
#define waveTableAddr(c) (sampleTableBase+8*4+(c)*9*16)

const char* regCheatSheetSNESDSP[]={
  "VxVOLL", "x0",
  "VxVOLR", "x1",
  "VxPITCHL", "x2",
  "VxPITCHH", "x3",
  "VxSRCN", "x4",
  "VxADSR1", "x5",
  "VxADSR2", "x6",
  "VxGAIN", "x7",
  "VxENVX", "x8",
  "VxOUTX", "x9",
  "FIRx", "xF",

  "MVOLL", "0C",
  "MVOLR", "1C",
  "EVOLL", "2C",
  "EVOLR", "3C",
  "KON", "4C",
  "KOFF", "5C",
  "FLG", "6C",
  "ENDX", "7C",

  "EFB", "0D",
  "PMON", "2D",
  "NON", "3D",
  "EON", "4D",
  "DIR", "5D",
  "ESA", "6D",
  "EDL", "7D",
  NULL
};

const char** DivPlatformSNES::getRegisterSheet() {
  return regCheatSheetSNESDSP;
}

void DivPlatformSNES::acquire(short** buf, size_t len) {
  short out[2];
  short chOut[16];
  for (int i=0; i<8; i++) {
    oscBuf[i]->begin(len);
  }
  for (size_t h=0; h<len; h++) {
    if (--delay<=0) {
      delay=0;
      if (!writes.empty()) {
        QueuedWrite w=writes.front();
        dsp.write(w.addr,w.val);
        regPool[w.addr&0x7f]=w.val;
        writes.pop();
        delay=w.delay;
      }
    }
    dsp.set_output(out,1);
    dsp.run(32);
    dsp.get_voice_outputs(chOut);
    buf[0][h]=out[0];
    buf[1][h]=out[1];
    for (int i=0; i<8; i++) {
      int next=(2*(chOut[i*2]+chOut[i*2+1]))>>2;
      if (next<-32768) next=-32768;
      if (next>32767) next=32767;
      next=(next*254)/MAX(1,globalVolL+globalVolR);
      if (next<-32768) next=-32768;
      if (next>32767) next=32767;
      oscBuf[i]->putSample(h,next>>1);
    }
  }
  for (int i=0; i<8; i++) {
    oscBuf[i]->end(len);
  }
}

void DivPlatformSNES::tick(bool sysTick) {
  // perform sample loading if necessary
  if (sysTick) {
    if (sampleLoadLen>0 && sampleLoadIndexEffective<parent->song.sampleLen) {
      DivSample* s=parent->getSample(sampleLoadIndexEffective);
      unsigned int bytesToLoad=sampleLoadSpeed;

      logD("SNES: loading sample %d to $%.4x... (%d/%d)",sampleLoadIndexEffective,sampleLoadAddr,sampleLoadPos,sampleLoadLen);

      for (; sampleLoadPos<sampleLoadLen && (--bytesToLoad); sampleLoadPos++) {
        sampleMem[(sampleLoadAddr+sampleLoadPos)&0xffff]=s->dataBRR[sampleLoadPos];

        // inject loop if needed
        if (sampleLoadPos==sampleLoadLen-9) {
          if (s->loop) {
            sampleMem[(sampleLoadAddr+sampleLoadPos)&0xffff]|=3;
          } else {
            sampleMem[(sampleLoadAddr+sampleLoadPos)&0xffff]&=~3;
            sampleMem[(sampleLoadAddr+sampleLoadPos)&0xffff]|=1;
          }
        }

        if (sampleLoadPos==0xffff) {
          sampleLoadLen=0;
          break;
        }
      }

      if (sampleLoadPos>=sampleLoadLen) {
        sampleLoadLen=0;
      }
    }
  }

  // KON/KOFF can't be written several times per one sample
  // so they have to be accumulated
  unsigned char kon=0;
  unsigned char koff=0;
  for (int i=0; i<8; i++) {
    chan[i].std.next();
    if (chan[i].std.vol.had) {
      chan[i].outVol=VOL_SCALE_LINEAR(chan[i].vol&127,MIN(127,chan[i].std.vol.val),127);
    }
    if (NEW_ARP_STRAT) {
      chan[i].handleArp();
    } else if (chan[i].std.arp.had && !chan[i].rawFreq) {
      if (!chan[i].inPorta) {
        chan[i].baseFreq=chan[i].calcBaseFreq(parent->calcArp(chan[i].note,chan[i].std.arp.val));
      }
      chan[i].freqChanged=true;
    }
    if (chan[i].std.duty.had) {
      noiseFreq=chan[i].std.duty.val;
      writeControl=true;
    }
    if (chan[i].useWave && chan[i].std.wave.had) {
      if (chan[i].wave!=chan[i].std.wave.val || chan[i].ws.activeChanged()) {
        chan[i].wave=chan[i].std.wave.val;
        chan[i].ws.changeWave1(chan[i].wave);
      }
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
      chan[i].panL=chan[i].std.panL.val&0x7f;
    }
    if (chan[i].std.panR.had) {
      chan[i].panR=chan[i].std.panR.val&0x7f;
    }
    bool hasInverted=false;
    if (chan[i].std.ex1.had) {
      if (chan[i].invertL!=(bool)(chan[i].std.ex1.val&16)) {
        chan[i].invertL=chan[i].std.ex1.val&16;
        hasInverted=true;
      }
      if (chan[i].invertR!=(bool)(chan[i].std.ex1.val&8)) {
        chan[i].invertR=chan[i].std.ex1.val&8;
        hasInverted=true;
      }
      if (chan[i].pitchMod!=(bool)(chan[i].std.ex1.val&4)) {
        chan[i].pitchMod=chan[i].std.ex1.val&4;
        writePitchMod=true;
      }
      if (chan[i].echo!=(bool)(chan[i].std.ex1.val&2)) {
        chan[i].echo=chan[i].std.ex1.val&2;
        writeEcho=true;
      }
      if (chan[i].noise!=(bool)(chan[i].std.ex1.val&1)) {
        chan[i].noise=chan[i].std.ex1.val&1;
        writeNoise=true;
      }
    }
    if (chan[i].std.vol.had || chan[i].std.panL.had || chan[i].std.panR.had || hasInverted) {
      chan[i].shallWriteVol=true;
    }
    if (chan[i].std.ex2.had) {
      if (chan[i].std.ex2.val&0x80) {
        switch (chan[i].std.ex2.val&0x60) {
          case 0x00:
            chan[i].state.gainMode=DivInstrumentSNES::GAIN_MODE_DEC_LINEAR;
            break;
          case 0x20:
            chan[i].state.gainMode=DivInstrumentSNES::GAIN_MODE_DEC_LOG;
            break;
          case 0x40:
            chan[i].state.gainMode=DivInstrumentSNES::GAIN_MODE_INC_LINEAR;
            break;
          case 0x60:
            chan[i].state.gainMode=DivInstrumentSNES::GAIN_MODE_INC_INVLOG;
            break;
        }
        chan[i].state.gain=chan[i].std.ex2.val&31;
      } else {
        chan[i].state.gainMode=DivInstrumentSNES::GAIN_MODE_DIRECT;
        chan[i].state.gain=chan[i].std.ex2.val&127;
      }
      chan[i].shallWriteEnv=true;
    }
    if (chan[i].setPos) {
      // force keyon
      chan[i].keyOn=true;
      chan[i].setPos=false;
    } else {
      chan[i].audPos=0;
    }
    if (chan[i].useWave && chan[i].active) {
      if (chan[i].ws.tick()) {
        updateWave(i);
      }
    }
  }
  for (int i=0; i<8; i++) {
    if (chan[i].freqChanged || chan[i].keyOn || chan[i].keyOff) {
      DivSample* s=parent->getSample(chan[i].sample);
      chan[i].freq=chan[i].calcFreq();
      if (!chan[i].rawFreq) {
        if (chan[i].freq>16383) chan[i].freq=16383;
      }
      if (chan[i].keyOn) {
        unsigned int start, end, loop;
        unsigned short tabAddr=sampleTableAddr(i);
        if (chan[i].useWave) {
          start=waveTableAddr(i);
          loop=start;
        } else if (chan[i].sample>=0 && chan[i].sample<parent->song.sampleLen) {
          start=sampleOff[chan[i].sample];
          end=MIN(start+MAX(s->lengthBRR+((s->loop && s->depth!=DIV_SAMPLE_DEPTH_BRR)?9:0),1),getSampleMemCapacity());
          loop=MAX(start,end-1);
          if (chan[i].audPos>0) {
            start=start+MIN(chan[i].audPos/16*9,end-start);
          }
          if (s->isLoopable()) {
            loop=((s->depth!=DIV_SAMPLE_DEPTH_BRR)?9:0)+start+((s->loopStart/16)*9);
          }
        } else {
          start=0;
          end=0;
          loop=0;
        }
        sampleMem[tabAddr+0]=start&0xff;
        sampleMem[tabAddr+1]=start>>8;
        sampleMem[tabAddr+2]=loop&0xff;
        sampleMem[tabAddr+3]=loop>>8;
        kon|=(1<<i);
        koff|=(1<<i);
        chan[i].keyOn=false;
      }
      if (chan[i].keyOff) {
        if (!chan[i].state.sus) {
          koff|=(1<<i);
        }
        chan[i].keyOff=false;
      }
      if (chan[i].freqChanged) {
        chWrite(i,2,chan[i].freq&0xff);
        chWrite(i,3,chan[i].freq>>8);
        chan[i].freqChanged=false;
      }
    }
  }
  if (koff!=0) {
    // TODO: improve
    if (antiClick) {
      for (int i=0; i<8; i++) {
        if (koff&(1<<i)) {
          chWrite(i,5,0);
          chWrite(i,7,0x9f);
          chan[i].shallWriteEnv=true;
        }
      }
      rWriteDelay(0x7e,0,64);
    }
    rWriteDelay(0x5c,koff,8);
  }
  if (writeControl) {
    unsigned char control=(noiseFreq&0x1f)|(echoOn?0:0x20);
    rWrite(0x6c,control);
    writeControl=false;
  }
  if (writeNoise) {
    unsigned char noiseBits=(
      (chan[0].noise?1:0)|
      (chan[1].noise?2:0)|
      (chan[2].noise?4:0)|
      (chan[3].noise?8:0)|
      (chan[4].noise?0x10:0)|
      (chan[5].noise?0x20:0)|
      (chan[6].noise?0x40:0)|
      (chan[7].noise?0x80:0)
    );
    rWrite(0x3d,noiseBits);
    writeNoise=false;
  }
  if (writePitchMod) {
    unsigned char pitchModBits=(
      (chan[0].pitchMod?1:0)|
      (chan[1].pitchMod?2:0)|
      (chan[2].pitchMod?4:0)|
      (chan[3].pitchMod?8:0)|
      (chan[4].pitchMod?0x10:0)|
      (chan[5].pitchMod?0x20:0)|
      (chan[6].pitchMod?0x40:0)|
      (chan[7].pitchMod?0x80:0)
    );
    rWrite(0x2d,pitchModBits);
    writePitchMod=false;
  }
  if (writeEcho) {
    unsigned char echoBits=(
      (chan[0].echo?1:0)|
      (chan[1].echo?2:0)|
      (chan[2].echo?4:0)|
      (chan[3].echo?8:0)|
      (chan[4].echo?0x10:0)|
      (chan[5].echo?0x20:0)|
      (chan[6].echo?0x40:0)|
      (chan[7].echo?0x80:0)
    );
    rWrite(0x4d,echoBits);
    writeEcho=false;
  }
  if (writeDryVol) {
    rWrite(0x0c,dryVolL);
    rWrite(0x1c,dryVolR);
    writeDryVol=false;
  }
  for (int i=0; i<8; i++) {
    if (chan[i].shallWriteEnv) {
      writeEnv(i);
      chan[i].shallWriteEnv=false;
    }
  }
  if (koff!=0) {
    rWriteDelay(0x5c,0,8);
  }
  for (int i=0; i<8; i++) {
    if (chan[i].shallWriteVol) {
      writeOutVol(i);
      chan[i].shallWriteVol=false;
    }
  }
  if (kon!=0) {
    rWrite(0x4c,kon);
  }
}

int DivPlatformSNES::dispatch(DivCommand c) {
  switch (c.cmd) {
    case DIV_CMD_NOTE_ON: {
      DivInstrument* ins=parent->getIns(chan[c.chan].ins,DIV_INS_SNES);
      if (ins->amiga.useWave) {
        chan[c.chan].useWave=true;
        chan[c.chan].sampleNote=DIV_NOTE_NULL;
        chan[c.chan].sampleNoteDelta=0;
        chan[c.chan].wtLen=ins->amiga.waveLen+1;
        chan[c.chan].pitchTable=&wavePitchTable[((chan[c.chan].wtLen>>4)-1)&15];
        if (chan[c.chan].insChanged) {
          if (chan[c.chan].wave<0) {
            chan[c.chan].wave=0;
          }
          chan[c.chan].ws.setWidth(chan[c.chan].wtLen);
          chan[c.chan].ws.changeWave1(chan[c.chan].wave);
        }
        chan[c.chan].ws.init(ins,chan[c.chan].wtLen,15,chan[c.chan].insChanged);
      } else {
        if (c.value!=DIV_NOTE_NULL) {
          chan[c.chan].sample=ins->amiga.getSample(c.value);
          chan[c.chan].pitchTable=samplePitchTable.get(chan[c.chan].sample);
          chan[c.chan].sampleNote=c.value;
          c.value=ins->amiga.getFreq(c.value);
          chan[c.chan].sampleNoteDelta=c.value-chan[c.chan].sampleNote;
        }
        chan[c.chan].useWave=false;
      }
      if (chan[c.chan].useWave || chan[c.chan].sample<0 || chan[c.chan].sample>=parent->song.sampleLen) {
        chan[c.chan].sample=-1;
      }
      if (chan[c.chan].insChanged) {
        chan[c.chan].state=ins->snes;
      }
      chan[c.chan].active=true;
      if (chan[c.chan].insChanged || chan[c.chan].state.sus) {
        chan[c.chan].shallWriteEnv=true;
      }
      if (c.value!=DIV_NOTE_NULL) {
        chan[c.chan].baseFreq=chan[c.chan].calcBaseFreq(c.value);
        chan[c.chan].freqChanged=true;
        chan[c.chan].note=c.value;
      }
      chan[c.chan].keyOn=true;
      chan[c.chan].macroInit(ins);
      // this is the fix. it needs testing.
      if (!parent->song.compatFlags.brokenOutVol && !chan[c.chan].std.vol.will) {
        if (chan[c.chan].outVol!=chan[c.chan].vol) chan[c.chan].shallWriteVol=true;
        chan[c.chan].outVol=chan[c.chan].vol;
      }
      chan[c.chan].insChanged=false;
      break;
    }
    case DIV_CMD_NOTE_OFF:
      chan[c.chan].active=false;
      chan[c.chan].keyOff=true;
      chan[c.chan].keyOn=false;
      if (chan[c.chan].state.sus) {
        chan[c.chan].shallWriteEnv=true;
      } else {
        chan[c.chan].macroInit(NULL);
      }
      break;
    case DIV_CMD_NOTE_OFF_ENV:
      chan[c.chan].active=false;
      chan[c.chan].keyOff=true;
      chan[c.chan].keyOn=false;
      if (chan[c.chan].state.sus) {
        chan[c.chan].shallWriteEnv=true;
      }
      chan[c.chan].std.release();
      break;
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
          chan[c.chan].outVol=c.value;
          chan[c.chan].shallWriteVol=true;
        }
      }
      break;
    case DIV_CMD_GET_VOLUME:
      return chan[c.chan].vol;
      break;
    case DIV_CMD_PANNING:
      chan[c.chan].panL=c.value>>1;
      chan[c.chan].panR=c.value2>>1;
      chan[c.chan].shallWriteVol=true;
      break;
    case DIV_CMD_PITCH:
      chan[c.chan].pitch=c.value;
      chan[c.chan].freqChanged=true;
      break;
    case DIV_CMD_WAVE:
      if (!chan[c.chan].useWave) break;
      chan[c.chan].wave=c.value;
      chan[c.chan].ws.changeWave1(chan[c.chan].wave);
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
        if (parent->song.compatFlags.resetMacroOnPorta) chan[c.chan].macroInit(parent->getIns(chan[c.chan].ins,DIV_INS_SNES));
      }
      chan[c.chan].inPorta=c.value;
      break;
    case DIV_CMD_SAMPLE_POS:
      chan[c.chan].audPos=c.value;
      chan[c.chan].setPos=true;
      break;
    case DIV_CMD_STD_NOISE_MODE:
      chan[c.chan].noise=c.value;
      writeNoise=true;
      break;
    case DIV_CMD_SNES_PITCH_MOD:
      chan[c.chan].pitchMod=c.value;
      writePitchMod=true;
      break;
    case DIV_CMD_SNES_INVERT:
      chan[c.chan].invertL=(c.value>>4);
      chan[c.chan].invertR=c.value&15;
      chan[c.chan].shallWriteVol=true;
      break;
    case DIV_CMD_SNES_GAIN:
      if (c.value&0x80) {
        switch (c.value&0x60) {
          case 0x00:
            chan[c.chan].state.gainMode=DivInstrumentSNES::GAIN_MODE_DEC_LINEAR;
            break;
          case 0x20:
            chan[c.chan].state.gainMode=DivInstrumentSNES::GAIN_MODE_DEC_LOG;
            break;
          case 0x40:
            chan[c.chan].state.gainMode=DivInstrumentSNES::GAIN_MODE_INC_LINEAR;
            break;
          case 0x60:
            chan[c.chan].state.gainMode=DivInstrumentSNES::GAIN_MODE_INC_INVLOG;
            break;
        }
        chan[c.chan].state.gain=c.value&31;
      } else {
        chan[c.chan].state.gainMode=DivInstrumentSNES::GAIN_MODE_DIRECT;
        chan[c.chan].state.gain=c.value&127;
      }
      if (!chan[c.chan].state.useEnv) chan[c.chan].shallWriteEnv=true;
      break;
    case DIV_CMD_STD_NOISE_FREQ:
      noiseFreq=c.value&0x1f;
      writeControl=true;
      break;
    case DIV_CMD_FM_AR:
      chan[c.chan].state.a=c.value&15;
      if (chan[c.chan].state.useEnv) chan[c.chan].shallWriteEnv=true;
      break;
    case DIV_CMD_FM_DR:
      chan[c.chan].state.d=c.value&7;
      if (chan[c.chan].state.useEnv) chan[c.chan].shallWriteEnv=true;
      break;
    case DIV_CMD_FM_SL:
      chan[c.chan].state.s=c.value&7;
      if (chan[c.chan].state.useEnv) chan[c.chan].shallWriteEnv=true;
      break;
    case DIV_CMD_FM_RR:
      chan[c.chan].state.r=c.value&0x1f;
      if (chan[c.chan].state.useEnv) chan[c.chan].shallWriteEnv=true;
      break;
    case DIV_CMD_SNES_ECHO:
      chan[c.chan].echo=c.value;
      writeEcho=true;
      break;
    case DIV_CMD_SNES_ECHO_DELAY: {
      echoDelay=c.value&15;
      unsigned char esa=0xf8-(echoDelay<<3);
      if (echoOn) {
        rWrite(0x6d,esa);
        rWrite(0x7d,echoDelay);
      }
      break;
    }
    case DIV_CMD_SNES_ECHO_ENABLE:
      echoOn=c.value;
      initEcho();
      break;
    case DIV_CMD_SNES_ECHO_FEEDBACK:
      echoFeedback=c.value;
      if (echoOn) {
        rWrite(0x0d,echoFeedback);
      }
      break;
    case DIV_CMD_SNES_ECHO_FIR:
      echoFIR[c.value&7]=c.value2;
      if (echoOn) {
        rWrite(0x0f+((c.value&7)<<4),echoFIR[c.value&7]);
      }
      break;
    case DIV_CMD_SNES_ECHO_VOL_LEFT:
      echoVolL=c.value;
      if (echoOn) {
        rWrite(0x2c,echoVolL);
      }
      break;
    case DIV_CMD_SNES_ECHO_VOL_RIGHT:
      echoVolR=c.value;
      if (echoOn) {
        rWrite(0x3c,echoVolR);
      }
      break;
    case DIV_CMD_SNES_GLOBAL_VOL_LEFT:
      dryVolL=c.value;
      writeDryVol=true;
      break;
    case DIV_CMD_SNES_GLOBAL_VOL_RIGHT:
      dryVolR=c.value;
      writeDryVol=true;
      break;
    case DIV_CMD_RAM_LOAD:
      if (c.value2==1) {
        sampleLoadIndex&=0x00ff;
        sampleLoadIndex|=(c.value&0xff)<<8;
      } else if (c.value2==0) {
        sampleLoadIndex&=0xff00;
        sampleLoadIndex|=(c.value&0xff);

        // start loading now
        if (sampleLoadIndex<parent->song.sampleLen) {
          DivSample* s=parent->getSample(sampleLoadIndex);

          sampleLoadLen=MIN(65535,s->lengthBRR+((s->loop && s->depth!=DIV_SAMPLE_DEPTH_BRR)?9:0));
          sampleLoadPos=0;
          sampleOff[sampleLoadIndex]=sampleLoadAddr;
          sampleLoadIndexEffective=sampleLoadIndex;
          logD("sample load ready for sample %d at $%.4x ($%.4x bytes)",sampleLoadIndex,sampleLoadAddr,sampleLoadLen);
        } else {
          logW("tried to load invalid sample %d!",sampleLoadIndex);
        }
      }
      break;
    case DIV_CMD_RAM_LOAD_ADDR:
      if (c.value2==1) {
        sampleLoadAddr&=0x00ff;
        sampleLoadAddr|=(c.value&0xff)<<8;
      } else if (c.value2==0) {
        sampleLoadAddr&=0xff00;
        sampleLoadAddr|=(c.value&0xff);
      }
      break;
    case DIV_CMD_GET_VOLMAX:
      return 127;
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

void DivPlatformSNES::updateWave(int ch) {
  // Due to the overflow bug in hardware's resampler, the written amplitude here is half of maximum
  unsigned short pos=waveTableAddr(ch);
  for (int i=0; i<chan[ch].wtLen/16; i++) {
    sampleMem[pos++]=0xb0;
    for (int j=0; j<8; j++) {
      int nibble1=(chan[ch].ws.output[i*16+j*2]-8)&15;
      int nibble2=(chan[ch].ws.output[i*16+j*2+1]-8)&15;
      sampleMem[pos++]=(nibble1<<4)|nibble2;
    }
  }
  sampleMem[pos-9]=0xb3; // mark loop
}

void DivPlatformSNES::writeOutVol(int ch) {
  int outL=0;
  int outR=0;
  if (!isMuted[ch]) {
    outL=(globalVolL*((chan[ch].outVol*chan[ch].panL)/127))/127;
    outR=(globalVolR*((chan[ch].outVol*chan[ch].panR)/127))/127;
    if (chan[ch].invertL) outL=-outL;
    if (chan[ch].invertR) outR=-outR;
  }
  chWrite(ch,0,outL);
  chWrite(ch,1,outR);
}

void DivPlatformSNES::writeEnv(int ch) {
  if (chan[ch].state.useEnv) {
    if (chan[ch].state.sus) {
      if (chan[ch].active) {
        chWrite(ch,5,chan[ch].state.a|(chan[ch].state.d<<4)|0x80);
        chWrite(ch,6,(chan[ch].state.s<<5)|(chan[ch].state.d2&31));
      } else {
        switch (chan[ch].state.sus) {
          case 1: // dec linear
            chWrite(ch,7,0x80|chan[ch].state.r);
            chWrite(ch,5,0);
            break;
          case 2: // dec exp
            chWrite(ch,7,0xa0|chan[ch].state.r);
            chWrite(ch,5,0);
            break;
          case 3: // update r
            chWrite(ch,6,(chan[ch].state.s<<5)|(chan[ch].state.r&31));
            break;
          default: // what?
            break;
        }
      }
    } else {
      chWrite(ch,5,chan[ch].state.a|(chan[ch].state.d<<4)|0x80);
      chWrite(ch,6,chan[ch].state.r|(chan[ch].state.s<<5));
    }
  } else {
    chWrite(ch,5,0);
    switch (chan[ch].state.gainMode) {
      case DivInstrumentSNES::GAIN_MODE_DIRECT:
        chWrite(ch,7,chan[ch].state.gain&127);
        break;
      case DivInstrumentSNES::GAIN_MODE_DEC_LINEAR:
        chWrite(ch,7,0x80|(chan[ch].state.gain&31));
        break;
      case DivInstrumentSNES::GAIN_MODE_INC_LINEAR:
        chWrite(ch,7,0xc0|(chan[ch].state.gain&31));
        break;
      case DivInstrumentSNES::GAIN_MODE_DEC_LOG:
        chWrite(ch,7,0xa0|(chan[ch].state.gain&31));
        break;
      case DivInstrumentSNES::GAIN_MODE_INC_INVLOG:
        chWrite(ch,7,0xe0|(chan[ch].state.gain&31));
        break;
    }
  }
}

void DivPlatformSNES::muteChannel(int ch, bool mute) {
  isMuted[ch]=mute;
  chan[ch].shallWriteVol=true;
}

void DivPlatformSNES::forceIns() {
  for (int i=0; i<8; i++) {
    chan[i].insChanged=true;
    chan[i].freqChanged=true;
    chan[i].sample=-1;
    if (chan[i].active && chan[i].useWave) {
      updateWave(i);
    }
    writeOutVol(i);
  }
  writeControl=true;
  writeNoise=true;
  writePitchMod=true;
  writeEcho=true;
  writeDryVol=true;
  initEcho();
}

SharedChannel* DivPlatformSNES::getChanState(int ch) {
  return &chan[ch];
}

DivMacroInt* DivPlatformSNES::getChanMacroInt(int ch) {
  return &chan[ch].std;
}

unsigned short DivPlatformSNES::getPan(int ch) {
  return (chan[ch].panL<<8)|chan[ch].panR;
}

void DivPlatformSNES::getPaired(int ch, std::vector<DivChannelPair>& ret) {
  if (chan[ch].pitchMod) {
    ret.push_back(DivChannelPair(_("mod"),(ch-1)&7));
  }
}

DivChannelModeHints DivPlatformSNES::getModeHints(int ch) {
  DivChannelModeHints ret;
  ret.count=1;
  ret.hint[0]="-";
  ret.type[0]=0;

  const SPC_DSP::voice_t* v=dsp.get_voice(ch);
  if (v!=NULL) {
    if (v->regs[5]&128) {
      switch (v->env_mode) {
        case SPC_DSP::env_attack:
          ret.hint[0]=ICON_FUR_ADSR_A;
          ret.type[0]=12;
          break;
        case SPC_DSP::env_decay:
          ret.hint[0]=ICON_FUR_ADSR_D;
          ret.type[0]=13;
          break;
        case SPC_DSP::env_sustain:
          ret.hint[0]=ICON_FUR_ADSR_S;
          ret.type[0]=14;
          break;
        case SPC_DSP::env_release:
          ret.hint[0]=ICON_FUR_ADSR_R;
          ret.type[0]=15;
          break;
      }
    } else {
      if (v->regs[7]&128) {
        switch (v->regs[7]&0x60) {
          case 0:
            ret.hint[0]=ICON_FUR_DEC_LINEAR;
            ret.type[0]=16;
            break;
          case 32:
            ret.hint[0]=ICON_FUR_DEC_EXP;
            ret.type[0]=17;
            break;
          case 64:
            ret.hint[0]=ICON_FUR_INC_LINEAR;
            ret.type[0]=18;
            break;
          case 96:
            ret.hint[0]=ICON_FUR_INC_BENT;
            ret.type[0]=19;
            break;
        }
      } else {
        ret.hint[0]=ICON_FUR_VOL_DIRECT;
        ret.type[0]=20;
      }
    }
  }
  
  return ret;
}

DivSamplePos DivPlatformSNES::getSamplePos(int ch) {
  if (ch>=8) return DivSamplePos();
  if (!chan[ch].active) return DivSamplePos();
  if (chan[ch].sample<0 || chan[ch].sample>=parent->song.sampleLen) return DivSamplePos();
  const SPC_DSP::voice_t* v=dsp.get_voice(ch);
  // TODO: fix?
  if (sampleMem[v->brr_addr&0xffff]==0) return DivSamplePos();
  return DivSamplePos(
    chan[ch].sample,
    ((v->brr_addr-sampleOff[chan[ch].sample])*16/9)+v->brr_offset,
    (chan[ch].freq*125)/16
  );
}

DivDispatchOscBuffer* DivPlatformSNES::getOscBuffer(int ch) {
  return oscBuf[ch];
}

unsigned char* DivPlatformSNES::getRegisterPool() {
  // get states from emulator
  for (int i=0; i<0x80; i+=0x10) {
    regPool[i+8]=dsp.read(i+8);
    regPool[i+9]=dsp.read(i+9);
  }
  regPool[0x7c]=dsp.read(0x7c); // ENDX
  return regPool;
}

int DivPlatformSNES::getRegisterPoolSize() {
  return 128;
}

void DivPlatformSNES::initEcho() {
  unsigned char esa=0xf8-(echoDelay<<3);
  unsigned char control=(noiseFreq&0x1f)|(echoOn?0:0x20);
  if (echoOn) {
    rWrite(0x6d,esa);
    rWrite(0x7d,echoDelay);
    rWrite(0x0d,echoFeedback);
    rWrite(0x2c,echoVolL);
    rWrite(0x3c,echoVolR);
    for (int i=0; i<8; i++) {
      rWrite(0x0f+(i<<4),echoFIR[i]);
    }
    rWrite(0x6c,control);
  } else {
    rWrite(0x2c,0);
    rWrite(0x3c,0);
    rWrite(0x6c,control);
    rWrite(0x7d,0);
    rWrite(0x6d,0xff);
  }

  for (DivMemoryEntry& i: memCompo.entries) {
    if (i.type==DIV_MEMORY_ECHO) {
      i.begin=(0xf800-echoDelay*2048);
    }
  }
  memCompo.used=sampleMemLen+echoDelay*2048;
}

void DivPlatformSNES::reset() {
  writes.clear();

  memcpy(sampleMem,copyOfSampleMem,65536);
  memcpy(sampleOff,sampleOffOrig,32768*sizeof(unsigned int));

  // compute a clean address for sample loading
  // skip past sample table and wavetable buffer
  sampleLoadAddr=sampleTableBase+8*4+8*9*16;

  sampleLoadLen=0;
  sampleLoadPos=0;
  sampleLoadIndex=0; // idle
  sampleLoadIndexEffective=0;

  dsp.init(sampleMem);
  dsp.set_output(NULL,0);
  dsp.setupInterpolation(!interpolationOff);

  memset(regPool,0,128);
  // this can't be 0 or channel 1 won't play
  // this can't be 0x100 either as that's used by SPC700 page 1 and the stack
  // this may not even be 0x200 as some space will be taken by the playback routine and variables
  // I hope 0x400 is good enough...
  sampleTableBase=0x400;
  rWrite(0x5d,sampleTableBase>>8);
  rWrite(0x0c,127); // global volume left
  rWrite(0x1c,127); // global volume right
  rWrite(0x6c,0); // get DSP out of reset
  for (int i=0; i<8; i++) {
    chan[i]=Channel();
    chan[i].pitchTable=&wavePitchTable[1]; // default
    chan[i].std.setEngine(parent);
    chan[i].ws.setEngine(parent);
    chan[i].ws.init(NULL,32,15);
    writeOutVol(i);
    chWrite(i,4,i); // source number
  }
  writeControl=false;
  writeNoise=false;
  writePitchMod=false;
  writeEcho=true;
  writeDryVol=false;

  dryVolL=127;
  dryVolR=127;

  echoDelay=initEchoDelay;
  echoFeedback=initEchoFeedback;
  echoFIR[0]=initEchoFIR[0];
  echoFIR[1]=initEchoFIR[1];
  echoFIR[2]=initEchoFIR[2];
  echoFIR[3]=initEchoFIR[3];
  echoFIR[4]=initEchoFIR[4];
  echoFIR[5]=initEchoFIR[5];
  echoFIR[6]=initEchoFIR[6];
  echoFIR[7]=initEchoFIR[7];
  echoVolL=initEchoVolL;
  echoVolR=initEchoVolR;
  echoOn=initEchoOn;
  
  for (int i=0; i<8; i++) {
    if (initEchoMask&(1<<i)) {
      chan[i].echo=true;
    }
  }

  initEcho();
}

int DivPlatformSNES::getOutputCount() {
  return 2;
}

bool DivPlatformSNES::hasSoftPan(int ch) {
  return true;
}

void DivPlatformSNES::notifyInsChange(int ins) {
  for (int i=0; i<8; i++) {
    if (chan[i].ins==ins) {
      chan[i].insChanged=true;
    }
  }
}

void DivPlatformSNES::notifyWaveChange(int wave) {
  for (int i=0; i<8; i++) {
    if (chan[i].useWave && chan[i].wave==wave) {
      chan[i].ws.changeWave1(wave);
      if (chan[i].active) {
        updateWave(i);
      }
    }
  }
}

void DivPlatformSNES::notifyInsDeletion(void* ins) {
  for (int i=0; i<8; i++) {
    chan[i].std.notifyInsDeletion((DivInstrument*)ins);
  }
}

void DivPlatformSNES::notifyPitchTable(int sample) {
  samplePitchTable.update<Channel>(chan,8,parent->song.tuning,chipClock,CHIP_FREQBASE,0x3fff,false,parent->song.compatFlags.linearPitch,sample);
  // check whether we should recalculate the wave pitch tables
  if (sample==-1) {
    for (int i=0; i<16; i++) {
      wavePitchTable[i].init(parent->song.tuning,chipClock,CHIP_FREQBASE*(1+i)/2.0,0x3fff,false,parent->song.compatFlags.linearPitch);
    }
  }
}

unsigned int DivPlatformSNES::getMaxFreq(int ch) {
  return 0x3fff;
}

void DivPlatformSNES::poke(unsigned int addr, unsigned short val) {
  rWrite(addr,val);
}

void DivPlatformSNES::poke(std::vector<DivRegWrite>& wlist) {
  for (DivRegWrite& i: wlist) rWrite(i.addr,i.val);
}

const void* DivPlatformSNES::getSampleMem(int index) {
  return index == 0 ? sampleMem : NULL;
}

size_t DivPlatformSNES::getSampleMemCapacity(int index) {
  return index == 0 ? (0xf800-echoDelay*2048) : 0;
}

size_t DivPlatformSNES::getSampleMemUsage(int index) {
  return index == 0 ? sampleMemLen : 0;
}

bool DivPlatformSNES::hasSamplePtrHeader(int index) {
  return true;
}

bool DivPlatformSNES::isSampleLoaded(int index, int sample) {
  if (index!=0) return false;
  if (sample<0 || sample>=getMaxSamples(index)) return false;
  return sampleLoaded[sample];
}

const DivMemoryComposition* DivPlatformSNES::getMemCompo(int index) {
  if (index!=0) return NULL;
  return &memCompo;
}

bool DivPlatformSNES::compileROMData(int index, DivObjectPool& pool) {
  switch (index) {
    case 0: { // sample data
      size_t size=MIN(sampleMemLen,65536)-sampleTableBase;
      unsigned char* ret=new unsigned char[size];
      memcpy(ret,&copyOfSampleMem[sampleTableBase],size);
      pool.push_back(DivObject(ret,size,DIV_OBJECT_CHIP_DATA,"SampleData"));

      return true;
      break;
    }
    case 1: { // chip-specific data
      // two tables (one low and one high)
      // 16 wave sizes, 1 fallback pitch table and one per sample
      size_t size=16+1+parent->song.sample.size();
      bool isWaveSizeUsed[16];
      memset(isWaveSizeUsed,0,16*sizeof(bool));

      // this is the default pitch table during reset(). it must always be present.
      isWaveSizeUsed[1]=true;

      // check which wave sizes are used (so we can skip unused pitch tables)
      for (DivInstrument* i: parent->song.ins) {
        if (i->amiga.useWave) {
          isWaveSizeUsed[(((i->amiga.waveLen+1)>>4)-1)&15]=true;
        }
      }

      // allocate the actual pitch tables
      DivObject objLow;
      DivObject objHigh;
      DivObject objShift;
      unsigned char* pitchTablesLow=new unsigned char[size];
      unsigned char* pitchTablesHigh=new unsigned char[size];
      unsigned char* pitchTablesShift=new unsigned char[size];

      memset(pitchTablesLow,0,size);
      memset(pitchTablesHigh,0,size);
      memset(pitchTablesShift,0,size);
      
      // fill in
      for (int i=0; i<16; i++) {
        if (isWaveSizeUsed[i]) {
          objLow.reloc.push_back(DivRelocInfo(i,pool.size(),DIV_RELOC_PTR_U16LSB));
          objHigh.reloc.push_back(DivRelocInfo(i,pool.size(),DIV_RELOC_PTR_U16MSB));
          wavePitchTable[i].compile(pool,DIV_PITCH_TABLE_LAYOUT_U16LE);
          pitchTablesShift[i]=wavePitchTable[i].shift;
        }
      }

      // compile sample pitch tables
      for (int i=-1; i<(int)parent->song.sample.size(); i++) {
        objLow.reloc.push_back(DivRelocInfo(i+17,pool.size(),DIV_RELOC_PTR_U16LSB));
        objHigh.reloc.push_back(DivRelocInfo(i+17,pool.size(),DIV_RELOC_PTR_U16MSB));
        samplePitchTable.get(i)->compile(pool,DIV_PITCH_TABLE_LAYOUT_U16LE,parent->song.compatFlags.linearPitch);
        pitchTablesShift[i+17]=samplePitchTable.get(i)->shift;
      }

      objLow.data=pitchTablesLow;
      objLow.len=size;
      objLow.type=DIV_OBJECT_PITCH_TABLE_LIST_LOW;

      objHigh.data=pitchTablesHigh;
      objHigh.len=size;
      objHigh.type=DIV_OBJECT_PITCH_TABLE_LIST_HIGH;

      objShift.data=pitchTablesShift;
      objShift.len=size;
      objShift.type=DIV_OBJECT_OCTAVE_SHIFT_LIST;

      pool.push_back(objLow);
      pool.push_back(objHigh);
      pool.push_back(objShift);
      
      // determine which is the highest sample we need to store in the sample table
      size_t maxSample=parent->song.sample.size();
      
      // allocate sample table
      DivObject objSampleStartLow;
      DivObject objSampleStartHigh;
      DivObject objSampleLoopLow;
      DivObject objSampleLoopHigh;
      unsigned char* sampleTableStartLow=new unsigned char[maxSample];
      unsigned char* sampleTableStartHigh=new unsigned char[maxSample];
      unsigned char* sampleTableLoopLow=new unsigned char[maxSample];
      unsigned char* sampleTableLoopHigh=new unsigned char[maxSample];
      for (size_t i=0; i<maxSample; i++) {
        DivSample* s=parent->song.sample[i];
        
        int start=sampleOff[i];
        int end=MIN(start+MAX(s->lengthBRR+((s->loop && s->depth!=DIV_SAMPLE_DEPTH_BRR)?9:0),1),getSampleMemCapacity());
        int loop=MAX(start,end-1);
        if (s->isLoopable()) {
          loop=((s->depth!=DIV_SAMPLE_DEPTH_BRR)?9:0)+start+((s->loopStart/16)*9);
        }
    
        sampleTableStartLow[i]=start&0xff;
        sampleTableStartHigh[i]=start>>8;
        sampleTableLoopLow[i]=loop&0xff;
        sampleTableLoopHigh[i]=loop>>8;
      }
      
      objSampleStartLow.data=sampleTableStartLow;
      objSampleStartLow.len=maxSample;
      objSampleStartLow.type=DIV_OBJECT_CHIP_DATA;
      objSampleStartLow.nameHint="SampleStartLow";
      
      objSampleStartHigh.data=sampleTableStartHigh;
      objSampleStartHigh.len=maxSample;
      objSampleStartHigh.type=DIV_OBJECT_CHIP_DATA;
      objSampleStartHigh.nameHint="SampleStartHigh";
      
      objSampleLoopLow.data=sampleTableLoopLow;
      objSampleLoopLow.len=maxSample;
      objSampleLoopLow.type=DIV_OBJECT_CHIP_DATA;
      objSampleLoopLow.nameHint="SampleLoopLow";
      
      objSampleLoopHigh.data=sampleTableLoopHigh;
      objSampleLoopHigh.len=maxSample;
      objSampleLoopHigh.type=DIV_OBJECT_CHIP_DATA;
      objSampleLoopHigh.nameHint="SampleLoopHigh";
      
      pool.push_back(objSampleStartLow);
      pool.push_back(objSampleStartHigh);
      pool.push_back(objSampleLoopLow);
      pool.push_back(objSampleLoopHigh);

      // allocate initial state
      unsigned char* initialState=new unsigned char[20];
      initialState[0]=globalVolL;
      initialState[1]=globalVolR;
      initialState[2]=initEchoOn?0:0x20;
      initialState[3]=initEchoVolL;
      initialState[4]=initEchoVolR;
      initialState[5]=initEchoFeedback;
      for (int i=0; i<8; i++) {
        initialState[6+i]=initEchoFIR[i];
      }
      initialState[14]=initEchoDelay;
      initialState[15]=127;
      initialState[16]=127;
      initialState[17]=0x10; // writeEcho on
      initialState[18]=initEchoMask;
      initialState[19]=0; // reserved
      
      pool.push_back(DivObject(initialState,20,DIV_OBJECT_CHIP_DATA,"InitState"));
      return true;
      break;
    }
  }
  return false;
}

void DivPlatformSNES::renderSamples(int sysID) {
  memset(copyOfSampleMem,0,65536);
  memset(sampleOff,0,32768*sizeof(unsigned int));
  memset(sampleOffOrig,0,32768*sizeof(unsigned int));
  memset(sampleLoaded,0,32768*sizeof(bool));
  
  // set the sample table base here as well just in case
  sampleTableBase=0x400;

  memCompo=DivMemoryComposition();
  memCompo.name="SPC/DSP Memory";

  memCompo.entries.push_back(DivMemoryEntry(DIV_MEMORY_RESERVED,"State",-1,0,sampleTableBase));
  memCompo.entries.push_back(DivMemoryEntry(DIV_MEMORY_RESERVED,"Channel Sample Pointers",-1,sampleTableBase,sampleTableBase+8*4));
  memCompo.entries.push_back(DivMemoryEntry(DIV_MEMORY_WAVE_RAM,"Wave RAM",-1,sampleTableBase+8*4,sampleTableBase+8*4+8*9*16));

  // skip past dir and wavetable buffer
  size_t memPos=sampleTableBase+8*4+8*9*16;

  // write samples
  for (int i=0; i<parent->song.sampleLen; i++) {
    DivSample* s=parent->song.sample[i];
    if (!s->renderOn[0][sysID]) {
      sampleOffOrig[i]=0;
      continue;
    }

    int length=s->lengthBRR+((s->loop && s->depth!=DIV_SAMPLE_DEPTH_BRR)?9:0);
    int actualLength=MIN((int)(getSampleMemCapacity()-memPos)/9*9,length);
    if (actualLength>0) {
      sampleOffOrig[i]=memPos;
      memcpy(&copyOfSampleMem[memPos],s->dataBRR,actualLength);
      // inject loop if needed
      if (s->loop) {
        copyOfSampleMem[memPos+actualLength-9]|=3;
      } else {
        copyOfSampleMem[memPos+actualLength-9]&=~3;
        copyOfSampleMem[memPos+actualLength-9]|=1;
      }
      memCompo.entries.push_back(DivMemoryEntry(DIV_MEMORY_SAMPLE,"Sample",i,memPos,memPos+actualLength));
      memPos+=actualLength;
    }
    if (actualLength<length) {
      // terminate the sample
      copyOfSampleMem[memPos-9]=1;
      logW("out of BRR memory for sample %d!",i);
      break;
    }
    sampleLoaded[i]=true;
  }
  sampleMemLen=memPos;

  // even if the delay is 0, the DSP will still operate the first buffer sample
  // so the ARAM buffer size becomes 4 bytes when the delay is 0
  memCompo.entries.push_back(DivMemoryEntry(DIV_MEMORY_ECHO,"Echo Buffer",-1,(0xf800-echoDelay*2048),echoDelay==0?0xf804:0xf800));

  memCompo.capacity=65536;
  memCompo.used=sampleMemLen+echoDelay*2048;
  memcpy(sampleMem,copyOfSampleMem,65536);
  memcpy(sampleOff,sampleOffOrig,32768*sizeof(unsigned int));
}

void DivPlatformSNES::setFlags(const DivConfig& flags) {
  globalVolL=127-flags.getInt("volScaleL",0);
  globalVolR=127-flags.getInt("volScaleR",0);

  initEchoOn=flags.getBool("echo",false);
  initEchoVolL=flags.getInt("echoVolL",127);
  initEchoVolR=flags.getInt("echoVolR",127);
  initEchoDelay=flags.getInt("echoDelay",0)&15;
  initEchoFeedback=flags.getInt("echoFeedback",0);

  initEchoFIR[0]=flags.getInt("echoFilter0",127);
  initEchoFIR[1]=flags.getInt("echoFilter1",0);
  initEchoFIR[2]=flags.getInt("echoFilter2",0);
  initEchoFIR[3]=flags.getInt("echoFilter3",0);
  initEchoFIR[4]=flags.getInt("echoFilter4",0);
  initEchoFIR[5]=flags.getInt("echoFilter5",0);
  initEchoFIR[6]=flags.getInt("echoFilter6",0);
  initEchoFIR[7]=flags.getInt("echoFilter7",0);

  initEchoMask=flags.getInt("echoMask",0);

  interpolationOff=flags.getBool("interpolationOff",false);
  antiClick=flags.getBool("antiClick",true);

  sampleLoadSpeed=CLAMP(flags.getInt("sampleLoadSpeed",512),1,8192);

  notifyPitchTable();
}

int DivPlatformSNES::init(DivEngine* p, int channels, int sugRate, const DivConfig& flags) {
  parent=p;
  samplePitchTable.init(parent);
  dumpWrites=false;
  skipRegisterWrites=false;
  sampleMemLen=0;
  chipClock=1024000;
  rate=chipClock/32;
  for (int i=0; i<8; i++) {
    oscBuf[i]=new DivDispatchOscBuffer;
    oscBuf[i]->setRate(rate);
    isMuted[i]=false;
  }
  setFlags(flags);
  reset();
  return 8;
}

void DivPlatformSNES::quit() {
  for (int i=0; i<8; i++) {
    delete oscBuf[i];
  }
}

// initialization of important arrays
DivPlatformSNES::DivPlatformSNES() {
  sampleOff=new unsigned int[32768];
  sampleOffOrig=new unsigned int[32768];
  sampleLoaded=new bool[32768];
}

DivPlatformSNES::~DivPlatformSNES() {
  delete[] sampleOff;
  delete[] sampleOffOrig;
  delete[] sampleLoaded;
  samplePitchTable.destroy<Channel>(chan,8);
}
