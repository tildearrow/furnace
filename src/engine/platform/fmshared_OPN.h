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

#ifndef _FMSHARED_OPN_H
#define _FMSHARED_OPN_H

#include "fmsharedbase.h"
#include "../../../extern/opn/ym3438.h"
#include "sound/ymfm/ymfm_opn.h"

#include <initializer_list>

#include "ay.h"

#define PLEASE_HELP_ME(_targetChan,blk) \
  int boundaryBottom=parent->calcBaseFreq(chipClock,CHIP_FREQBASE,60,false); \
  int boundaryTop=parent->calcBaseFreq(chipClock,CHIP_FREQBASE,72,false); \
  int destFreq=NOTE_FNUM_BLOCK(c.value2,11,blk); \
  int newFreq; \
  bool return2=false; \
  if (_targetChan.portaPause) { \
    if (parent->song.compatFlags.oldOctaveBoundary) { \
      if ((_targetChan.portaPauseFreq&0xf800)>(_targetChan.baseFreq&0xf800)) { \
        _targetChan.baseFreq=((_targetChan.baseFreq&0x7ff)>>1)|(_targetChan.portaPauseFreq&0xf800); \
      } else { \
        _targetChan.baseFreq=((_targetChan.baseFreq&0x7ff)<<1)|(_targetChan.portaPauseFreq&0xf800); \
      } \
      c.value*=2; \
    } else { \
      _targetChan.baseFreq=_targetChan.portaPauseFreq; \
    } \
  } \
  if (destFreq>_targetChan.baseFreq) { \
    newFreq=_targetChan.baseFreq+c.value; \
    if (newFreq>=destFreq) { \
      newFreq=destFreq; \
      return2=true; \
    } \
  } else { \
    newFreq=_targetChan.baseFreq-c.value; \
    if (newFreq<=destFreq) { \
      newFreq=destFreq; \
      return2=true; \
    } \
  } \
  /* check for octave boundary */ \
  /* what the heck! */ \
  if (!_targetChan.portaPause) { \
    if ((newFreq&0x7ff)>boundaryTop && (newFreq&0xf800)<0x3800) { \
      if (parent->song.compatFlags.fbPortaPause) { \
        _targetChan.portaPauseFreq=(boundaryBottom)|((newFreq+0x800)&0xf800); \
        _targetChan.portaPause=true; \
        break; \
      } else { \
        newFreq=((newFreq&0x7ff)>>1)|((newFreq+0x800)&0xf800); \
      } \
    } \
    if ((newFreq&0x7ff)<boundaryBottom && (newFreq&0xf800)>0) { \
      if (parent->song.compatFlags.fbPortaPause) { \
        _targetChan.portaPauseFreq=newFreq=(boundaryTop-1)|((newFreq-0x800)&0xf800); \
        _targetChan.portaPause=true; \
        break; \
      } else { \
        newFreq=((newFreq&0x7ff)<<1)|((newFreq-0x800)&0xf800); \
      } \
    } \
  } \
  _targetChan.portaPause=false; \
  _targetChan.freqChanged=true; \
  _targetChan.baseFreq=newFreq; \
  if (return2) { \
    _targetChan.inPorta=false; \
    return 2; \
  }

#define IS_EXTCH_MUTED (isOpMuted[0] && isOpMuted[1] && isOpMuted[2] && isOpMuted[3])

class DivOPNInterface: public ymfm::ymfm_interface {
  int setA, setB;
  int countA, countB;

  public:
    void clock(int cycles=144);
    void ymfm_set_timer(uint32_t tnum, int32_t duration_in_clocks);
    DivOPNInterface():
      ymfm::ymfm_interface(),
      countA(0),
      countB(0) {}
};

enum OPNChannelType {
  OPN_CH_FM=0,
  OPN_CH_EXTCH,
  OPN_CH_PSG,
  OPN_CH_ADPCM_A, // or RSS
  OPN_CH_ADPCM_B,
  OPN_CH_FM_DAC,
  OPN_CH_CSM
};

/**
 * TODO: the big OPN refactor.
 * this class should be capable of handling:
 * - FM
 * - SSG (through DivPlatformAY)
 * - CSM
 * - ExtCh
 * - fixed rate samples, both RSS and customizable (ADPCM-A) type
 * - ADPCM-B
 * - software PCM (for OPN2 DAC)
 * the subclasses shall define which channels do what, and this class will do the heavy lifting.
 */

