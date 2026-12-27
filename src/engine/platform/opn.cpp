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

// opn.cpp: implementation of DivPlatformOPN.
// handles OPN family chips (except emulation).

#include "fmshared_OPN.h"
#include "../engine.h"

// DivOPNInterface - required by ymfm

// sets timers.
void DivOPNInterface::ymfm_set_timer(uint32_t tnum, int32_t duration_in_clocks) {
  if (tnum==1) { // timer B
    setB=duration_in_clocks;
  } else if (tnum==0) { // timer A
    setA=duration_in_clocks;
  }
}

void DivOPNInterface::clock(int cycles) {
  // run timer A
  if (setA>=0) {
    countA-=cycles;
    if (countA<0) {
      m_engine->engine_timer_expired(0);
      countA+=setA;
    }
  }

  // run timer B
  if (setB>=0) {
    countB-=cycles;
    if (countB<0) {
      m_engine->engine_timer_expired(1);
      countB+=setB;
    }
  }
}

// these must be set because we still use legacy calcBaseFreq/calcFreq.
// fmFreqBase and fmDivBase may change due to YM2203/YM2608's prescaler feature.
#define CHIP_FREQBASE fmFreqBase
#define CHIP_DIVIDER fmDivBase

// calculate base freq for ADPCM-B channel.
double DivPlatformOPN::NOTE_ADPCMB(int note) {
  // check whether sample is in range
  if (adpcmBChan[0].sample>=0 && adpcmBChan[0].sample<parent->song.sampleLen) {
    // calculate frequency base and compute base frequency
    double off=65535.0*(double)(parent->getSample(adpcmBChan[0].sample)->centerRate)/parent->getCenterRate();
    return parent->calcBaseFreq((double)chipClock/144,off,note,false);
  }
  return 0;
}

// same as NOTE_ADPCMB, but also detects and works with raw notes.
double DivPlatformOPN::NOTE_ADPCMB2(int note) {
  adpcmBChan[0].rawFreq=note&DIV_NOTE_RAW_FLAG;
  if (adpcmBChan[0].rawFreq) {
    return note&(~DIV_NOTE_RAW_FLAG);
  }
  return NOTE_ADPCMB(note);
}

// register addresses for ExtCh operator frequencies
static int opChanOffsL[4]={
  0xa9, 0xaa, 0xa8, 0xa2
};

// high byte of the above
static int opChanOffsH[4]={
  0xad, 0xae, 0xac, 0xa6
};

