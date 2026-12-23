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

// from this point onwards, another mess.

#include "engine.h"

bool DivEngine::upgradeSystem(int index, DivSystem which, int newChanCount) {
  const DivSysDef* sysDef=getSystemDef(song.system[i]);
  if (sysDef==NULL) return true;

  // if the channel count isn't nominal, don't touch the channel count
  if (song.systemChans[index]!=sysDef->chans) {
    song.system[index]=which;
    // move on - we don't have to move channels around
    return true;
  }

  if (song.chans-song.systemChans[index]+newChanCount>DIV_MAX_CHANS) {
    // if we're about to exceed the channel limit, replace the chip with Dummy System and leave the channel count untouched.
    song.system[index]=DIV_SYSTEM_DUMMY;
    // let the caller know we couldn't upgrade a chip...
    return false;
  }

  int firstChan=0;
  while (song.dispatchOfChan[firstChan]!=index) firstChan++;
  if (!sysChanCountChange(firstChan,song.systemChans[index],newChanCount)) {
    logE("it should not be failing here!");
    abort();
  }

  song.system[index]=which;
  song.systemChans[index]=newChanCount;

  return true;
}

bool DivEngine::upgradeSong() {
  bool success=true;
  logV("checking for song upgrades...");

  // calculate current number of channels
  int chansAfter=0;
  for (int i=0; i<song.systemLen; i++) {
    const DivSysDef* sysDef=getSystemDef(song.system[i]);
    if (sysDef==NULL) continue;
    chansAfter+=song.systemChans[i];
  }

  // bail out if we're already exceeding the channel limit
  if (chansAfter>DIV_MAX_CHANS) {
    logW("could not upgrade song as the channel limit has been exceeded already!");
    return false;
  }

  // upgrade legacy chips
  for (int i=0; i<song.systemLen; i++) {
    switch (system[i]) {
      case DIV_SYSTEM_YM2612:
      case DIV_SYSTEM_YM2612_DUALPCM:
        // these two do not require any special procedure.
        song.system[i]=DIV_SYSTEM_YM2612_NEW;
        break;
      case DIV_SYSTEM_YM2203:
        // add envelope channel
        if (!upgradeSystem(i,DIV_SYSTEM_YM2203_NEW,7)) success=false;
        break;
      default: // no upgrade necessary
        break;
    }
  }

  return success;
}