class DivPlatformOPN: public DivPlatformFMBase {
  protected:
    // register base addresses
    // the format is xxxxoocc, where:
    // - xxxx is the register
    // - oo is the operator (in 0, 2, 1, 3 order)
    // - cc is the channel (3 is not a valid channel)
    const unsigned short ADDR_MULT_DT=0x30;
    const unsigned short ADDR_TL=0x40;
    const unsigned short ADDR_RS_AR=0x50;
    const unsigned short ADDR_AM_DR=0x60;
    const unsigned short ADDR_DT2_D2R=0x70;
    const unsigned short ADDR_SL_RR=0x80;
    const unsigned short ADDR_SSG=0x90;
    // channel register format: xxxxxxcc
    const unsigned short ADDR_FREQ=0xa0;
    const unsigned short ADDR_FREQH=0xa4;
    const unsigned short ADDR_FB_ALG=0xb0;
    const unsigned short ADDR_LRAF=0xb4;

    // channel base addresses
    const unsigned short chanOffs[6]={
      0x00, 0x01, 0x02, 0x100, 0x101, 0x102
    };

    // channel indexes for the key-on register
    const unsigned char konOffs[6]={
      0, 1, 2, 4, 5, 6
    };

    // operator base addresses, in 0-2-1-3 order
    const unsigned short opOffs[4]={
      0x00, 0x04, 0x08, 0x0c
    };

    struct OPNChannel: public FMChannel {
      // SSG
      unsigned char psgMode, autoEnvNum, autoEnvDen;
      // ADPCM
      int sample, macroVolMul;

      // OPN2
      bool dacMode;
      int dacPeriod;
      int dacRate;
      unsigned int dacPos;
      int dacSample;
      int dacDelay;
      bool dacDirection;
      bool setPos;
      signed char dacOutput;

      OPNChannel(bool linear=true):
        FMChannel(linear),
        psgMode(1),
        autoEnvNum(0),
        autoEnvDen(0),
        sample(-1),
        macroVolMul(255),
        dacMode(false),
        dacPeriod(0),
        dacRate(0),
        dacPos(0),
        dacSample(-1),
        dacDelay(0),
        dacDirection(false),
        setPos(false),
        dacOutput(0) {}
    };

    struct OPNOpChannel: public SharedChannel {
      unsigned char freqH, freqL;
      int portaPauseFreq;
      signed char konCycles;
      unsigned char block;
      unsigned char pan;
      bool mask, hardReset;
      OPNOpChannel(bool linear=true):
        SharedChannel(0,linear),
        freqH(0),
        freqL(0),
        portaPauseFreq(0),
        konCycles(0),
        block(0),
        pan(3),
        mask(true),
        hardReset(false) {}
    };
    
    struct OPNChannelDef {
      OPNChannelType type;
      signed char subIndex;
      
      OPNChannelDef(OPNChannelType t, signed char sub):
        type(t),
        subIndex(sub) {}
    };
    
    enum OPNChipType {
      OPN_YM2203,
      OPN_YM2608,
      OPN_YM2610,
      OPN_YM2610B,
      OPN_YM2612
    };

    // shared channels
    OPNChannel chan[20];
    OPNChannel adpcmAChan[6];
    OPNChannel adpcmBChan[1];
    OPNChannel csmChanActual[1];
    DivDispatchOscBuffer* oscBuf[20];
    bool isMuted[20];
    bool isAMuted[6];
    bool isBMuted[1];

    // ExtCh mode
    OPNOpChannel opChan[4];
    bool isOpMuted[4];

    // OPN/OPNA/OPNB
    DivPlatformAY8910* ay;

    // ADPCM
    unsigned int* sampleOffA;
    unsigned int* sampleOffB;
    bool* sampleLoaded[2];
    unsigned char writeADPCMAOff, writeADPCMAOn, memConfig;
    int globalADPCMAVolume;

    // channel definitions
    OPNChannelType chTypes[20];
    signed char chSubIndexes[20];

    int extChanOffs, psgChanOffs, adpcmAChanOffs, adpcmBChanOffs, chanNum; // i really wanted to keep this constant...

    double fmFreqBase;
    unsigned int fmDivBase;
    unsigned int ayDiv;
    int tfxRate;
    unsigned char csmChan;
    unsigned char lfoValue;
    unsigned char lastExtChPan;
    unsigned char prescale;
    unsigned short ssgVol;
    unsigned short fmVol;
    bool extSys, extMode, noExtMacros, sharedExtBlock;
    bool fbAllOps;
    unsigned char useCombo;
    OPNChipType chipModel;