// run a tick.
void DivPlatformOPN::tick(bool sysTick) {
  // keep track of elapsed cycles before a hard reset.
  // each write adds one to this counter, which determines how long we have to wait after key off.
  int hardResetElapsed=0;
  bool mustHardReset=false;

  ///
  /// - SSG -
  ///
  // TODO: this happens early on YM2203, and after ADPCM-B on all other chips. why?
  if (chipModel!=OPN_YM2612) {
    // run the DivPlatformAY and collect its writes
    ay->tick(sysTick);
    ay->flushWrites();
    // send writes to the queue
    for (DivRegWrite& i: ay->getRegisterWrites()) {
      if (i.addr>15) continue;
      immWrite(i.addr&15,i.val);
    }
    ay->getRegisterWrites().clear();
  }
  
  // YM2612 DAC interrupt simulation
  // enable interrupt on each tick
  if (sysTick) {
    interruptSim=interruptSimCycles;
  }

  ///
  /// - ExtCh (pre) -
  ///
  // CHIP COMPAT: disable macros on ExtCh
  // - this is because Furnace did not support macros in ExtCh until 0.6 or so.
  if (extMode && !noExtMacros) for (int i=0; i<4; i++) {
    // run macros and check for phase reset macro
    opChan[i].std.next();

    // we do this early to have our operator write mask ahead of time
    if (opChan[i].std.phaseReset.had) {
      if (opChan[i].std.phaseReset.val==1 && opChan[i].active) {
        opChan[i].keyOn=true;
      }
    }
  }

  // ExtCh write mask
  if (extMode) {
    // now prepare the write mask
    bool writeSomething=false;
    unsigned char writeMask=2;
    // once per operator
    for (int i=0; i<4; i++) {
      writeMask|=(unsigned char)(opChan[i].mask && opChan[i].active)<<(4+i);
      // both key on and off set the mask.
      // key off must precede a key on.
      if (opChan[i].keyOn || opChan[i].keyOff) {
        writeSomething=true;
        writeMask&=~(1<<(4+i));
        opChan[i].keyOff=false;
      }
      // if hard reset is enabled, set release to fastest
      // the envelope shall be fully reset after ~2ms from key off
      if (opChan[i].hardReset && opChan[i].keyOn) {
        mustHardReset=true;
        unsigned short baseAddr=chanOffs[2]|opOffs[i];
        immWrite(baseAddr+ADDR_SL_RR,0x0f);
        // keep track of each immWrite() to ensure consistent wait time
        hardResetElapsed++;
      }
    }
    // if we have a mask
    if (writeSomething) {
      // invert the mask if CSM is enabled
      // why? because CSM only triggers when key is off (and that's not so intuitive)
      if (csmChan[0].active) {
        writeMask^=0xf0;
      }
      // write our key off
      immWrite(0x28,writeMask);
    }
  }

  // process all ExtCh macros
  if (extMode && !noExtMacros) for (int i=0; i<4; i++) {
    // volume macro
    if (opChan[i].std.vol.had) {
      opChan[i].outVol=VOL_SCALE_LOG_BROKEN(opChan[i].vol,MIN(127,opChan[i].std.vol.val),127);
      // write operator volume
      unsigned short baseAddr=chanOffs[2]|opOffs[orderedOps[i]];
      DivInstrumentFM::Operator& op=chan[2].state.op[orderedOps[i]];
      if (isOpMuted[i]) {
        rWrite(baseAddr+ADDR_TL,127);
      } else {
        rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,opChan[i].outVol&0x7f,127));
      }
    }

    // arp macro
    if (NEW_ARP_STRAT) {
      opChan[i].handleArp();
    } else if (opChan[i].std.arp.had && !opChan[i].rawFreq) {
      if (!opChan[i].inPorta) {
        opChan[i].baseFreq=NOTE_FNUM_BLOCK(parent->calcArp(opChan[i].note,opChan[i].std.arp.val),11,sharedExtBlock?chan[2].state.block:opChan[i].block);
      }
      opChan[i].freqChanged=true;
    }

    // pitch macro
    if (opChan[i].std.pitch.had) {
      if (opChan[i].std.pitch.mode) {
        opChan[i].pitch2+=opChan[i].std.pitch.val;
        CLAMP_VAR(opChan[i].pitch2,-1048576,1048575);
      } else {
        opChan[i].pitch2=opChan[i].std.pitch.val;
      }
      opChan[i].freqChanged=true;
    }

    // the following macros affect the entire channel.
    // algorithm macro
    if (opChan[i].std.alg.had) {
      // write to channel 3 state
      chan[2].state.alg=opChan[i].std.alg.val;
      rWrite(chanOffs[2]+ADDR_FB_ALG,(chan[2].state.alg&7)|(chan[2].state.fb<<3));

      // COMPAT FLAG: wack FM algorithm macro
      // before 0.5.5, the alg macro wouldn't update the TL of all operators.
      // since volume also affects TL, we need to update every op.
      if (!parent->song.compatFlags.algMacroBehavior) for (int j=0; j<4; j++) {
        unsigned short baseAddr=chanOffs[2]|opOffs[j];
        DivInstrumentFM::Operator& op=chan[2].state.op[j];
        if (isOpMuted[j] || !op.enable) {
          rWrite(baseAddr+0x40,127);
        } else {
          rWrite(baseAddr+0x40,127-VOL_SCALE_LOG_BROKEN(127-op.tl,opChan[j].outVol&0x7f,127));
        }
      }
    }

    // CHIP COMPAT: feedback set by any operator
    // - when enabled, any op channel may set feedback.
    // - otherwise, only operator 1 is able to change feedback.
    if (i==0 || fbAllOps) {
      // feedback macro
      if (opChan[i].std.fb.had) {
        // write to channel 3 state
        chan[2].state.fb=opChan[i].std.fb.val;
        rWrite(chanOffs[2]+ADDR_FB_ALG,(chan[2].state.alg&7)|(chan[2].state.fb<<3));
      }
    }

    // these are LFO-related macros. YM2203 didn't have LFO.
    if (chipModel!=OPN_YM2203) {
      // FMS macro
      if (opChan[i].std.fms.had) {
        // write to channel 3 state
        chan[2].state.fms=opChan[i].std.fms.val;
        rWrite(chanOffs[2]+ADDR_LRAF,(IS_EXTCH_MUTED?0:(opChan[i].pan<<6))|(chan[2].state.fms&7)|((chan[2].state.ams&3)<<4));
      }

      // AMS macro
      if (opChan[i].std.ams.had) {
        // write to channel 3 state
        chan[2].state.ams=opChan[i].std.ams.val;
        rWrite(chanOffs[2]+ADDR_LRAF,(IS_EXTCH_MUTED?0:(opChan[i].pan<<6))|(chan[2].state.fms&7)|((chan[2].state.ams&3)<<4));
      }

      // LFO speed macro (global)
      if (opChan[i].std.ex3.had) {
        lfoValue=(opChan[i].std.ex3.val>7)?0:(8|(opChan[i].std.ex3.val&7));
        rWrite(0x22,lfoValue);
      }

      // panning macro
      if (opChan[i].std.panL.had) {
        opChan[i].pan=opChan[i].std.panL.val&3;

        // COMPAT FLAG: ExtCh channel status shared among operators
        // - each op channel keeps track of its own panning state.
        // - however, panning is a channel-wide register.
        // - when enabled, the state is synchronized across operators to prevent spurious bugs when unmuting channels/forcing instrument.
        // - this flag is inverted in the GUI.
        if (parent->song.compatFlags.sharedExtStat) {
          // synchronize panning across all ops
          for (int j=0; j<4; j++) {
            if (i==j) continue;
            opChan[j].pan=opChan[i].pan;
          }
        }
        // write panning
        rWrite(chanOffs[2]+ADDR_LRAF,(IS_EXTCH_MUTED?0:(opChan[i].pan<<6))|(chan[2].state.fms&7)|((chan[2].state.ams&3)<<4));
      }
    }

    // these are operator parameter macros.
    unsigned short baseAddr=chanOffs[2]|opOffs[orderedOps[i]];
    DivInstrumentFM::Operator& op=chan[2].state.op[orderedOps[i]];
    DivMacroInt::IntOp& m=opChan[i].std.op[orderedOps[i]];

    // AM macro
    if (m.am.had) {
      op.am=m.am.val;
      rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
    }
    // AR macro
    if (m.ar.had) {
      op.ar=m.ar.val;
      rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
    }
    // DR macro
    if (m.dr.had) {
      op.dr=m.dr.val;
      rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
    }
    // MULT macro
    if (m.mult.had) {
      op.mult=m.mult.val;
      rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
    }
    // RR macro
    if (m.rr.had) {
      op.rr=m.rr.val;
      rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
    }
    // SL macro
    if (m.sl.had) {
      op.sl=m.sl.val;
      rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
    }
    // TL macro
    if (m.tl.had) {
      op.tl=m.tl.val;
      // update channel volume
      if (isOpMuted[i]) {
        rWrite(baseAddr+ADDR_TL,127);
      } else {
        rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,opChan[i].outVol&0x7f,127));
      }
    }
    // RS macro
    if (m.rs.had) {
      op.rs=m.rs.val;
      rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
    }
    // DT macro
    if (m.dt.had) {
      op.dt=m.dt.val;
      rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
    }
    // D2R macro
    if (m.d2r.had) {
      op.d2r=m.d2r.val;
      rWrite(baseAddr+ADDR_DT2_D2R,op.d2r&31);
    }
    // SSG-EG macro
    if (m.ssg.had) {
      op.ssgEnv=m.ssg.val;
      rWrite(baseAddr+ADDR_SSG,op.ssgEnv&15);
    }
  }

  ///
  /// - FM -
  ///
  // we run 7 channels (one for DualPCM)
  for (int i=0; i<7; i++) {
    // skip processing if we're in ExtCh mode
    if (i==2 && extMode) continue;

    // run macros
    chan[i].std.next();

    // process macros
    // volume macro
    if (chan[i].std.vol.had) {
      int inVol=chan[i].std.vol.val;
      // in sample mode we move the volume macro up by 63 units, since Generic Sample volume macro range is 0-64.
      if (chan[i].dacMode && inVol>0) {
        inVol+=63;
      }
      // set output volume
      chan[i].outVol=VOL_SCALE_LOG_BROKEN(chan[i].vol,MIN(127,inVol),127);
      // update operator TL (only on valid channels)
      if (i<6) for (int j=0; j<4; j++) {
        unsigned short baseAddr=chanOffs[i]|opOffs[j];
        DivInstrumentFM::Operator& op=chan[i].state.op[j];
        // if muted, set TL to lowest
        if (isMuted[i] || !op.enable) {
          rWrite(baseAddr+ADDR_TL,127);
        } else {
          // KVS is "key velocity sensitivity".
          // in Furnace it is a single off/on/auto value which controls how will an operator react to volume changes:
          // - if set to ON, op TL is always scaled with volume.
          // - if set to OFF, op TL is not scaled.
          // - if set to AUTO (default), op TL is scaled only if it is a carrier.
          if (KVS(i,j)) {
            rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[i].outVol&0x7f,127));
          } else {
            rWrite(baseAddr+ADDR_TL,op.tl);
          }
        }
      }
    }

    // arp macro
    // sample mode uses a different logic for frequency calculation...
    if (i>=5 && chan[i].dacMode) {
      // sample mode
      if (NEW_ARP_STRAT) {
        chan[i].handleArp();
      } else if (chan[i].std.arp.had && !chan[i].rawFreq) {
        if (!chan[i].inPorta) {
          chan[i].baseFreq=parent->calcBaseFreq(1,1,parent->calcArp(chan[i].note,chan[i].std.arp.val),false);
        }
        chan[i].freqChanged=true;
      }
    } else {
      // FM mode
      if (NEW_ARP_STRAT) {
        chan[i].handleArp();
      } else if (chan[i].std.arp.had && !chan[i].rawFreq) {
        if (!chan[i].inPorta) {
          chan[i].baseFreq=NOTE_FNUM_BLOCK(parent->calcArp(chan[i].note,chan[i].std.arp.val),11,chan[i].state.block);
        }
        chan[i].freqChanged=true;
      }
    }

    // panning macro (not on YM2203 which is mono)
    if (chipModel!=OPN_YM2203) {
      // channels after FM channel 6 are virtual and used for software PCM modes
      // we limit the max channel to 6
      if (i>=5 && chan[i].dacMode) {
        if (chan[i].std.panL.had) {
          chan[5].pan&=1;
          chan[5].pan|=chan[i].std.panL.val?2:0;
        }
        if (chan[i].std.panR.had) {
          chan[5].pan&=2;
          chan[5].pan|=chan[i].std.panR.val?1:0;
        }
        if (chan[i].std.panL.had || chan[i].std.panR.had) {
          rWrite(chanOffs[5]+ADDR_LRAF,(isReallyMuted(i)?0:(chan[5].pan<<6))|(chan[5].state.fms&7)|((chan[5].state.ams&3)<<4));
        }
      } else {
        if (chan[i].std.panL.had) {
          chan[i].pan=chan[i].std.panL.val&3;
          // I don't know why is this comparison here. it seems to always be true.
          if (i<6) {
            rWrite(chanOffs[i]+ADDR_LRAF,(isReallyMuted(i)?0:(chan[i].pan<<6))|(chan[i].state.fms&7)|((chan[i].state.ams&3)<<4));
          }
        }
      }
    }

    // pitch macro
    if (chan[i].std.pitch.had) {
      if (chan[i].std.pitch.mode) {
        chan[i].pitch2+=chan[i].std.pitch.val;
        CLAMP_VAR(chan[i].pitch2,-1048576,1048575);
      } else {
        chan[i].pitch2=chan[i].std.pitch.val;
      }
      chan[i].freqChanged=true;
    }

    // phase reset macro (sample)
    if (i>=5 && chan[i].std.phaseReset.had) {
      if (chan[i].std.phaseReset.val==1 && chan[i].dacMode) {
        // retrigger the sample
        chan[i].dacPos=0;
      }
    }

    // stop here if we're in a software PCM channel. the rest of macros are FM-only.
    if (i>=6) continue;

    // phase reset macro (FM)
    if (chan[i].std.phaseReset.had) {
      if (chan[i].std.phaseReset.val==1 && chan[i].active) {
        // key on resets phase
        chan[i].keyOn=true;
      }
    }

    // algorithm macro
    if (chan[i].std.alg.had) {
      chan[i].state.alg=chan[i].std.alg.val;
      rWrite(chanOffs[i]+ADDR_FB_ALG,(chan[i].state.alg&7)|(chan[i].state.fb<<3));
      // COMPAT FLAG: wack FM algorithm macro
      // before 0.5.5, the alg macro wouldn't update the TL of all operators.
      // since volume also affects TL, we need to update every op.
      if (!parent->song.compatFlags.algMacroBehavior) for (int j=0; j<4; j++) {
        unsigned short baseAddr=chanOffs[i]|opOffs[j];
        DivInstrumentFM::Operator& op=chan[i].state.op[j];
        if (isMuted[i] || !op.enable) {
          rWrite(baseAddr+ADDR_TL,127);
        } else {
          // KVS is "key velocity sensitivity".
          // in Furnace it is a single off/on/auto value which controls how will an operator react to volume changes:
          // - if set to ON, op TL is always scaled with volume.
          // - if set to OFF, op TL is not scaled.
          // - if set to AUTO (default), op TL is scaled only if it is a carrier.
          if (KVS(i,j)) {
            rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[i].outVol&0x7f,127));
          } else {
            rWrite(baseAddr+ADDR_TL,op.tl);
          }
        }
      }
    }

    // feedback macro
    if (chan[i].std.fb.had) {
      chan[i].state.fb=chan[i].std.fb.val;
      rWrite(chanOffs[i]+ADDR_FB_ALG,(chan[i].state.alg&7)|(chan[i].state.fb<<3));
    }

    // LFO-related macros
    // YM2203 lacks LFO so we ignore these there
    if (chipModel!=OPN_YM2203) {
      // FMS macro
      if (chan[i].std.fms.had) {
        chan[i].state.fms=chan[i].std.fms.val;
        rWrite(chanOffs[i]+ADDR_LRAF,(isReallyMuted(i)?0:(chan[i].pan<<6))|(chan[i].state.fms&7)|((chan[i].state.ams&3)<<4));
      }
      // AMS macro
      if (chan[i].std.ams.had) {
        chan[i].state.ams=chan[i].std.ams.val;
        rWrite(chanOffs[i]+ADDR_LRAF,(isReallyMuted(i)?0:(chan[i].pan<<6))|(chan[i].state.fms&7)|((chan[i].state.ams&3)<<4));
      }
      // LFO speed
      if (chan[i].std.ex3.had) {
        lfoValue=(chan[i].std.ex3.val>7)?0:(8|(chan[i].std.ex3.val&7));
        rWrite(0x22,lfoValue);
      }
    }

    // operator mask macro
    if (chan[i].std.ex4.had && chan[i].active) {
      chan[i].opMask=chan[i].std.ex4.val&15;
      // schedule a write to the key on register since the op mask changed
      chan[i].opMaskChanged=true;
    }

    // these are operator macros.
    for (int j=0; j<4; j++) {
      unsigned short baseAddr=chanOffs[i]|opOffs[j];
      DivInstrumentFM::Operator& op=chan[i].state.op[j];
      DivMacroInt::IntOp& m=chan[i].std.op[j];

      // AM macro
      if (m.am.had) {
        op.am=m.am.val;
        rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
      }
      // AR macro
      if (m.ar.had) {
        op.ar=m.ar.val;
        rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
      }
      // DR macro
      if (m.dr.had) {
        op.dr=m.dr.val;
        rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
      }
      // MULT macro
      if (m.mult.had) {
        op.mult=m.mult.val;
        rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
      }
      // RR macro
      if (m.rr.had) {
        op.rr=m.rr.val;
        rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
      }
      // SL macro
      if (m.sl.had) {
        op.sl=m.sl.val;
        rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
      }
      // TL macro
      if (m.tl.had) {
        op.tl=m.tl.val;
        if (isMuted[i] || !op.enable) {
          rWrite(baseAddr+ADDR_TL,127);
        } else {
          // KVS is "key velocity sensitivity".
          // in Furnace it is a single off/on/auto value which controls how will an operator react to volume changes:
          // - if set to ON, op TL is always scaled with volume.
          // - if set to OFF, op TL is not scaled.
          // - if set to AUTO (default), op TL is scaled only if it is a carrier.
          if (KVS(i,j)) {
            rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[i].outVol&0x7f,127));
          } else {
            rWrite(baseAddr+ADDR_TL,op.tl);
          }
        }
      }
      // RS macro
      if (m.rs.had) {
        op.rs=m.rs.val;
        rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
      }
      // DT macro
      if (m.dt.had) {
        op.dt=m.dt.val;
        rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
      }
      // D2R macro
      if (m.d2r.had) {
        op.d2r=m.d2r.val;
        rWrite(baseAddr+ADDR_DT2_D2R,op.d2r&31);
      }
      // SSG macro
      if (m.ssg.had) {
        op.ssgEnv=m.ssg.val;
        rWrite(baseAddr+ADDR_SSG,op.ssgEnv&15);
      }
    }
  }

  // flush pending writes
  // caching writes eliminates duplicate writes to parameter registers.
  // TODO: we flush starting from 16 on non-OPN2 chips. why?
  for (int i=0; i<((chipModel==OPN_YM2203)?256:512); i++) {
    if (pendingWrites[i]!=oldWrites[i]) {
      // YM2612 special case...
      // COMPAT FLAG: disable DAC when sample ends
      // if we are enabling DAC mode, and the compat flag is off, we must key off to stop the sample.
      if (chipModel==OPN_YM2612 && i==0x2b && pendingWrites[i]!=0 && !parent->song.compatFlags.brokenDACMode) {
        if (chan[5].keyOn) chan[5].keyOn=false;
        chan[5].keyOff=true;
      }

      // issue a write
      immWrite(i,pendingWrites[i]&0xff);
      oldWrites[i]=pendingWrites[i];
    }
  }

  // write pending key off and hard reset
  for (int i=0; i<6; i++) {
    // ignore the ExtCh channel if we're in ExtCh mode
    if (i==2 && extMode) continue;

    // key off must precede a key on.
    if (chan[i].keyOn || chan[i].keyOff) {
      // write key off
      immWrite(0x28,0x00|konOffs[i]);
      // process hard reset
      if (chan[i].hardReset && chan[i].keyOn) {
        mustHardReset=true;
        // if hard reset is enabled, set release to fastest
        // the envelope shall be fully reset after ~2ms from key off
        for (int j=0; j<4; j++) {
          unsigned short baseAddr=chanOffs[i]|opOffs[j];
          immWrite(baseAddr+ADDR_SL_RR,0x0f);
          hardResetElapsed++;
        }
      }
      chan[i].keyOff=false;
    }
  }

  // handle frequency changes and key on
  for (int i=0; i<7; i++) {
    // skip ExtCh if enabled
    if (i==2 && extMode) continue;

    if (chan[i].freqChanged) {
      // in raw frequency mode we pass the base freq and add the pitch
      // TODO: wait! there is a typo!
      // pitch should be pitch2, right?!
      if (chan[i].rawFreq) {
        chan[i].freq=(chan[i].baseFreq+chan[i].pitch)&0x3fff;
      } else if (parent->song.compatFlags.linearPitch) {
        // linear pitch. use calcFreq.
        chan[i].freq=parent->calcFreq(chan[i].baseFreq,chan[i].pitch,chan[i].fixedArp?chan[i].baseNoteOverride:chan[i].arpOff,chan[i].fixedArp,false,2,chan[i].pitch2,chipClock,CHIP_FREQBASE,11,chan[i].state.block);
      } else {
        // the situation gets a bit complicated in non-linear pitch...
        int fNum=parent->calcFreq(chan[i].baseFreq&0x7ff,chan[i].pitch,chan[i].fixedArp?chan[i].baseNoteOverride:chan[i].arpOff,chan[i].fixedArp,false,2,chan[i].pitch2,chipClock,CHIP_FREQBASE,11);
        // take the block from the base frequency
        int block=(chan[i].baseFreq&0xf800)>>11;
        if (fNum<0) fNum=0;
        // increase the block if the frequency is too high (and shift freq)
        if (fNum>2047) {
          while (block<7) {
            fNum>>=1;
            block++;
          }
          if (fNum>2047) fNum=2047;
        }
        // re-compose our frequency
        chan[i].freq=(block<<11)|fNum;
      }
      // clamp frequency in normal freq mode
      if (!chan[i].rawFreq) {
        if (chan[i].freq>0x3fff) chan[i].freq=0x3fff;
      }

      // write frequency (FM channels only)
      if (i<6) {
        immWrite(chanOffs[i]+ADDR_FREQH,chan[i].freq>>8);
        immWrite(chanOffs[i]+ADDR_FREQ,chan[i].freq&0xff);
        hardResetElapsed+=2;
      }

      // handle sample mode
      if (chan[i].dacMode) {
        // calculate frequency multiplier
        double off=1.0;
        if (chan[i].dacSample>=0 && chan[i].dacSample<parent->song.sampleLen) {
          DivSample* s=parent->getSample(chan[i].dacSample);
          if (s->centerRate<1) {
            off=1.0;
          } else {
            off=(double)s->centerRate/parent->getCenterRate();
          }
        }

        // raw frequency mode? just copy the frequency
        if (chan[i].rawFreq) {
          chan[i].freq=chan[i].baseFreq;
          chan[i].dacRate=chan[i].freq;
        } else {
          // otherwise we calculate and then multiply by the offset
          // TODO: we can use DivPitchTable for this.
          chan[i].freq=parent->calcFreq(chan[i].baseFreq,chan[i].pitch,chan[i].fixedArp?chan[i].baseNoteOverride:chan[i].arpOff,chan[i].fixedArp,false,2,chan[i].pitch2,1,1);
          chan[i].dacRate=chan[i].freq*off;
        }
        // clamp the DAC rate
        if (chan[i].dacRate<1) chan[i].dacRate=1;
        // this is a special write which is interpreted by VGM export.
        // it will set the DAC stream rate.
        if (dumpWrites && !isMuted[i]) addWrite(0xffff0001,chan[i].dacRate);
      }
      chan[i].freqChanged=false;
    }

    // write key on and acknowledge op mask changes (FM only)
    // skip channels with hard reset enabled (we still gotta wait)
    if ((chan[i].keyOn || chan[i].opMaskChanged) && !chan[i].hardReset) {
      if (i<6) {
        // write key on
        immWrite(0x28,(chan[i].opMask<<4)|konOffs[i]);
        hardResetElapsed++;
      }
      chan[i].opMaskChanged=false;
      chan[i].keyOn=false;
    }
  }

  ///
  /// - ADPCM-A/RSS + ADPCM-B -
  ///
  // ADPCM-A/RSS
  for (int i=0; i<6; i++) {
    // run macros
    adpcmAChan[i].std.next();

    // volume macro
    if (adpcmAChan[i].std.vol.had) {
      adpcmAChan[i].outVol=(adpcmAChan[i].vol*MIN(adpcmAChan[i].macroVolMul,adpcmAChan[i].std.vol.val))/adpcmAChan[i].macroVolMul;
    }
    // ADPCM-A volume macro
    if (adpcmAChan[i].std.duty.had) {
      if (globalADPCMAVolume!=(adpcmAChan[i].std.duty.val&0x3f)) {
        globalADPCMAVolume=adpcmAChan[i].std.duty.val&0x3f;
        immWrite((chipModel==OPN_YM2608)?0x11:0x101,globalADPCMAVolume);
        hardResetElapsed++;
      }
    }
    // panning macro
    if (adpcmAChan[i].std.panL.had) {
      adpcmAChan[i].pan=adpcmAChan[i].std.panL.val&3;
    }
    // phase reset macro
    if (adpcmAChan[i].std.phaseReset.had) {
      if ((adpcmAChan[i].std.phaseReset.val==1) && adpcmAChan[i].active) {
        // retrigger the channel
        adpcmAChan[i].keyOn=true;
      }
    }

    // volume and panning share a register. we update it if either macro has a new value.
    if (!isAMuted[i] && (adpcmAChan[i].std.vol.had || adpcmAChan[i].std.panL.had)) {
      immWrite(((chipModel==OPN_YM2608)?0x18:0x108)+i,isAMuted[i]?0:((adpcmAChan[i].pan<<6)|adpcmAChan[i].outVol));
      hardResetElapsed++;
    }

    // prepare our key-offs and key-ons
    // this register is very slow so we must plan our writes now
    if (adpcmAChan[i].keyOff) {
      writeADPCMAOff|=(1<<i);
      adpcmAChan[i].keyOff=false;
    }
    if (adpcmAChan[i].keyOn) {
      // don't key on if the sample is out of range
      // don't worry about RSS
      if (chipModel==OPN_YM2608 || (adpcmAChan[i].sample>=0 && adpcmAChan[i].sample<parent->song.sampleLen)) {
        writeADPCMAOn|=(1<<i);
      }
      adpcmAChan[i].keyOn=false;
    }
  }

  // ADPCM-B
  adpcmBChan[0].std.next();

  // volume macro
  if (adpcmBChan[0].std.vol.had) {
    adpcmBChan[0].outVol=(adpcmBChan[0].vol*MIN(adpcmBChan[0].macroVolMul,adpcmBChan[0].std.vol.val))/adpcmBChan[0].macroVolMul;
    immWrite((chipModel==OPN_YM2608)?0x10b:0x1b,adpcmBChan[0].outVol);
    hardResetElapsed++;
  }

  // arp macro
  if (NEW_ARP_STRAT) {
    adpcmBChan[0].handleArp();
  } else if (adpcmBChan[0].std.arp.had && !adpcmBChan[0].rawFreq) {
    if (!adpcmBChan[0].inPorta) {
      adpcmBChan[0].baseFreq=NOTE_ADPCMB(parent->calcArp(adpcmBChan[0].note,adpcmBChan[0].std.arp.val));
    }
    adpcmBChan[0].freqChanged=true;
  }

  // pitch macro
  if (adpcmBChan[0].std.pitch.had) {
    if (adpcmBChan[0].std.pitch.mode) {
      adpcmBChan[0].pitch2+=adpcmBChan[0].std.pitch.val;
      CLAMP_VAR(adpcmBChan[0].pitch2,-65535,65535);
    } else {
      adpcmBChan[0].pitch2=adpcmBChan[0].std.pitch.val;
    }
    adpcmBChan[0].freqChanged=true;
  }

  // panning macro
  if (adpcmBChan[0].std.panL.had) {
    // compare against current panning and prevent duplicate writes
    if (adpcmBChan[0].pan!=(adpcmBChan[0].std.panL.val&3)) {
      adpcmBChan[0].pan=adpcmBChan[0].std.panL.val&3;
      // write panning
      if (!isBMuted[0]) {
        if (chipModel==OPN_YM2608) {
          // the pan register also doubles as a memory configuration register in YM2608
          immWrite(0x101,(isBMuted[0]?0:(adpcmBChan[0].pan<<6))|memConfig);
        } else {
          immWrite(0x11,(isBMuted[0]?0:(adpcmBChan[0].pan<<6)));
        }
        hardResetElapsed++;
      }
    }
  }

  // phase reset macro
  if (adpcmBChan[0].std.phaseReset.had) {
    if ((adpcmBChan[0].std.phaseReset.val==1) && adpcmBChan[0].active) {
      // retrigger the channel
      adpcmBChan[0].keyOn=true;
    }
  }

  // handle frequency changes and key on/off
  if (adpcmBChan[0].freqChanged || adpcmBChan[0].keyOn || adpcmBChan[0].keyOff) {
    // pass base freq in raw freq mode
    if (adpcmBChan[0].rawFreq) {
      adpcmBChan[0].freq=adpcmBChan[0].baseFreq;
    } else if (adpcmBChan[0].sample>=0 && adpcmBChan[0].sample<parent->song.sampleLen) {
      // calculate freq multiplier and compute frequency
      // TODO: again, this could benefit from DivPitchTable...
      double off=65535.0*(double)(parent->getSample(adpcmBChan[0].sample)->centerRate)/parent->getCenterRate();
      adpcmBChan[0].freq=parent->calcFreq(adpcmBChan[0].baseFreq,adpcmBChan[0].pitch,adpcmBChan[0].fixedArp?adpcmBChan[0].baseNoteOverride:adpcmBChan[0].arpOff,adpcmBChan[0].fixedArp,false,4,adpcmBChan[0].pitch2,(double)chipClock/144,off);
    } else {
      // special case: out of range sample
      // set the frequency to zero in that case
      adpcmBChan[0].freq=0;
    }
    // clamp frequency
    if (adpcmBChan[0].freq<0) adpcmBChan[0].freq=0;
    if (adpcmBChan[0].freq>65535) adpcmBChan[0].freq=65535;
    // write the frequency
    if (chipModel==OPN_YM2608) {
      immWrite(0x109,adpcmBChan[0].freq&0xff);
      immWrite(0x10a,(adpcmBChan[0].freq>>8)&0xff);
    } else {
      immWrite(0x19,adpcmBChan[0].freq&0xff);
      immWrite(0x1a,(adpcmBChan[0].freq>>8)&0xff);
    }
    hardResetElapsed+=2;

    // handle key on/off
    if (adpcmBChan[0].keyOn || adpcmBChan[0].keyOff) {
      // TODO: is the OPN type check needed?
      // yes, it is. for some reason we already pull this reset in 2608 when handling the NOTE_ON command. why?
      if (chipModel==OPN_YM2610 || adpcmBChan[0].keyOff) {
        immWrite((chipModel==OPN_YM2608)?0x100:0x10,0x01); // reset
        hardResetElapsed++;
      }

      // handle key on
      if (adpcmBChan[0].active && adpcmBChan[0].keyOn && !adpcmBChan[0].keyOff) {
        // only if the sample is valid
        if (adpcmBChan[0].sample>=0 && adpcmBChan[0].sample<parent->song.sampleLen) {
          DivSample* s=parent->getSample(adpcmBChan[0].sample);
          // trigger key on
          if (chipModel==OPN_YM2608) {
            immWrite(0x100,(s->isLoopable())?0xb0:0xa0); // start/repeat
          } else {
            immWrite(0x10,(s->isLoopable())?0x90:0x80); // start/repeat
          }
          hardResetElapsed++;
        }
      }
      adpcmBChan[0].keyOn=false;
      adpcmBChan[0].keyOff=false;
    }
    adpcmBChan[0].freqChanged=false;
  }

  // ADPCM-A/RSS key on/off
  // each write takes a whopping 576 cycles
  // fortunately we can toggle all channels at once, which is why we cache our key-ons/offs...
  if (writeADPCMAOff) {
    immWrite((chipModel==OPN_YM2608)?0x10:0x100,0x80|writeADPCMAOff);
    hardResetElapsed++;
    writeADPCMAOff=0;
  }

  // now write key on
  if (writeADPCMAOn) {
    immWrite((chipModel==OPN_YM2608)?0x10:0x100,writeADPCMAOn);
    hardResetElapsed++;
    writeADPCMAOn=0;
  }

  // hard reset handling
  if (mustHardReset) {
    // this special write is used to add a delay
    // it should be about 2 milliseconds
    immWrite(0xfffffffe,hardResetCycles-hardResetElapsed);

    // process key on for hard reset channels
    for (int i=0; i<7; i++) {
      // skip ExtCh if ext mode is on
      if (i==2 && extMode) continue;

      // do key on and/or acknowledge op mask changes
      if ((chan[i].keyOn || chan[i].opMaskChanged) && chan[i].hardReset) {
        // FM channels only
        if (i<6) {
          // restore SL/RR
          for (int j=0; j<4; j++) {
            unsigned short baseAddr=chanOffs[i]|opOffs[j];
            DivInstrumentFM::Operator& op=chan[i].state.op[j];
            immWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
          }
          // now write key on
          immWrite(0x28,(chan[i].opMask<<4)|konOffs[i]);
        }
        chan[i].opMaskChanged=false;
        chan[i].keyOn=false;
      }
    }
  }

  ///
  /// - ExtCh (post) -
  ///
  bool writeNoteOn=false;
  unsigned char writeMask=2;
  unsigned char hardResetMask=0;

  // process op channels' frequency changes, key on and off
  if (extMode) for (int i=0; i<4; i++) {
    // frequency changes
    if (opChan[i].freqChanged) {
      // in raw frequency mode we pass the base freq and add the pitch macro
      if (opChan[i].rawFreq) {
        opChan[i].freq=(opChan[i].baseFreq+opChan[i].pitch2)&0x3fff;
      } else if (parent->song.compatFlags.linearPitch) {
        // linear pitch. use calcFreq.
        opChan[i].freq=parent->calcFreq(opChan[i].baseFreq,opChan[i].pitch,opChan[i].fixedArp?opChan[i].baseNoteOverride:opChan[i].arpOff,opChan[i].fixedArp,false,2,opChan[i].pitch2,chipClock,CHIP_FREQBASE,11,sharedExtBlock?chan[2].state.block:opChan[i].block);
      } else {
        // the situation gets a bit complicated in non-linear pitch...
        int fNum=parent->calcFreq(opChan[i].baseFreq&0x7ff,opChan[i].pitch,opChan[i].fixedArp?opChan[i].baseNoteOverride:opChan[i].arpOff,opChan[i].fixedArp,false,2,opChan[i].pitch2);
        // take the block from the base frequency
        int block=(opChan[i].baseFreq&0xf800)>>11;
        if (fNum<0) fNum=0;
        // increase the block if the frequency is too high (and shift freq)
        if (fNum>2047) {
          while (block<7) {
            fNum>>=1;
            block++;
          }
          if (fNum>2047) fNum=2047;
        }
        // re-compose our frequency
        opChan[i].freq=(block<<11)|fNum;
      }
      // clamp frequency in normal freq mode
      if (!opChan[i].rawFreq) {
        if (opChan[i].freq>0x3fff) opChan[i].freq=0x3fff;
      }

      // write frequency
      immWrite(opChanOffsH[i],opChan[i].freq>>8);
      immWrite(opChanOffsL[i],opChan[i].freq&0xff);
      opChan[i].freqChanged=false;
    }

    // compose the key on write mask
    writeMask|=(unsigned char)(opChan[i].mask && opChan[i].active)<<(4+i);
    if (opChan[i].keyOn) {
      writeNoteOn=true;
      if (opChan[i].mask) {
        writeMask|=1<<(4+i);
        if (opChan[i].hardReset) {
          hardResetMask|=1<<(4+i);
        }
      }
      // preserve key on flag if hard reset is on
      // we'll handle it in the hard reset code
      if (!opChan[i].hardReset) {
        opChan[i].keyOn=false;
      }
    }
  }

  ///
  /// - CSM -
  ///
  if (extMode) {
    // run macros
    csmChan[0].std.next();

    // arp macro
    if (NEW_ARP_STRAT) {
      csmChan[0].handleArp();
    } else if (csmChan[0].std.arp.had && !csmChan[0].rawFreq) {
      if (!csmChan[0].inPorta) {
        csmChan[0].baseFreq=csmChan[0].calcBaseFreq(parent->calcArp(csmChan[0].note,csmChan[0].std.arp.val));
      }
      csmChan[0].freqChanged=true;
    }

    // pitch macro
    if (csmChan[0].std.pitch.had) {
      if (csmChan[0].std.pitch.mode) {
        csmChan[0].pitch2+=csmChan[0].std.pitch.val;
        CLAMP_VAR(csmChan[0].pitch2,-65535,65535);
      } else {
        csmChan[0].pitch2=csmChan[0].std.pitch.val;
      }
      csmChan[0].freqChanged=true;
    }

    // handle frequency changes
    if (csmChan[0].freqChanged) {
      // "written frequency"
      int wf=0;
      // calculate frequency
      csmChan[0].freq=csmChan[0].calcFreq();
      if (csmChan[0].rawFreq) {
        // in raw freq mode, copy raw freq
        wf=csmChan[0].freq&0x3ff;
      } else {
        // otherwise clamp
        if (csmChan[0].freq<1) csmChan[0].freq=1;
        if (csmChan[0].freq>1024) csmChan[0].freq=1024;
        // frequency is inverted. 0 is highest period and 1023 is the lowest (highest freq).
        wf=0x400-csmChan[0].freq;
      }
      // write frequency (timer A period)
      immWrite(0x24,wf>>2);
      immWrite(0x25,wf&3);
      csmChan[0].freqChanged=false;
    }

    // handle key on/off
    if (csmChan[0].keyOff || csmChan[0].keyOn) {
      // we must rewrite our key on state to deal with CSM's unintuitive behavior of triggering on inactive ops
      writeNoteOn=true;
      for (int i=0; i<4; i++) {
        writeMask|=opChan[i].active<<(4+i);
      }
    }
  }

  // write ExtCh key on
  if (writeNoteOn) {
      // invert the mask if CSM is enabled
      // why? because CSM only triggers when key is off (and that's not so intuitive)
    if (csmChan[0].active) {
      writeMask^=0xf0;
    }
    // write key on, but mask out hard-reset ops
    writeMask^=hardResetMask;
    immWrite(0x28,writeMask);
    writeMask^=hardResetMask;

    // hard reset handling
    if (mustHardReset) {
      // this special write is a delay...
      immWrite(0xfffffffe,hardResetCycles-hardResetElapsed);

      // for each hard reset operator with a pending key-on
      // (see? that's why we didn't clear key on before)
      for (int i=0; i<4; i++) {
        if (opChan[i].keyOn && opChan[i].hardReset) {
          // restore SL/RR
          unsigned short baseAddr=chanOffs[2]|opOffs[i];
          DivInstrumentFM::Operator& op=chan[2].state.op[i];
          immWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
          opChan[i].keyOn=false;
        }
      }
      // finish writing actual key on
      immWrite(0x28,writeMask);
    }
  }

  // CSM key on/off handling
  if (extMode) {
    if (csmChan[0].keyOn) {
      // engage CSM mode
      immWrite(0x27,0x81);
      csmChan[0].keyOn=false;
    }
    if (csmChan[0].keyOff) {
      // return to normal ExtCh mode
      immWrite(0x27,0x40);
      csmChan[0].keyOff=false;
    }
  }
}

