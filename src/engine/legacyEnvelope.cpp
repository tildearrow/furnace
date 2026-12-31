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

// this tracker is full of messes.
// that's the result of design failures, blunders and improvisation instead of proper.planning.

#include "engine.h"
#include <fmt/printf.h>

// what does this do?
// well, it turns the disaster called envelope effects/macros into a pulchrous SSG envelope channel.
// it's not perfect, but I am gonna try my best to ensure every song works and sounds the same after conversion.
bool DivEngine::convertLegacySSGEnvelope() {
  int firstChan=0;

  // we test every chip for the presence of an SSG...
  for (int i=0; i<song.systemLen; i++) {
    if (
      song.system[i]==DIV_SYSTEM_AY8910 ||
      song.system[i]==DIV_SYSTEM_YM2203_NEW ||
      song.system[i]==DIV_SYSTEM_YM2608_NEW ||
      song.system[i]==DIV_SYSTEM_YM2610_NEW ||
      song.system[i]==DIV_SYSTEM_YM2610B_NEW ||
      song.system[i]==DIV_SYSTEM_YM2203_EXT_NEW ||
      song.system[i]==DIV_SYSTEM_YM2608_EXT_NEW ||
      song.system[i]==DIV_SYSTEM_YM2610_EXT_NEW ||
      song.system[i]==DIV_SYSTEM_YM2610B_EXT_NEW
    ) {
      // find the location of the first SSG channel...
      int firstSSGChan=-1;
      for (int j=firstChan; j<song.chans; j++) {
        // check instrument type
        if (song.chanDef[j].insType[0]==DIV_INS_AY) {
          // we found the SSG
          firstSSGChan=j;
          break;
        }
      }
 
      if (firstSSGChan==-1) {
        // we couldn't find an SSG... strange.
        // skip to the next chip.
        firstChan+=song.systemChans[i];
        continue;
      }

      // check whether we have four channels (3 square + envelope)
      // if not, add the missing channel
      if (song.systemChans[i]<4) {
        // make sure we don't exceed the channel limit
        if ((song.chans-song.systemChans[i]+4)>DIV_MAX_CHANS) {
          // oh no... we're in big trouble...
          // flee to the next chip
          firstChan+=song.systemChans[i];
          continue;
        }

        // change chip channel count
        if (!sysChanCountChange(firstChan,song.systemChans[i],4)) {
          logE("it should not be failing here!");
          abort();
        }
        song.systemChans[i]=4;
        song.recalcChans();
      }

      // keep track of the envelope channel
      int envChan=firstSSGChan+3;

      // we need to play the song.
      // the process is roughly as follows:
      // 1. walk over the song
      // 2. track instrument changes
      // 3. track effects
      // - if there is anything envelope-related, copy it to the envelope channel
      // 4. track notes
      // - if the instruments have envelope macros, create new instruments for the envelope channel and copy notes
      for (DivSubSong* subSong: song.subsonf) {
        DivPattern* pat[4];
        int effectCols[4];
        // keep track of 0Bxx/0Dxx effects
        int patStart=0;
        int curIns[3];
        unsigned short envPeriodState=0;
        unsigned char autoEnv[3];

        for (int j=firstSSGChan; j<firstSSGChan+3; j++) {
          effectCols[j-firstSSGChan]=subSong->pat[j].effectCols;
        }
        effectCols[3]=1;

        memset(curIns,-1,3*sizeof(int));
        memset(autoEnv,0,3);

        for (int j=0; j<subSong->ordersLen; j++) {
          // cache patterns of each square channel
          for (int k=firstSSGChan; k<firstSSGChan+3; k++) {
            pat[k-firstSSGChan]=subSong->pat[k].getPattern(subSong->orders.ord[k][j],false);
          }
          // make one pattern for the envelope channel
          subSong->orders.ord[firstSSGChan+3][j]=j;
          pat[3]=subSong->pat[firstSSGChan+3].getPattern(j,true);

          // play the song
          for (int k=patStart; k<subSong->patLen; k++) {
            // reset start position if we just jumped
            if (patStart!=0) patStart=0;

            for (int l=0; l<3; l++) {
              // track instrument changes
              if (pat[l]->data[DIV_PAT_INS]!=-1) {
                curIns[l]=pat[l]->data[DIV_PAT_INS];
              }

              // check channel effects
              for (int m=0; m<effectCols[l]; m++) {
                int val=pat[l]->data[DIV_PAT_FXVAL(m)];
                if (val<0) val=0;

                switch (pat[l]->data[DIV_PAT_FX(m)]) {
                  case 0x23: // env period low byte
                    envPeriodState&=0xff00;
                    envPeriodState|=(val&0xff);
                    break;
                  case 0x24: // env period high byte
                    envPeriodState&=0xff;
                    envPeriodState|=(val&0xff)<<8;
                    break;
                  case 0x25: // slide up
                    break;
                  case 0x26: // slide down
                    break;
                  case 0x29: // auto env
                    break;
                }
              }
            }
          }
        }
      }
    }

    firstChan+=song.systemChans[i];
  }
  return false;
}
