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

      // we need to play the song.
      // the process is roughly as follows:
      // 1. walk over the song
      // 2. track instrument changes
      // 3. track effects
      // - if there is anything envelope-related, copy it to the envelope channel
      // 4. track notes
      // - if the instruments have envelope macros, create new instruments for the envelope channel and copy notes
      
    }

    firstChan+=song.systemChans[i];
  }
  return false;
}