// process a command for an FM channel.
int DivPlatformOPN::dispatchFM(DivCommand c) {
  switch (c.cmd) {
    case DIV_CMD_NOTE_ON: {
      DivInstrument* ins=parent->getIns(chan[c.chan].ins,DIV_INS_FM);
      // ignore virtual sample channels
      if (c.chan>=6) break;
  
      // initialize the macro interpreter
      chan[c.chan].macroInit(ins);

      // set output volume if we don't have a vol macro
      if (!chan[c.chan].std.vol.will) {
        chan[c.chan].outVol=chan[c.chan].vol;
      }
  
      // update FM parameters
      commitState(c.chan,ins);
      chan[c.chan].insChanged=false;
  
      // set note frequency
      if (c.value!=DIV_NOTE_NULL) {
        chan[c.chan].baseFreq=NOTE_FNUM_BLOCK(c.value,11,chan[c.chan].state.block);
        chan[c.chan].rawFreq=c.value&DIV_NOTE_RAW_FLAG;
        chan[c.chan].portaPause=false;
        chan[c.chan].note=c.value;
        chan[c.chan].freqChanged=true;
      }
      // set key on state
      chan[c.chan].keyOn=true;
      chan[c.chan].active=true;
      break;
    }
    case DIV_CMD_NOTE_OFF:
      // set key off state
      chan[c.chan].keyOff=true;
      chan[c.chan].keyOn=false;
      chan[c.chan].active=false;
      break;
    case DIV_CMD_NOTE_OFF_ENV:
      // same as note off, but releases macro as well
      chan[c.chan].keyOff=true;
      chan[c.chan].keyOn=false;
      chan[c.chan].active=false;
      chan[c.chan].std.release();
      break;
    case DIV_CMD_ENV_RELEASE:
      // release macro
      chan[c.chan].std.release();
      break;
    case DIV_CMD_VOLUME: {
      // set volume
      chan[c.chan].vol=c.value;
      // update output volume if there isn't a volume macro
      if (!chan[c.chan].std.vol.has) {
        chan[c.chan].outVol=c.value;
      }

      // write volume (FM channels only)
      if (c.chan>=6) break;
      for (int i=0; i<4; i++) {
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
        // if muted, set TL to lowest
        if (isMuted[c.chan] || !op.enable) {
          rWrite(baseAddr+ADDR_TL,127);
        } else {
          // KVS is "key velocity sensitivity".
          // in Furnace it is a single off/on/auto value which controls how will an operator react to volume changes:
          // - if set to ON, op TL is always scaled with volume.
          // - if set to OFF, op TL is not scaled.
          // - if set to AUTO (default), op TL is scaled only if it is a carrier.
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
      // change instrument
      if (chan[c.chan].ins!=c.value || c.value2==1) {
        chan[c.chan].insChanged=true;
      }
      chan[c.chan].ins=c.value;
      break;
    case DIV_CMD_PANNING: {
      // not on YM2203 which is mono
      if (chipModel==OPN_YM2203) break;

      // set panning
      // the effective channel is channel 6 in the event panning is set on a sample channel
      if (c.chan>5) c.chan=5;

      // a panning value of `00` should translate to left + right
      if (c.value==0 && c.value2==0) {
        chan[c.chan].pan=3;
      } else {
        chan[c.chan].pan=(c.value2>0)|((c.value>0)<<1);
      }

      // write new panning
      rWrite(chanOffs[c.chan]+ADDR_LRAF,(isReallyMuted(c.chan)?0:(chan[c.chan].pan<<6))|(chan[c.chan].state.fms&7)|((chan[c.chan].state.ams&3)<<4));
      break;
    }
    case DIV_CMD_PITCH: {
      // set pitch
      chan[c.chan].pitch=c.value;
      chan[c.chan].freqChanged=true;
      break;
    }
    case DIV_CMD_NOTE_PORTA: {
      // FM portamento is a convoluted process which varies depending on several compatibility flags...

      // first we check for linear pitch (in that case the portamento process is much simpler)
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

      // now check whether it's a sample channel
      // it's still rather easy in that case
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

      // final unfortunate situation: non-linear pitch.
      // there are lots of variables involved in portamento since OPN uses f-num/block frequency representation.
      // see the handleNonLinearPorta function for more information.
      return handleNonLinearPorta(c,chan[c.chan],chan[c.chan].state.block);
      break;
    }
    case DIV_CMD_SAMPLE_MODE: {
      // sample mode is exclusive to YM2612 (OPNA/B do samples differently)
      if (chipModel!=OPN_YM2612) break;

      // this is here because any channel may toggle sample mode.
      // we default to the DAC channel.
      if (c.chan<5) c.chan=5;
      chan[c.chan].dacMode=c.value;
      rWrite(0x2b,c.value<<7);
      break;
    }
    case DIV_CMD_SAMPLE_DIR: {
      // sample mode is exclusive to YM2612 (OPNA/B do samples differently)
      if (chipModel!=OPN_YM2612) break;

      // for some reason this is here. it shouldn't be...
      if (c.chan<5) c.chan=5;
      chan[c.chan].dacDirection=c.value;
      // special write for VGM export which sets the playback direction
      if (dumpWrites && !isMuted[c.chan]) addWrite(0xffff0003,chan[c.chan].dacDirection);
      break;
    }
    case DIV_CMD_SAMPLE_POS:
      // sample mode is exclusive to YM2612 (OPNA/B do samples differently)
      if (chipModel!=OPN_YM2612) break;

      // why is this here???
      if (c.chan<5) c.chan=5;
      chan[c.chan].dacPos=c.value;
      chan[c.chan].setPos=true;
      // this special write tells VGM export to change playback position...
      if (dumpWrites && !isMuted[c.chan]) addWrite(0xffff0005,chan[c.chan].dacPos);
      break;
    case DIV_CMD_LEGATO: {
      if (c.chan>=5 && chan[c.chan].dacMode) {
        // sample channels
        chan[c.chan].baseFreq=parent->calcBaseFreq(1,1,c.value+chan[c.chan].sampleNoteDelta,false);
      } else {
        // if the instrument has changed, write new parameters.
        // this allows you to do a retrigger-less parameter change.
        if (chan[c.chan].insChanged) {
          DivInstrument* ins=parent->getIns(chan[c.chan].ins,DIV_INS_FM);
          commitState(c.chan,ins);
          chan[c.chan].insChanged=false;
        }
        // set frequency
        chan[c.chan].baseFreq=NOTE_FNUM_BLOCK(c.value,11,chan[c.chan].state.block);
        chan[c.chan].rawFreq=c.value&DIV_NOTE_RAW_FLAG;
      }
      chan[c.chan].note=c.value;
      chan[c.chan].freqChanged=true;
      break;
    }
    case DIV_CMD_FM_EXTCH: {
      // toggles ExtCh mode (only on ExtCh version of chip)
      if (extSys) {
        if (extMode==(bool)c.value) break;
        extMode=c.value;
        immWrite(0x27,extMode?0x40:0);
      }
      break;
    }
    // these commands only work on FM channels.
    case DIV_CMD_FM_LFO: {
      // not on YM2203 which lacks LFO
      if (chipModel==OPN_YM2203) break;
      if (c.chan>=6) break;
      lfoValue=(c.value&7)|((c.value>>4)<<3);
      rWrite(0x22,lfoValue);
      break;
    }
    case DIV_CMD_FM_ALG: {
      if (c.chan>=6) break;
      chan[c.chan].state.alg=c.value&7;
      rWrite(ADDR_FB_ALG+chanOffs[c.chan],(chan[c.chan].state.alg&7)|(chan[c.chan].state.fb<<3));
      // the wack algorithm thingy does not apply here since the ALG effect already updated operator TL back then
      for (int i=0; i<4; i++) {
        unsigned short baseAddr=chanOffs[c.chan]|opOffs[i];
        DivInstrumentFM::Operator& op=chan[c.chan].state.op[i];
        if (isMuted[c.chan] || !op.enable) {
          rWrite(baseAddr+ADDR_TL,127);
        } else {
          // KVS is "key velocity sensitivity".
          // in Furnace it is a single off/on/auto value which controls how will an operator react to volume changes:
          // - if set to ON, op TL is always scaled with volume.
          // - if set to OFF, op TL is not scaled.
          // - if set to AUTO (default), op TL is scaled only if it is a carrier.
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
      // not on YM2203 which lacks LFO
      if (chipModel==OPN_YM2203) break;
      if (c.chan>=6) break;
      chan[c.chan].state.fms=c.value&7;
      rWrite(chanOffs[c.chan]+ADDR_LRAF,(isReallyMuted(c.chan)?0:(chan[c.chan].pan<<6))|(chan[c.chan].state.fms&7)|((chan[c.chan].state.ams&3)<<4));
      break;
    }
    case DIV_CMD_FM_AMS: {
      // not on YM2203 which lacks LFO
      if (chipModel==OPN_YM2203) break;
      if (c.chan>=6) break;
      chan[c.chan].state.ams=c.value&3;
      rWrite(chanOffs[c.chan]+ADDR_LRAF,(isReallyMuted(c.chan)?0:(chan[c.chan].pan<<6))|(chan[c.chan].state.fms&7)|((chan[c.chan].state.ams&3)<<4));
      break;
    }
    // operator commands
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
        // KVS is "key velocity sensitivity".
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
      // there are two ways to set the op mask.
      switch (c.value>>4) {
        case 1:
        case 2:
        case 3:
        case 4:
          // the first one involves selecting the operator with the upper nibble, and toggling its state with the lower one.
          chan[c.chan].opMask&=~(1<<((c.value>>4)-1));
          if (c.value&15) {
            chan[c.chan].opMask|=(1<<((c.value>>4)-1));
          }
          break;
        default:
          // the second one occurs when the upper nibble is zero. in this case, we simply set the op mask for all operators.
          chan[c.chan].opMask=c.value&15;
          break;
      }
      // get ready for writing to key on register
      if (chan[c.chan].active) {
        chan[c.chan].opMaskChanged=true;
      }
      break;
    case DIV_CMD_FM_HARD_RESET:
      // FM channels only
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

// process a command for an FM operator channel (ExtCh).
int DivPlatformOPN::dispatchOp(DivCommand c) {
  int ch=c.chan;
  // the internal operator order is slightly different from the one displayed to the user
  // this swaps operators 2 and 3 so it works fine
  int ordch=orderedOps[ch];
  // if we're not in ExtCh mode, pass the command to FM channel 3
  if (!extMode) {
    c.chan=2;
    return dispatchFM(c);
  }
  switch (c.cmd) {
    case DIV_CMD_NOTE_ON: {
      DivInstrument* ins=parent->getIns(opChan[ch].ins,DIV_INS_FM);

      // CHIP COMPAT: disable macros on ExtCh
      if (noExtMacros) {
        opChan[ch].macroInit(NULL);
      } else {
        opChan[ch].macroInit(ins);
      }

      // set output volume if we don't have a vol macro
      if (!opChan[ch].std.vol.will) {
        opChan[ch].outVol=opChan[ch].vol;
      }

      // update FM parameters for a single operator
      commitStateExt(ch,ins);
      opChan[ch].insChanged=false;

      // set note frequency
      if (c.value!=DIV_NOTE_NULL) {
        // CHIP COMPAT: shared ext block
        // previous versions of Furnace shared one block parameter among operators.
        // now we let you set the block of each operator.
        opChan[ch].baseFreq=NOTE_FNUM_BLOCK(c.value,11,sharedExtBlock?chan[2].state.block:opChan[ch].block);
        opChan[ch].rawFreq=c.value&DIV_NOTE_RAW_FLAG;
        opChan[ch].portaPause=false;
        opChan[ch].note=c.value;
        opChan[ch].freqChanged=true;
      }
      // set key on state
      opChan[ch].keyOn=true;
      opChan[ch].active=true;
      break;
    }
    case DIV_CMD_NOTE_OFF:
      // set key off state
      opChan[ch].keyOff=true;
      opChan[ch].keyOn=false;
      opChan[ch].active=false;
      break;
    case DIV_CMD_NOTE_OFF_ENV:
      // same as note off, but releases macro as well
      if (noExtMacros) break;
      opChan[ch].keyOff=true;
      opChan[ch].keyOn=false;
      opChan[ch].active=false;
      opChan[ch].std.release();
      break;
    case DIV_CMD_ENV_RELEASE:
      // release macro
      if (noExtMacros) break;
      opChan[ch].std.release();
      break;
    case DIV_CMD_VOLUME: {
      // set volume
      opChan[ch].vol=c.value;
      // update output volume if there isn't a volume macro
      if (!opChan[ch].std.vol.has) {
        opChan[ch].outVol=c.value;
      }

      // write volume of one operator
      unsigned short baseAddr=chanOffs[2]|opOffs[ordch];
      DivInstrumentFM::Operator& op=chan[2].state.op[ordch];
      // we don't do KVS in ExtCh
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
      // change instrument
      if (opChan[ch].ins!=c.value || c.value2==1) {
        opChan[ch].insChanged=true;
      }
      opChan[ch].ins=c.value;
      // also set the instrument for channel 3 in the event ExtCh is disabled
      chan[2].ins=opChan[ch].ins;
      break;
    case DIV_CMD_PANNING: {
      // not on YM2203 which is mono
      if (chipModel==OPN_YM2203) break;

      // set panning
      // a panning value of `00` should translate to left + right
      if (c.value==0 && c.value2==0) {
        opChan[ch].pan=3;
      } else {
        opChan[ch].pan=(c.value2>0)|((c.value>0)<<1);
      }

      // COMPAT FLAG: ExtCh channel status shared among operators
      // - each op channel keeps track of its own panning state.
      // - however, panning is a channel-wide register.
      // - when enabled, the state is synchronized across operators to prevent spurious bugs when unmuting channels/forcing instrument.
      // - this flag is inverted in the GUI.
      if (parent->song.compatFlags.sharedExtStat) {
        for (int i=0; i<4; i++) {
          if (ch==i) continue;
          opChan[i].pan=opChan[ch].pan;
        }
      }

      // write new panning
      rWrite(chanOffs[2]+0xb4,(IS_EXTCH_MUTED?0:(opChan[ch].pan<<6))|(chan[2].state.fms&7)|((chan[2].state.ams&3)<<4));
      // remember the last effective panning (TODO: unused?)
      lastExtChPan=opChan[ch].pan;
      break;
    }
    case DIV_CMD_PITCH: {
      // set pitch
      opChan[ch].pitch=c.value;
      opChan[ch].freqChanged=true;
      break;
    }
    case DIV_CMD_NOTE_PORTA: {
      // FM portamento is a convoluted process which varies depending on several compatibility flags...

      // first we check for linear pitch (in that case the portamento process is much simpler)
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

      // non-linear pitch? give up and pass handling to this function.
      // refer to it for details.
      return handleNonLinearPorta(c,opChan[ch],sharedExtBlock?chan[2].state.block:opChan[ch].block);
      break;
    }
    case DIV_CMD_SAMPLE_MODE: {
      // sample mode is exclusive to YM2612 (OPNA/B do samples differently)
      if (chipModel!=OPN_YM2612) break;

      // COMPAT FLAG: ignore DAC mode outside intended channel
      // I have no idea why, but in the ExtCh system the sample mode effect does nothing outside channel 6...
      if (!parent->song.compatFlags.ignoreDACModeOutsideIntendedChannel) {
        chan[5].dacMode=c.value;
        rWrite(0x2b,c.value<<7);
      }
      break;
    }
    case DIV_CMD_LEGATO: {
      // if the instrument has changed, write new parameters.
      // this allows you to do a retrigger-less parameter change.
      if (opChan[ch].insChanged) {
        DivInstrument* ins=parent->getIns(opChan[ch].ins,DIV_INS_FM);
        commitStateExt(ch,ins);
        opChan[ch].insChanged=false;
      }
      // set frequency
      opChan[ch].baseFreq=NOTE_FNUM_BLOCK(c.value,11,sharedExtBlock?chan[2].state.block:opChan[ch].block);
      opChan[ch].rawFreq=c.value&DIV_NOTE_RAW_FLAG;
      opChan[ch].freqChanged=true;
      break;
    }
    case DIV_CMD_FM_EXTCH: {
      // toggles ExtCh mode (only on ExtCh version of chip)
      if (extMode==(bool)c.value) break;
      extMode=c.value;
      immWrite(0x27,extMode?0x40:0);
      if (!extMode) {
        // if ExtCh mode is disabled we must prepare to write parameters again
        // this will also occur after returning to ExtCh mode
        for (int i=0; i<4; i++) {
          opChan[i].insChanged=true;
        }
        chan[2].insChanged=true;
      }
      break;
    }
    case DIV_CMD_FM_LFO: {
      // not on YM2203 which lacks LFO
      if (chipModel==OPN_YM2203) break;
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
      // not on YM2203 which lacks LFO
      if (chipModel==OPN_YM2203) break;
      chan[2].state.fms=c.value&7;
      rWrite(chanOffs[2]+0xb4,(IS_EXTCH_MUTED?0:(opChan[ch].pan<<6))|(chan[2].state.fms&7)|((chan[2].state.ams&3)<<4));
      break;
    }
    case DIV_CMD_FM_AMS: {
      // not on YM2203 which lacks LFO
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

// process a command for an SSG channel.
int DivPlatformOPN::dispatchSSG(DivCommand c) {
  // pass command to DivPlatformAY
  return ay->dispatch(c);
}

// process a command for a sample or sample-capable channel (including YM2612 channel 6).
// if we can't handle the command, pass it to dispatchFM().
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
      if (c.chan>=5) {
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

// process a command for an ADPCM-A/RSS channel.
int DivPlatformOPN::dispatchADPCMA(DivCommand c) {
  switch (c.cmd) {
    case DIV_CMD_NOTE_ON: {
      DivInstrument* ins=parent->getIns(adpcmAChan[c.chan].ins,DIV_INS_FM);
      // both Generic Sample and ADPCM-A instrument types may be used
      // this sets the volume macro's range
      adpcmAChan[c.chan].macroVolMul=(ins->type==DIV_INS_AMIGA)?64:31;

      // don't trigger note on if we're seeking the song
      if (skipRegisterWrites) break;

      // initialize macro interpreter
      adpcmAChan[c.chan].macroInit(ins);

      // set output volume if there isn't a volume macro
      if (!adpcmAChan[c.chan].std.vol.will) {
        adpcmAChan[c.chan].outVol=adpcmAChan[c.chan].vol;
        if (chipModel==OPN_YM2608) {
          immWrite(0x18+c.chan,isAMuted[c.chan]?0:((adpcmAChan[c.chan].pan<<6)|adpcmAChan[c.chan].outVol));
        }
      }

      // set sample parameters and toggle key on
      if (chipModel==OPN_YM2608) {
        // RSS - only built-in drum samples supported
        adpcmAChan[c.chan].active=true;
        adpcmAChan[c.chan].keyOn=true;
      } else {
        // ADPCM-A - set the channel up
        // don't change the sample if the note is null
        if (c.value!=DIV_NOTE_NULL) adpcmAChan[c.chan].sample=ins->amiga.getSample(c.value);
        // check whether the sample index is valid
        if (adpcmAChan[c.chan].sample>=0 && adpcmAChan[c.chan].sample<parent->song.sampleLen) {
          DivSample* s=parent->getSample(adpcmAChan[c.chan].sample);
          // set start address
          immWrite(0x110+c.chan,(sampleOffA[adpcmAChan[c.chan].sample]>>8)&0xff);
          immWrite(0x118+c.chan,sampleOffA[adpcmAChan[c.chan].sample]>>16);
          // set end address
          int end=sampleOffA[adpcmAChan[c.chan].sample]+s->lengthA-1;
          immWrite(0x120+c.chan,(end>>8)&0xff);
          immWrite(0x128+c.chan,end>>16);
          // write panning
          immWrite(0x108+c.chan,isAMuted[c.chan]?0:((adpcmAChan[c.chan].pan<<6)|adpcmAChan[c.chan].outVol));
          // this is here just in case. ADPCM-A lacks pitch control.
          if (c.value!=DIV_NOTE_NULL) {
            adpcmAChan[c.chan].note=c.value;
            adpcmAChan[c.chan].baseFreq=0;
            adpcmAChan[c.chan].freqChanged=true;
          }
          adpcmAChan[c.chan].active=true;
          adpcmAChan[c.chan].keyOn=true;
        } else {
          // if the sample is invalid, turn the channel off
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
      // set key off
      adpcmAChan[c.chan].keyOff=true;
      adpcmAChan[c.chan].keyOn=false;
      adpcmAChan[c.chan].active=false;
      // COMPAT FLAG: broken macros in some FM chips after note off
      // before Furnace 0.6 a bug resulted in macros being reset when they shouldn't
      if (parent->song.compatFlags.brokenFMOff) adpcmAChan[c.chan].macroInit(NULL);
      break;
    case DIV_CMD_NOTE_OFF_ENV:
      // set key off and release macro
      adpcmAChan[c.chan].keyOff=true;
      adpcmAChan[c.chan].keyOn=false;
      adpcmAChan[c.chan].active=false;
      adpcmAChan[c.chan].std.release();
      break;
    case DIV_CMD_ENV_RELEASE:
      // release macro
      adpcmAChan[c.chan].std.release();
      break;
    case DIV_CMD_VOLUME: {
      // set channel volume
      adpcmAChan[c.chan].vol=c.value;
      if (!adpcmAChan[c.chan].std.vol.has) {
        adpcmAChan[c.chan].outVol=c.value;
      }

      // write new volume
      if (chipModel==OPN_YM2608) {
        immWrite(0x18+(c.chan),isAMuted[c.chan]?0:((adpcmAChan[c.chan].pan<<6)|adpcmAChan[c.chan].outVol));
      } else {
        immWrite(0x108+(c.chan),isAMuted[c.chan]?0:((adpcmAChan[c.chan].pan<<6)|adpcmAChan[c.chan].outVol));
      }
      break;
    }
    case DIV_CMD_ADPCMA_GLOBAL_VOLUME: {
      // sets the volume for all ADPCM-A channels
      if (globalADPCMAVolume!=(c.value&0x3f)) {
        // only write if the volume has changed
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
      // set panning
      // a panning value of `00` should translate to left + right
      if (c.value==0 && c.value2==0) {
        adpcmAChan[c.chan].pan=3;
      } else {
        adpcmAChan[c.chan].pan=(c.value2>0)|((c.value>0)<<1);
      }
      // write panning
      immWrite(0x108+(c.chan),isAMuted[c.chan]?0:((adpcmAChan[c.chan].pan<<6)|adpcmAChan[c.chan].outVol));
      break;
      break;
    }
    case DIV_CMD_PITCH: {
      // set pitch
      adpcmAChan[c.chan].pitch=c.value;
      adpcmAChan[c.chan].freqChanged=true;
      break;
    }
    case DIV_CMD_NOTE_PORTA: {
      // ADPCM-A lacks pitch control, so don't worry about it
      adpcmAChan[c.chan].freqChanged=true;
      adpcmAChan[c.chan].inPorta=false;
      return 2;
      break;
    }
    case DIV_CMD_LEGATO: {
      // ADPCM-A lacks pitch control, so don't worry about it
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

// process a command for an ADPCM-B channel.
int DivPlatformOPN::dispatchADPCMB(DivCommand c) {
  switch (c.cmd) {
    case DIV_CMD_NOTE_ON: {
      DivInstrument* ins=parent->getIns(adpcmBChan[c.chan].ins,DIV_INS_FM);
      // set the volume macro range since Generic Sample and ADPCM-B are valid instrument types
      adpcmBChan[c.chan].macroVolMul=(ins->type==DIV_INS_AMIGA)?64:255;

      // ignore this note if we're seeking the song
      if (skipRegisterWrites) break;

      // initialize macro interpreter
      adpcmBChan[c.chan].macroInit(ins);

      // set and write output volume if there isn't a volume macro
      if (!adpcmBChan[c.chan].std.vol.will) {
        adpcmBChan[c.chan].outVol=adpcmBChan[c.chan].vol;
        immWrite((chipModel==OPN_YM2608)?0x10b:0x1b,adpcmBChan[c.chan].outVol);
      }

      // set the sample
      if (c.value!=DIV_NOTE_NULL) {
        adpcmBChan[c.chan].sample=ins->amiga.getSample(c.value);
        adpcmBChan[c.chan].sampleNote=c.value;
        c.value=ins->amiga.getFreq(c.value);
        adpcmBChan[c.chan].sampleNoteDelta=c.value-adpcmBChan[c.chan].sampleNote;
      }

      // check whether the sample index is valid
      if (adpcmBChan[c.chan].sample>=0 && adpcmBChan[c.chan].sample<parent->song.sampleLen) {
        DivSample* s=parent->getSample(adpcmBChan[c.chan].sample);
        // calculate sample end address
        int end=sampleOffB[adpcmBChan[c.chan].sample]+s->lengthB-1;

        // the addresses for ADPCM-B differ between YM2608 and YM2610
        // additionally, YM2608 has a different alignment for sample addresses
        if (chipModel==OPN_YM2608) {
          // TODO: is there any reason we reset here instead of tick()?
          immWrite(0x100,0x01); // reset
          // write start address
          immWrite(0x102,(sampleOffB[adpcmBChan[c.chan].sample]>>5)&0xff);
          immWrite(0x103,(sampleOffB[adpcmBChan[c.chan].sample]>>13)&0xff);
          // write end address
          immWrite(0x104,(end>>5)&0xff);
          immWrite(0x105,(end>>13)&0xff);
          // write panning and memory config
          immWrite(0x101,(isBMuted[c.chan]?0:(adpcmBChan[c.chan].pan<<6))|memConfig);
        } else {
          // write start address
          immWrite(0x12,(sampleOffB[adpcmBChan[c.chan].sample]>>8)&0xff);
          immWrite(0x13,sampleOffB[adpcmBChan[c.chan].sample]>>16);
          // write end address
          immWrite(0x14,(end>>8)&0xff);
          immWrite(0x15,end>>16);
          // write panning
          immWrite(0x11,isBMuted[c.chan]?0:(adpcmBChan[c.chan].pan<<6));
        }

        // calculate base frequency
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
        // set key on status
        adpcmBChan[c.chan].active=true;
        adpcmBChan[c.chan].keyOn=true;
      } else {
        // sample is invalid - shut the channel down
        if (chipModel==OPN_YM2608) {
          immWrite(0x100,0x01); // reset
          immWrite(0x102,0);
          immWrite(0x103,0);
          immWrite(0x104,0);
          immWrite(0x105,0);
        } else {
          immWrite(0x10,0x01); // reset
          immWrite(0x12,0);
          immWrite(0x13,0);
          immWrite(0x14,0);
          immWrite(0x15,0);
        }
        break;
      }
      break;
    }
    case DIV_CMD_NOTE_OFF:
      // set key off
      adpcmBChan[c.chan].keyOff=true;
      adpcmBChan[c.chan].keyOn=false;
      adpcmBChan[c.chan].active=false;
      // COMPAT FLAG: broken macros in some FM chips after note off
      // before Furnace 0.6 a bug resulted in macros being reset when they shouldn't
      if (parent->song.compatFlags.brokenFMOff) adpcmBChan[c.chan].macroInit(NULL);
      break;
    case DIV_CMD_NOTE_OFF_ENV:
      // set key off and release macros
      adpcmBChan[c.chan].keyOff=true;
      adpcmBChan[c.chan].keyOn=false;
      adpcmBChan[c.chan].active=false;
      adpcmBChan[c.chan].std.release();
      break;
    case DIV_CMD_ENV_RELEASE:
      // release macros
      adpcmBChan[c.chan].std.release();
      break;
    case DIV_CMD_VOLUME: {
      // set volume
      adpcmBChan[c.chan].vol=c.value;
      if (!adpcmBChan[c.chan].std.vol.has) {
        adpcmBChan[c.chan].outVol=c.value;
      }
      // write volume
      immWrite((chipModel==OPN_YM2608)?0x10b:0x1b,adpcmBChan[c.chan].outVol);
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
      // you can guess how panning works.
      if (c.value==0 && c.value2==0) {
        adpcmBChan[c.chan].pan=3;
      } else {
        adpcmBChan[c.chan].pan=(c.value2>0)|((c.value>0)<<1);
      }
      // write panning
      if (chipModel==OPN_YM2608) {
        // YM2608 pan reg is used for mem config as well
        immWrite(0x101,(isBMuted[c.chan]?0:(adpcmBChan[c.chan].pan<<6))|memConfig);
      } else {
        immWrite(0x11,isBMuted[c.chan]?0:(adpcmBChan[c.chan].pan<<6));
      }
      break;
    }
    case DIV_CMD_PITCH: {
      // set pitch
      adpcmBChan[c.chan].pitch=c.value;
      adpcmBChan[c.chan].freqChanged=true;
      break;
    }
    case DIV_CMD_NOTE_PORTA: {
      // calculate destination frequency
      int destFreq=NOTE_ADPCMB2(c.value2+adpcmBChan[c.chan].sampleNoteDelta);
      bool return2=false;
      // do portamento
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

// process a command for a CSM channel.
int DivPlatformOPN::dispatchCSM(DivCommand c) {
  switch (c.cmd) {
    case DIV_CMD_NOTE_ON: {
      DivInstrument* ins=parent->getIns(csmChan[c.chan].ins,DIV_INS_FM);
      // ignore note on commands if ExtCh mode is disabled
      if (!extMode) break;

      // initialize macro interpreter
      csmChan[c.chan].macroInit(ins);
      csmChan[c.chan].insChanged=false;

      // calculate frequency
      if (c.value!=DIV_NOTE_NULL) {
        csmChan[c.chan].baseFreq=csmChan[c.chan].calcBaseFreq(c.value);
        csmChan[c.chan].portaPause=false;
        csmChan[c.chan].note=c.value;
        csmChan[c.chan].freqChanged=true;
      }
      // set key on
      csmChan[c.chan].keyOn=true;
      csmChan[c.chan].active=true;
      break;
    }
    case DIV_CMD_NOTE_OFF:
      csmChan[c.chan].keyOff=true;
      csmChan[c.chan].keyOn=false;
      csmChan[c.chan].active=false;
      csmChan[c.chan].macroInit(NULL);
      break;
    case DIV_CMD_NOTE_OFF_ENV:
      csmChan[c.chan].keyOff=true;
      csmChan[c.chan].keyOn=false;
      csmChan[c.chan].active=false;
      csmChan[c.chan].std.release();
      break;
    case DIV_CMD_ENV_RELEASE:
      csmChan[c.chan].std.release();
      break;
    case DIV_CMD_VOLUME: {
      // CSM doesn't have volume control... this should be removed
      csmChan[c.chan].vol=c.value;
      if (!csmChan[c.chan].std.vol.has) {
        csmChan[c.chan].outVol=c.value;
      }
      break;
    }
    case DIV_CMD_GET_VOLUME: {
      return csmChan[c.chan].vol;
      break;
    }
    case DIV_CMD_INSTRUMENT:
      if (csmChan[c.chan].ins!=c.value || c.value2==1) {
        csmChan[c.chan].insChanged=true;
      }
      csmChan[c.chan].ins=c.value;
      break;
    case DIV_CMD_PITCH: {
      csmChan[c.chan].pitch=c.value;
      csmChan[c.chan].freqChanged=true;
      break;
    }
    case DIV_CMD_NOTE_PORTA: {
      int destFreq=csmChan[c.chan].calcBaseFreq(c.value2);
      bool return2=false;
      if (destFreq>csmChan[c.chan].baseFreq) {
        csmChan[c.chan].baseFreq+=c.value;
        if (csmChan[c.chan].baseFreq>=destFreq) {
          csmChan[c.chan].baseFreq=destFreq;
          return2=true;
        }
      } else {
        csmChan[c.chan].baseFreq-=c.value;
        if (csmChan[c.chan].baseFreq<=destFreq) {
          csmChan[c.chan].baseFreq=destFreq;
          return2=true;
        }
      }
      csmChan[c.chan].freqChanged=true;
      if (return2) {
        csmChan[c.chan].inPorta=false;
        return 2;
      }
      break;
    }
    case DIV_CMD_LEGATO: {
      csmChan[c.chan].baseFreq=csmChan[c.chan].calcBaseFreq(c.value);
      csmChan[c.chan].note=c.value;
      csmChan[c.chan].freqChanged=true;
      break;
    }
    case DIV_CMD_TEST_REG:
      rWrite(c.value,c.value2);
      break;
    case DIV_CMD_MACRO_OFF:
      csmChan[c.chan].std.mask(c.value,true);
      break;
    case DIV_CMD_MACRO_ON:
      csmChan[c.chan].std.mask(c.value,false);
      break;
    case DIV_CMD_MACRO_RESTART:
      csmChan[c.chan].std.restart(c.value);
      break;
    case DIV_CMD_GET_VOLMAX:
      return 127;
      break;
    case DIV_CMD_PRE_PORTA:
      csmChan[c.chan].inPorta=c.value;
      break;
    case DIV_CMD_PRE_NOTE:
      break;
    default:
      //printf("WARNING: unimplemented command %d\n",c.cmd);
      break;
  }
  return 1;
}

// process an incoming command.
int DivPlatformOPN::dispatch(DivCommand c) {
  int ch=c.chan;
  // remap the target channel to the sub-index of that channel type
  c.chan=chSubIndexes[ch];
  // pass command handling to each channel type's respective function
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

// the non-linear porta situation is crazy.
// first of all, OPN has a unique frequency representation, divided into two parts: f-num and block.
// the f-num is the frequency, and the block is a shifter to the f-num (essentially an octave selector).
// second, there's a bunch of DefleMask behavior compatibility to take into account.
// yeah. in particular, some "octave boundary" behavior where going above the upper boundary of an octave will
// result in the block being increased and the f-num starting from the bottom of an octave (and vice-versa).
// not only that, but there's also a "porta pause" quirk where for some reason the frequency freezes when
// crossing an octave boundary.
// I'll try my best to explain this code, but as you can see, it's a mess.
// even if I were to remove this, I would still have to keep the octave boundary behavior into account, as
// it is more intuitive than having the f-num suddenly go down to zero and ruin your morning.
int DivPlatformOPN::handleNonLinearPorta(DivCommand c, OPNChannel& targetChan, int blk) {
  // first calculate the bounds of an octave...
  int boundaryBottom=parent->calcBaseFreq(chipClock,CHIP_FREQBASE,60,false);
  int boundaryTop=parent->calcBaseFreq(chipClock,CHIP_FREQBASE,72,false);
  // calculate the destination frequency
  int destFreq=NOTE_FNUM_BLOCK(c.value2,11,blk);
  // this will be the new frequency
  int newFreq;
  // we return 2 if the portamento is done
  bool return2=false;

  // when porta pause is on, we shift the base frequency's f-num and use the cached porta pause frequency's block.
  // the results in the frequency getting "locked" for one tick while the octave (block) changes.
  // yeah, that's how crazy it is!
  if (targetChan.portaPause) {
    // COMPAT FLAG: old FM octave boundary behavior
    // this is DefleMask behavior. it is explained in the previous comment.
    if (parent->song.compatFlags.oldOctaveBoundary) {
      if ((targetChan.portaPauseFreq&0xf800)>(targetChan.baseFreq&0xf800)) {
        targetChan.baseFreq=((targetChan.baseFreq&0x7ff)>>1)|(targetChan.portaPauseFreq&0xf800);
      } else {
        targetChan.baseFreq=((targetChan.baseFreq&0x7ff)<<1)|(targetChan.portaPauseFreq&0xf800);
      }
      // then for some reason we gotta double the portamento speed!
      c.value*=2;
    } else {
      // if the compat flag is off, just use the cached frequency.
      targetChan.baseFreq=targetChan.portaPauseFreq;
    }
    // you might ask why aren't we disabling portaPause yet.
    // don't worry. that'll happen shortly.
  }

  // this is your typical portamento code. slide until you reach the target frequency.
  if (destFreq>targetChan.baseFreq) {
    newFreq=targetChan.baseFreq+c.value;
    if (newFreq>=destFreq) {
      newFreq=destFreq;
      return2=true;
    }
  } else {
    newFreq=targetChan.baseFreq-c.value;
    if (newFreq<=destFreq) {
      newFreq=destFreq;
      return2=true;
    }
  }

  // if this isn't the porta pause tick, we must check whether the channel has crossed the bounds of an octave.
  // if we're on the highest or lowest block (depending on porta direction), we skip these checks.
  if (!targetChan.portaPause) {
    // check upper bound
    // the 0x3800 check prevents octave boundary behavior from triggering at the highest octave.
    if ((newFreq&0x7ff)>boundaryTop && (newFreq&0xf800)<0x3800) {
      // COMPAT FLAG: FM pitch slide octave boundary odd behavior
      // enable it to replicate Defle's behavior of pausing porta for one tick when crossing the boundary.
      if (parent->song.compatFlags.fbPortaPause) {
        targetChan.portaPauseFreq=(boundaryBottom)|((newFreq+0x800)&0xf800);
        targetChan.portaPause=true;
        // we halt here.
        // freqChanged doesn't get set. it's intentional.
        return 1;
      } else {
        // otherwise we simply shift the f-num and increase the block.
        newFreq=((newFreq&0x7ff)>>1)|((newFreq+0x800)&0xf800);
      }
    }
    // check lower bound
    // this is the same as the previous code but for the lower bound.
    if ((newFreq&0x7ff)<boundaryBottom && (newFreq&0xf800)>0) {
      if (parent->song.compatFlags.fbPortaPause) {
        targetChan.portaPauseFreq=newFreq=(boundaryTop-1)|((newFreq-0x800)&0xf800);
        targetChan.portaPause=true;
        return 1;
      } else {
        newFreq=((newFreq&0x7ff)<<1)|((newFreq-0x800)&0xf800);
      }
    }
  }
  // we disable portaPause now. this won't happen if we just crossed the boundary.
  targetChan.portaPause=false;
  // now set the new frequency...
  targetChan.freqChanged=true;
  targetChan.baseFreq=newFreq;
  // return 2 if the portamento has reached its target.
  if (return2) {
    targetChan.inPorta=false;
    return 2;
  }

  return 1;
}

// update all parameters on an FM channel.
void DivPlatformOPN::commitState(int ch, DivInstrument* ins) {
  if (chan[ch].insChanged) {
    // copy instrument parameters to the channel state
    chan[ch].state=ins->fm;
    // copy the operator mask (the order is somewhat different so we have to do it here)
    chan[ch].opMask=
      (chan[ch].state.op[0].enable?1:0)|
      (chan[ch].state.op[2].enable?2:0)|
      (chan[ch].state.op[1].enable?4:0)|
      (chan[ch].state.op[3].enable?8:0);
  }
  
  // update operator parameters
  for (int i=0; i<4; i++) {
    unsigned short baseAddr=chanOffs[ch]|opOffs[i];
    DivInstrumentFM::Operator& op=chan[ch].state.op[i];
    // update TL
    if (isMuted[ch] || !op.enable) {
      rWrite(baseAddr+ADDR_TL,127);
    } else {
      // KVS is "key velocity sensitivity".
      // in Furnace it is a single off/on/auto value which controls how will an operator react to volume changes:
      // - if set to ON, op TL is always scaled with volume.
      // - if set to OFF, op TL is not scaled.
      // - if set to AUTO (default), op TL is scaled only if it is a carrier.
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
      // write new parameters
      rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
      rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
      rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
      rWrite(baseAddr+ADDR_DT2_D2R,op.d2r&31);
      rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
      rWrite(baseAddr+ADDR_SSG,op.ssgEnv&15);
    }
  }

  // update channel parameters
  if (chan[ch].insChanged) {
    rWrite(chanOffs[ch]+ADDR_FB_ALG,(chan[ch].state.alg&7)|(chan[ch].state.fb<<3));
    // panning and LFO params not supported on YM2203
    if (chipModel!=OPN_YM2203) {
      rWrite(chanOffs[ch]+ADDR_LRAF,(isReallyMuted(ch)?0:(chan[ch].pan<<6))|(chan[ch].state.fms&7)|((chan[ch].state.ams&3)<<4));
    }
  }
}

// update all parameters on an ExtCh operator.
void DivPlatformOPN::commitStateExt(int ch, DivInstrument* ins) {
  int ordch=orderedOps[ch];

  // these are channel parameters...
  if (opChan[ch].insChanged) {
    chan[2].state.alg=ins->fm.alg;
    // CHIP COMPAT: feedback set by any operator
    // - when enabled, any op channel may set feedback.
    // - otherwise, only operator 1 is able to change feedback.
    if (ch==0 || fbAllOps) {
      chan[2].state.fb=ins->fm.fb;
    }
    chan[2].state.fms=ins->fm.fms;
    chan[2].state.ams=ins->fm.ams;

    // block is an operator parameter though
    opChan[ch].block=ins->fm.block;
    // for compatibility, we copy the block to the channel state.
    chan[2].state.block=ins->fm.block;

    // copy all operator parameters
    chan[2].state.op[ordch]=ins->fm.op[ordch];
  }

  // update operator parameters
  unsigned short baseAddr=chanOffs[2]|opOffs[ordch];
  DivInstrumentFM::Operator& op=chan[2].state.op[ordch];

  // TL (we don't do KVS here)
  if (isOpMuted[ch] || !op.enable) {
    rWrite(baseAddr+ADDR_TL,127);
  } else {
    if (opChan[ch].insChanged) {
      rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,opChan[ch].outVol&0x7f,127));
    }
  }

  if (opChan[ch].insChanged) {
    // write parameters
    rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
    rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
    rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
    rWrite(baseAddr+ADDR_DT2_D2R,op.d2r&31);
    rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
    rWrite(baseAddr+ADDR_SSG,op.ssgEnv&15);
    // set the op channel's mask
    opChan[ch].mask=op.enable;
  }

  // update channel parameters
  if (opChan[ch].insChanged) {
    rWrite(chanOffs[2]+ADDR_FB_ALG,(chan[2].state.alg&7)|(chan[2].state.fb<<3));
    // panning and LFO params not supported on YM2203
    if (chipModel!=OPN_YM2203) {
      rWrite(chanOffs[2]+ADDR_LRAF,(IS_EXTCH_MUTED?0:(opChan[ch].pan<<6))|(chan[2].state.fms&7)|((chan[2].state.ams&3)<<4));
    }
  }
}

// "combo" mode combines ymfm and a modified Nuked-OPN2 to bring accurate FM emulation to OPN/A/B.
// TODO: this name is misleading. it actually sets the emulation core to use.
void DivPlatformOPN::setCombo(unsigned char combo) {
  useCombo=combo;
}

// returns the max frequency/period value of a channel.
unsigned int DivPlatformOPN::getMaxFreq(int ch) {
  switch (chTypes[ch]) {
    case OPN_CH_FM:
    case OPN_CH_EXTCH: // f-num/block
      return 0x3fff;
    case OPN_CH_PSG: // period
      // envelope has greater range
      if (chSubIndexes[ch]>=3) return 0xffff;
      return 0xfff;
    case OPN_CH_ADPCM_A: // no frequency setting
      return 0;
    case OPN_CH_ADPCM_B: // frequency
      return 0xffff;
    case OPN_CH_FM_DAC: // frequency
      return 0x3ffff;
    case OPN_CH_CSM: // period
      return 0x3ff;
  }
  // fallback
  return 0xffff;
}

// map velocity to chip volume.
int DivPlatformOPN::mapVelocity(int ch, float vel) {
  switch (chTypes[ch]) {
    case OPN_CH_FM:
    case OPN_CH_FM_DAC:
    case OPN_CH_EXTCH: // log - 0 to 127
      return DivPlatformFMBase::mapVelocity(ch,vel);
    case OPN_CH_PSG: // log - 0 to 15
      return round(15.0*pow(vel,0.33));
    case OPN_CH_ADPCM_A: // log - 0 to 31
      if (vel==0) return 0;
      if (vel>=1.0) return 31;
      return CLAMP(round(32.0-(56.0-log2(vel*127.0)*8.0)),0,31);
    case OPN_CH_ADPCM_B: // linear - 0 to 255
      return vel*255.0;
    case OPN_CH_CSM: // no volume
      return vel*127.0;
  }
  // fallback
  return vel*127.0;
}

// map volume to velocity.
float DivPlatformOPN::getGain(int ch, int vol) {
  if (vol==0) return 0;

  switch (chTypes[ch]) {
    case OPN_CH_FM:
    case OPN_CH_FM_DAC:
    case OPN_CH_EXTCH: // log
      return DivPlatformFMBase::getGain(ch,vol);
    case OPN_CH_PSG: // log
      return 1.0/pow(10.0,(float)(15-vol)*1.5/20.0);
    case OPN_CH_ADPCM_A: // log
      return 1.0/pow(10.0,(float)(31-vol)*0.75/20.0);
    case OPN_CH_ADPCM_B: // linear
      return (float)vol/255.0;
    case OPN_CH_CSM: // no volume control
      return 1.0;
  }
  return 1.0;
}

// return a SharedChannel with channel state.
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
      // pass call to DivPlatformAY
      return ay->getChanState(chSubIndexes[ch]);
      break;
    case OPN_CH_ADPCM_A:
      return &adpcmAChan[chSubIndexes[ch]];
      break;
    case OPN_CH_ADPCM_B:
      return &adpcmBChan[chSubIndexes[ch]];
      break;
    case OPN_CH_CSM:
      return &csmChan[chSubIndexes[ch]];
      break;
  }
  
  return NULL;
}

// get macro interpreter for a channel.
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
    case OPN_CH_CSM:
      return &csmChan[chSubIndexes[ch]].std;
      break;
  }

  return NULL;
}

// get panning...
unsigned short DivPlatformOPN::getPan(int ch) {
  // give up, YM2203!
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

// write to a register. used by debug menu.
void DivPlatformOPN::poke(unsigned int addr, unsigned short val) {
  immWrite(addr,val);
}

// same as above, but multiple writes.
void DivPlatformOPN::poke(std::vector<DivRegWrite>& wlist) {
  for (DivRegWrite& i: wlist) immWrite(i.addr,i.val);
}

// get the register pool.
unsigned char* DivPlatformOPN::getRegisterPool() {
  return regPool;
}

// the YM2203 has one register page. all other OPN chips have two.
int DivPlatformOPN::getRegisterPoolSize() {
  return (chipModel==OPN_YM2203)?256:512;
}

// get the osc buffer for a channel.
DivDispatchOscBuffer* DivPlatformOPN::getOscBuffer(int ch) {
  // map channel
  switch (chTypes[ch]) {
    case OPN_CH_FM:
    case OPN_CH_FM_DAC:
      return oscBuf[chSubIndexes[ch]];
      break;
    case OPN_CH_EXTCH: // return channel 3
      if (chSubIndexes[ch]>0) return NULL;
      return oscBuf[2];
      break;
    case OPN_CH_PSG:
      // the envelope channel lacks osc
      if (chSubIndexes[ch]>=3) return NULL;
      return oscBufSSG[chSubIndexes[ch]];
      break;
    case OPN_CH_ADPCM_A:
      return oscBufA[chSubIndexes[ch]];
      break;
    case OPN_CH_ADPCM_B:
      return oscBufB[chSubIndexes[ch]];
      break;
    case OPN_CH_CSM: // CSM doesn't have chan osc
      return NULL;
      break;
  }

  return NULL;
}

// issue register writes which comprise a soft reset.
void DivPlatformOPN::softReset() {
  if (chipModel!=OPN_YM2612) {
    // reset AY
    immWrite(7,0x3f); // disable all modes
    immWrite(8,0); // volume 0
    immWrite(9,0);
    immWrite(10,0);
  }

  // reset OPN
  for (int i=0; i<3; i++) { // set SL and RR to highest
    // skip the "first" channel on YM2610
    if (i==0 && !hasFM1) continue;

    immWrite(0x80+i,0xff);
    immWrite(0x84+i,0xff);
    immWrite(0x88+i,0xff);
    immWrite(0x8c+i,0xff);
  }
  for (int i=0; i<3; i++) { // note off
    // skip the "first" channel on YM2610
    if (i==0 && !hasFM1) continue;

    immWrite(0x28,i);
  }

  if (chipModel!=OPN_YM2203) {
    // reset OPN2
    for (int i=0; i<3; i++) { // set SL and RR to highest
      // skip the "first" channel on YM2610
      if (i==0 && !hasFM1) continue;

      immWrite(0x180+i,0xff);
      immWrite(0x184+i,0xff);
      immWrite(0x188+i,0xff);
      immWrite(0x18c+i,0xff);
    }
    for (int i=0; i<3; i++) { // note off
      // skip the "first" channel on YM2610
      if (i==0 && !hasFM1) continue;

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

// reset OPN state.
// call this in your reset() function before anything else (including resetting the emulator).
void DivPlatformOPN::reset() {
  // reset the write queue
  writes.clear();
  // reset the register pool
  memset(regPool,0,512);
  // if we're dumping writes (e.g. VGM export), issue soft reset writes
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

  // TODO: this is used by forceIns(). weird I know.
  // it should be removed.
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
  csmChan[0]=DivPlatformOPN::OPNChannel();
  csmChan[0].pitchTable=&csmPitchTable;
  csmChan[0].std.setEngine(parent);

  // ADPCM-B reset
  adpcmBChan[0]=DivPlatformOPN::OPNChannel();
  adpcmBChan[0].std.setEngine(parent);
  adpcmBChan[0].vol=0xff;

  // reset cached writes
  for (int i=0; i<512; i++) {
    oldWrites[i]=-1;
    pendingWrites[i]=-1;
  }

  // default values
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

    // ADPCM limit (memory capacity)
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

  // YM2203 and YM2608 have a prescaler which changes the chip's processing rate. set it.
  if (chipModel==OPN_YM2203 || chipModel==OPN_YM2608) {
    // set prescaler
    immWrite(0x2d,0xff);
    immWrite(prescale,0xff);
  }
}

// this is an heuristic to detect long instruments and keep them going during forceIns().
#define DRSLD2R(x) \
  if (chan[i].state.op[x].dr<dr) dr=chan[i].state.op[x].dr; \
  if (chan[i].state.op[x].sl<sl) sl=chan[i].state.op[x].sl; \
  if (chan[i].state.op[x].d2r<d2r) d2r=chan[i].state.op[x].d2r;

void DivPlatformOPN::forceIns() {
  // FM
  for (int i=0; i<((chipModel==OPN_YM2203)?3:6); i++) {
    // write each operator's parameters
    for (int j=0; j<4; j++) {
      unsigned short baseAddr=chanOffs[i]|opOffs[j];
      DivInstrumentFM::Operator& op=chan[i].state.op[j];

      if (i==2 && extMode) { // extended channel - use operator volume
        if (isOpMuted[orderedOps[j]] || !op.enable) {
          rWrite(baseAddr+0x40,127);
        } else {
          rWrite(baseAddr+0x40,127-VOL_SCALE_LOG_BROKEN(127-op.tl,opChan[orderedOps[j]].outVol&0x7f,127));
        }
      } else {
        // normal mode or normal channel
        if (isMuted[i] || !op.enable) {
          rWrite(baseAddr+ADDR_TL,127);
        } else {
          // KVS is "key velocity sensitivity".
          if (KVS(i,j)) {
            rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[i].outVol&0x7f,127));
          } else {
            rWrite(baseAddr+ADDR_TL,op.tl);
          }
        }
      }

      // write all parameters
      rWrite(baseAddr+ADDR_MULT_DT,(op.mult&15)|(dtTable[op.dt&7]<<4));
      rWrite(baseAddr+ADDR_RS_AR,(op.ar&31)|(op.rs<<6));
      rWrite(baseAddr+ADDR_AM_DR,(op.dr&31)|(op.am<<7));
      rWrite(baseAddr+ADDR_DT2_D2R,op.d2r&31);
      rWrite(baseAddr+ADDR_SL_RR,(op.rr&15)|(op.sl<<4));
      rWrite(baseAddr+ADDR_SSG,op.ssgEnv&15);
    }

    // write channel parameters
    rWrite(chanOffs[i]+ADDR_FB_ALG,(chan[i].state.alg&7)|(chan[i].state.fb<<3));

    if (chipModel!=OPN_YM2203) {
      if (i==2 && extMode) {
        rWrite(chanOffs[i]+ADDR_LRAF,(IS_EXTCH_MUTED?0:(lastExtChPan<<6))|(chan[i].state.fms&7)|((chan[i].state.ams&3)<<4));
      } else {
       rWrite(chanOffs[i]+ADDR_LRAF,(isReallyMuted(i)?0:(chan[i].pan<<6))|(chan[i].state.fms&7)|((chan[i].state.ams&3)<<4));
      }
    }

    // if the channel was on, run a heuristic and see whether we should turn the channel on or not.
    // strings, pads and other sustained sounds should be replayed.
    if (chan[i].active) {
      // whether the instrument may be sustained
      bool sustained=false;
      unsigned char dr=chan[i].state.op[3].dr;
      unsigned char sl=chan[i].state.op[3].sl;
      unsigned char d2r=chan[i].state.op[3].d2r;

      // operate on carriers only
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

      // check whether the sound may be "sustained"
      if (dr<2 || (sl<15 && d2r<2)) sustained=true;
      // don't retrigger samples
      if ((i<5 || !chan[i].dacMode) && sustained) {
        // sound may be sustained - key on
        chan[i].keyOn=true;
        chan[i].freqChanged=true;
      }
    }
  }

  if (extSys) {
    // key on ExtCh
    for (int i=0; i<4; i++) {
      opChan[i].insChanged=true;
      if (opChan[i].active) {
        opChan[i].keyOn=true;
        opChan[i].freqChanged=true;
      }
    }
    // re-enable CSM if necessary
    if (extMode && csmChan[0].active) {
      csmChan[0].insChanged=true;
      csmChan[0].freqChanged=true;
      csmChan[0].keyOn=true;
    }
    // if we're not in ExtCh mode, we should disable it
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
    // ADPCM-A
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

  if (chipModel!=OPN_YM2203) {
    immWrite(0x22,lfoValue);
  }

  // ensure that all these writes go through before the YM2612 DAC can be operated, since each write takes a couple cycles away from us.
  // used by urgentWrite().
  flushFirst=true;
}

// check whether a physical FM channel is actually muted so its panning registers are set to zero (silent).
// channel 6 in YM2612 is only considered as muted if all sample channels (e.g. DualPCK) are muted.
bool DivPlatformOPN::isReallyMuted(int ch) {
  // just use isMuted[] for channels 1-5
  if (ch<5) return isMuted[ch];

  // channel 6+. get ready to check.
  bool mute=true;
  for (int i=5; i<=maxFMChan; i++) {
    if (!isMuted[i]) {
      // give up - one channel is still unmuted
      mute=false;
      break;
    }
  }
  return mute;
}

// mute an FM channel.
// ExtCh has extra logic - see muteChannel().
void DivPlatformOPN::muteChannelFM(int ch, bool mute) {
  // set mute status
  isMuted[ch]=mute;

  // only takes effect in FM channels
  if (ch<6) {
    // reset the DAC if it is being muted
    if (ch==5 && chipModel==OPN_YM2612) immWrite(0x2a,0x80);

    // update operator levels
    for (int j=0; j<4; j++) {
      unsigned short baseAddr=chanOffs[ch]|opOffs[j];
      DivInstrumentFM::Operator& op=chan[ch].state.op[j];
      if (isMuted[ch] || !op.enable) {
        rWrite(baseAddr+ADDR_TL,127);
      } else {
        // KVS is "key velocity sensitivity".
        if (KVS(ch,j)) {
          rWrite(baseAddr+ADDR_TL,127-VOL_SCALE_LOG_BROKEN(127-op.tl,chan[ch].outVol&0x7f,127));
        } else {
          rWrite(baseAddr+ADDR_TL,op.tl);
        }
      }
    }
  } else {
    // sample channel - force it to the DAC channel
    ch=5;
  }

  // now write panning
  if (chipModel!=OPN_YM2203) {
    rWrite(chanOffs[ch]+ADDR_LRAF,(isReallyMuted(ch)?0:(chan[ch].pan<<6))|(chan[ch].state.fms&7)|((chan[ch].state.ams&3)<<4));
  }
}

// mute a channel.
void DivPlatformOPN::muteChannel(int rootch, bool mute) {
  int ch=chSubIndexes[rootch];
  switch (chTypes[rootch]) {
    case OPN_CH_FM:
    case OPN_CH_FM_DAC:
      muteChannelFM(ch,mute);
      break;
    case OPN_CH_EXTCH:
      // set op mute status
      isOpMuted[ch]=mute;

      // mute the second channel
      muteChannelFM(2,IS_EXTCH_MUTED);

      // if we're in ExtCh mode, update operator levels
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

        // write panning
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

// tells all channels that an instrument has been modified.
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
  if (csmChan[0].ins==ins) {
    csmChan[0].insChanged=true;
  }
}

// communicates the deletion of an instrument to all channels.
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
  csmChan[0].std.notifyInsDeletion((DivInstrument*)ins);
}

// update pitch tables.
void DivPlatformOPN::notifyPitchTable(int sample) {
  csmPitchTable.init(parent->song.tuning,chipClock,CHIP_DIVIDER,0x400,true,parent->song.compatFlags.linearPitch);
  dacSamplePitchTable.update<OPNChannel>(chan,10,parent->song.tuning,1,1,0x3ffff,false,parent->song.compatFlags.linearPitch,sample);
  ay->notifyPitchTable(sample);
}

// set rates of all osc buffers. call during setFlags().
void DivPlatformOPN::setOscRates(unsigned int r) {
  for (int i=0; i<10; i++) {
    oscBuf[i]->setRate(r);
  }
  for (int i=0; i<3; i++) {
    oscBufSSG[i]->setRate(r);
  }
  for (int i=0; i<6; i++) {
    oscBufA[i]->setRate(r);
  }
  oscBufB[0]->setRate(r);
}

// initialize DivPlatformOPN.
// should be called at the beginning of your init() function.
int DivPlatformOPN::init(DivEngine* p, int channels, int sugRate, const DivConfig& flags) {
  // SSG is a YM2149-like chip
  ayFlags.set("chipType",1);
  // set the engine
  parent=p;
  // initialize pitch tables for sample channels
  dacSamplePitchTable.init(parent);

  // allocate chan osc
  for (int i=0; i<10; i++) {
    oscBuf[i]=new DivDispatchOscBuffer;
  }
  for (int i=0; i<3; i++) {
    oscBufSSG[i]=new DivDispatchOscBuffer;
  }
  for (int i=0; i<6; i++) {
    oscBufA[i]=new DivDispatchOscBuffer;
  }
  oscBufB[0]=new DivDispatchOscBuffer;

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

// terminate DivPlatformOPN.
// call it at the end of your quit() function.
void DivPlatformOPN::quit() {
  ay->quit();
  delete ay;
  dacSamplePitchTable.destroy<OPNChannel>(chan,10);

  for (int i=0; i<10; i++) {
    delete oscBuf[i];
  }
  for (int i=0; i<3; i++) {
    delete oscBufSSG[i];
  }
  for (int i=0; i<6; i++) {
    delete oscBufA[i];
  }
  delete oscBufB[0];
}
