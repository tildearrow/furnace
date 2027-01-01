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

#ifndef _RF5C68_H
#define _RF5C68_H

#include "../dispatch.h"
#include "sound/rf5c68.h"

class DivPlatformRF5C68: public DivDispatch {
  struct Channel: public SharedChannel {
    unsigned int audPos;
    int sample, wave;
    int panning;
    bool setPos;
    int macroVolMul;
    Channel(bool linear=true):
      SharedChannel(255,linear),
      audPos(0),
      sample(-1),
      wave(-1),
      panning(255),
      setPos(false),
      macroVolMul(64) {}
  };
  Channel chan[8];
  DivDispatchOscBuffer* oscBuf[8];
  bool isMuted[8];
  DivPitchTableManager samplePitchTable;
  int chipType;
  unsigned char curChan;
  unsigned int* sampleOffRFC;
  unsigned int* sampleOffRFCOrig;
  bool* sampleLoaded;

  // we keep a copy of the sample load index in case the user pulls a silly and tries to change the upper byte while we're loading.
  unsigned short sampleLoadAddr;
  unsigned short sampleLoadIndex;
  unsigned short sampleLoadIndexEffective;
  unsigned short sampleLoadLen;
  unsigned int sampleLoadPos;
  unsigned short sampleLoadSpeed;

  unsigned char* sampleMem;
  unsigned char* sampleMemOrig;
  size_t sampleMemLen;
  rf5c68_device rf5c68;
  DivMemoryComposition memCompo;
  unsigned char regPool[144];
  friend void putDispatchChip(void*,int);
  friend void putDispatchChan(void*,int,int);

  public:
    void acquire(short** buf, size_t len);
    int dispatch(DivCommand c);
    SharedChannel* getChanState(int chan);
    DivMacroInt* getChanMacroInt(int ch);
    unsigned short getPan(int chan);
    DivDispatchOscBuffer* getOscBuffer(int chan);
    unsigned char* getRegisterPool();
    int getRegisterPoolSize();
    void softReset();
    void reset();
    void forceIns();
    void tick(bool sysTick=true);
    void muteChannel(int ch, bool mute);
    int getOutputCount();
    bool hasSoftPan(int ch);
    void setChipModel(int type);
    void notifyInsChange(int ins);
    void notifyWaveChange(int wave);
    void notifyInsDeletion(void* ins);
    void notifyPitchTable(int sample=-1);
    unsigned int getMaxFreq(int ch);
    void setFlags(const DivConfig& flags);
    void poke(unsigned int addr, unsigned short val);
    void poke(std::vector<DivRegWrite>& wlist);
    const char** getRegisterSheet();
    const void* getSampleMem(int index = 0);
    size_t getSampleMemCapacity(int index = 0);
    size_t getSampleMemUsage(int index = 0);
    bool isSampleLoaded(int index, int sample);
    const DivMemoryComposition* getMemCompo(int index);
    void renderSamples(int chipID);
    int init(DivEngine* parent, int channels, int sugRate, const DivConfig& flags);
    void quit();
    DivPlatformRF5C68();
    ~DivPlatformRF5C68();
  private:
    void chWrite(unsigned char ch, unsigned int addr, unsigned char val);
};

#endif
