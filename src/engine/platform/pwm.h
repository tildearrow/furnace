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

#ifndef _PWM_H
#define _PWM_H

#include "../dispatch.h"

class DivPlatformPWM: public DivDispatch {
  struct Channel: public SharedChannel {
    int audPos;
    int audSub;
    int sample;
    int panL, panR;
    bool setPos;
    Channel(bool linear=true):
      SharedChannel(255,linear),
      audPos(0),
      audSub(0),
      sample(-1),
      panL(255),
      panR(255),
      setPos(false) {}
  };
  Channel* chan;
  bool* isMuted;
  int chans;
  DivDispatchOscBuffer* oscBuf;

  struct PWMChip {
    unsigned short control;
    unsigned short length;
    unsigned short out0, out1;

    short cycle;

    struct FIFO {
      // is it 4?
      unsigned short in[4];
      unsigned char posIn, posOut;

      unsigned short get();
      void put(unsigned short val);
      void reset();

      FIFO():
        in{0},
        posIn(0),
        posOut(0) {}
    } fifo0, fifo1;

    void writeReg(unsigned char addr, unsigned short val);
    void reset();
    PWMChip():
      control(0),
      length(0),
      out0(0),
      out1(0),
      cycle(1) {}
  } pwm;

  DivPitchTableManager samplePitchTable;
  int outMax;
  int volMax;

  short lastOut0, lastOut1;

  friend void putDispatchChip(void*,int);
  friend void putDispatchChan(void*,int,int);

  void writeControl();

  public:
    void acquireDirect(blip_buffer_t** bb, size_t len);
    void postProcess(short* buf, int outIndex, size_t len, int sampleRate);
    int dispatch(DivCommand c);
    SharedChannel* getChanState(int chan);
    DivDispatchOscBuffer* getOscBuffer(int chan);
    void reset();
    void forceIns();
    void tick(bool sysTick=true);
    void muteChannel(int ch, bool mute);
    int getOutputCount();
    bool hasAcquireDirect();
    bool hasSoftPan(int ch);
    DivMacroInt* getChanMacroInt(int ch);
    unsigned short getPan(int chan);
    DivSamplePos getSamplePos(int ch);
    void setFlags(const DivConfig& flags);
    void notifyInsChange(int ins);
    void notifyInsDeletion(void* ins);
    void notifyPitchTable(int sample=-1);
    unsigned int getMaxFreq(int ch);
    int init(DivEngine* parent, int channels, int sugRate, const DivConfig& flags);
    void quit();
    DivPlatformPWM():
      chan(NULL), isMuted(NULL), chans(0) {}
};

#endif