    int interruptSim;
    int interruptSimCycles;  

    DivConfig ayFlags;

    DivPitchTableManager dacSamplePitchTable;
    DivPitchTable csmPitchTable;

    friend void putDispatchChip(void*,int);
    friend void putDispatchChan(void*,int,int);

    double NOTE_ADPCMB(int note);
    double NOTE_ADPCMB2(int note);

    DivPlatformOPN(OPNChipType model, const std::initializer_list<OPNChannelDef>& chDef, double f=9437184.0, unsigned int d=72, unsigned int a=32, bool mono=false, bool rss=false):
      DivPlatformFMBase(),
      fmFreqBase(f),
      fmDivBase(d),
      ayDiv(a),
      lfoValue(0),
      lastExtChPan(3),
      prescale(0x2d),
      ssgVol(128),
      fmVol(256),
      extSys(false),
      extMode(false),
      noExtMacros(false),
      sharedExtBlock(false),
      fbAllOps(false),
      useCombo(0),
      chipModel(model),
      interruptSim(0),
      interruptSimCycles(0) {
      // ADPCM-related
      sampleOffA=new unsigned int[32768];
      sampleOffB=new unsigned int[32768];
      sampleLoaded[0]=new bool[32768];
      sampleLoaded[1]=new bool[32768];

      // these are temporary and will be removed once I get everything else working.
      bool foundExt=false;
      bool foundPSG=false;
      bool foundA=false;
      bool foundB=false;
      bool foundCSM=false;

      int index=0;
      for (const OPNChannelDef& i: chDef) {
        chTypes[index]=i.type;
        switch (chTypes[index]) {
          case OPN_CH_EXTCH:
            if (!foundExt) {
              extChanOffs=index;
              foundExt=true;
              extSys=true;
            }
            break;
          case OPN_CH_PSG:
            if (!foundPSG) {
              psgChanOffs=index;
              foundPSG=true;
            }
            break;
          case OPN_CH_ADPCM_A:
            if (!foundA) {
              adpcmAChanOffs=index;
              foundA=true;
            }
            break;
          case OPN_CH_ADPCM_B:
            if (!foundB) {
              adpcmBChanOffs=index;
              foundB=true;
            }
            break;
          case OPN_CH_CSM:
            if (!foundCSM) {
              csmChan=index;
              foundCSM=true;
            }
            break;
          default:
            break;
        }
        chSubIndexes[index++]=i.subIndex;
      }

      chanNum=index;
    }

    void commitState(int ch, DivInstrument* ins);
    void commitStateExt(int ch, DivInstrument* ins);

    int dispatchFM(DivCommand c);
    int dispatchOp(DivCommand c);
    int dispatchSSG(DivCommand c);
    int dispatchFMDAC(DivCommand c);
    int dispatchADPCMA(DivCommand c);
    int dispatchADPCMB(DivCommand c);
    int dispatchCSM(DivCommand c);

    void muteChannelFM(int ch, bool mute);

    virtual ~DivPlatformOPN() {
      delete[] sampleOffA;
      delete[] sampleOffB;
      delete[] sampleLoaded[0];
      delete[] sampleLoaded[1];
    }
  public:
    void tick(bool sysTick=true);
    int dispatch(DivCommand c);
    void setCombo(unsigned char combo);
    unsigned int getMaxFreq(int ch);
    int mapVelocity(int ch, float vel);
    float getGain(int ch, int vol);
    SharedChannel* getChanState(int chan);
    DivMacroInt* getChanMacroInt(int ch);
    unsigned short getPan(int chan);
    bool keyOffAffectsArp(int ch);
    bool keyOffAffectsPorta(int ch);
    void poke(unsigned int addr, unsigned short val);
    void poke(std::vector<DivRegWrite>& wlist);
    unsigned char* getRegisterPool();
    int getRegisterPoolSize();
    void softReset();
    virtual void reset();
    void forceIns();
    void muteChannel(int ch, bool mute);
    void notifyInsChange(int ins);
    void notifyInsDeletion(void* ins);
    void notifyPitchTable(int sample=-1);
    // call init() at the beginning of your init() function.
    virtual int init(DivEngine* parent, int channels, int sugRate, const DivConfig& flags);
    // call this quit() function at the very end.
    virtual void quit();
};

#endif
