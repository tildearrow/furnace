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

bool DivEngine::upgradeSystem(int index, DivSystem which, int newChanCount, bool specialCaseForNeoGeoCD) {
  const DivSysDef* sysDef=getSystemDef(song.system[index]);
  if (sysDef==NULL) return true;

  // if the channel count isn't nominal, don't touch the channel count
  if (song.systemChans[index]!=sysDef->channels && (!specialCaseForNeoGeoCD || song.systemChans[index]!=sysDef->channels-1)) {
    song.system[index]=which;
    // move on - we don't have to move channels around
    // however tell the caller that one chip needs attention
    return false;
  }

  logV("upgrading chip %d (%s) to %s with %d channels...",index,sysDef->name,getSystemName(which),newChanCount);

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
  int firstChan=0;
  for (int i=0; i<song.systemLen; i++) {
    switch (song.system[i]) {
      case DIV_SYSTEM_YM2612:
      case DIV_SYSTEM_YM2612_DUALPCM:
        // these two do not require any special procedure.
        song.system[i]=DIV_SYSTEM_YM2612_NEW;
        break;
      case DIV_SYSTEM_YM2612_EXT:
      case DIV_SYSTEM_YM2612_CSM:
        // add CSM channel and move things around
        if (!upgradeSystem(i,DIV_SYSTEM_YM2612_EXT_NEW,10)) {
          success=false;
          break;
        }
        for (int j=8; j>=6; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+1);
        }
        break;
      case DIV_SYSTEM_YM2612_DUALPCM_EXT:
        // move things around
        if (!upgradeSystem(i,DIV_SYSTEM_YM2612_EXT_NEW,11)) {
          success=false;
          break;
        }
        for (int j=9; j>=6; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+1);
        }
        break;
      case DIV_SYSTEM_YM2203:
        // add envelope channel
        if (!upgradeSystem(i,DIV_SYSTEM_YM2203_NEW,7)) success=false;
        break;
      case DIV_SYSTEM_YM2203_EXT:
        // add envelope and CSM channels, then move things around
        if (!upgradeSystem(i,DIV_SYSTEM_YM2203_EXT_NEW,10)) {
          success=false;
          break;
        }
        for (int j=8; j>=6; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+1);
        }
        break;
      case DIV_SYSTEM_YM2203_CSM:
        // add envelope and CSM channels
        if (!upgradeSystem(i,DIV_SYSTEM_YM2203_EXT_NEW,10)) success=false;
        break;
      case DIV_SYSTEM_YM2608:
        // add envelope channel and move things around
        if (!upgradeSystem(i,DIV_SYSTEM_YM2608_NEW,17)) {
          success=false;
          break;
        }
        for (int j=15; j>=9; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+1);
        }
        break;
      case DIV_SYSTEM_YM2608_EXT:
        // add envelope and CSM channels, then move things around
        if (!upgradeSystem(i,DIV_SYSTEM_YM2608_EXT_NEW,21)) {
          success=false;
          break;
        }
        // RSS/ADPCM
        for (int j=18; j>=12; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+2);
        }
        // SSG
        for (int j=11; j>=6; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+1);
        }
        break;
      case DIV_SYSTEM_YM2608_CSM:
        // add envelope channel and move things around
        if (!upgradeSystem(i,DIV_SYSTEM_YM2608_EXT_NEW,21)) {
          success=false;
          break;
        }
        // RSS/ADPCM
        for (int j=19; j>=13; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+1);
        }
        // FM
        for (int j=9; j>=6; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+1);
        }
        break;
      case DIV_SYSTEM_YM2610_FULL:
        // add envelope channel and move things around
        if (!upgradeSystem(i,DIV_SYSTEM_YM2610_NEW,15,true)) {
          success=false;
          break;
        }
        for (int j=13; j>=7; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+1);
        }
        break;
      case DIV_SYSTEM_YM2610_FULL_EXT:
        // add envelope and CSM channels, then move things around
        if (!upgradeSystem(i,DIV_SYSTEM_YM2610_EXT_NEW,19,true)) {
          success=false;
          break;
        }
        // ADPCM
        for (int j=16; j>=10; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+2);
        }
        // SSG
        for (int j=9; j>=5; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+1);
        }
        break;
      case DIV_SYSTEM_YM2610_CSM:
        // add envelope channel and move things around
        if (!upgradeSystem(i,DIV_SYSTEM_YM2610_EXT_NEW,19)) {
          success=false;
          break;
        }
        // ADPCM
        for (int j=17; j>=11; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+1);
        }
        // FM
        for (int j=6; j>=5; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+1);
        }
        break;
      case DIV_SYSTEM_YM2610B:
        // add envelope channel and move things around
        if (!upgradeSystem(i,DIV_SYSTEM_YM2610B_NEW,17)) {
          success=false;
          break;
        }
        for (int j=15; j>=9; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+1);
        }
        break;
      case DIV_SYSTEM_YM2610B_EXT:
        // add envelope and CSM channels, then move things around
        if (!upgradeSystem(i,DIV_SYSTEM_YM2610B_EXT_NEW,21)) {
          success=false;
          break;
        }
        // ADPCM
        for (int j=18; j>=12; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+2);
        }
        // SSG
        for (int j=11; j>=6; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+1);
        }
        break;
      case DIV_SYSTEM_YM2610B_CSM:
        // add envelope channel and move things around
        if (!upgradeSystem(i,DIV_SYSTEM_YM2610B_EXT_NEW,21)) {
          success=false;
          break;
        }
        // ADPCM
        for (int j=19; j>=13; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+1);
        }
        // FM
        for (int j=9; j>=6; j--) {
          swapChannelsAll(firstChan+j,firstChan+j+1);
        }
        break;
      default: // no upgrade necessary
        break;
    }
    firstChan+=song.systemChans[i];
  }

  return success;
}

