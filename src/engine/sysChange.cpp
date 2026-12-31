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

// sysChange.cpp: all about chip conversion and changes.

#define _USE_MATH_DEFINES
#include "engine.h"

bool DivEngine::sysChanCountChange(int firstChan, int before, int after) {
  if (song.chans-before+after>DIV_MAX_CHANS) {
    return false;
  }

  int chanMovement=after-before;
  int lastChan=firstChan+before;
  if (chanMovement!=0) {
    if (chanMovement>0) {
      // add channels
      for (int i=song.chans+chanMovement-1; i>=lastChan+chanMovement; i--) {
        swapChannels(i,i-chanMovement);
      }
      for (int i=lastChan; i<lastChan+chanMovement; i++) {
        stompChannel(i);
      }
    } else {
      // remove channels
      for (int i=lastChan+chanMovement; i<lastChan; i++) {
        stompChannel(i);
      }
      for (int i=lastChan+chanMovement; i<song.chans+chanMovement; i++) {
        swapChannels(i,i-chanMovement);
      }
    }
  }
  return true;
}

// the following code is kind of a mess.
void DivEngine::sysConversionPre(int firstChan, DivSystem fromSys, DivSystem toSys, int origChans, int newChans) {
  auto extChCommon=[this,firstChan,origChans](int ch) {
    // move ExtCh operator 4 to the first ExtCh channel
    swapChannelsAll(firstChan+ch+3,firstChan+ch);
    // move channels after the CSM one
    for (int i=(ch+5); i<origChans; i++) {
      swapChannelsAll(firstChan+i,firstChan+i-4);
    }
    // no need to stomp channels - that will happen during sysChanCountChange
  };
  switch (fromSys) {
    case DIV_SYSTEM_YM2203_EXT_NEW:
      if (toSys==DIV_SYSTEM_YM2203_NEW) {
        extChCommon(2);
      }
      break;
    case DIV_SYSTEM_YM2608_EXT_NEW:
      if (toSys==DIV_SYSTEM_YM2608_NEW) {
        extChCommon(2);
      }
      break;
    case DIV_SYSTEM_YM2610_EXT_NEW:
      if (toSys==DIV_SYSTEM_YM2610_NEW) {
        extChCommon(1);
      }
      break;
    case DIV_SYSTEM_YM2610B_EXT_NEW:
      if (toSys==DIV_SYSTEM_YM2610B_NEW) {
        extChCommon(2);
      }
      break;
    case DIV_SYSTEM_YM2612_EXT_NEW:
      if (toSys==DIV_SYSTEM_YM2612_NEW) {
        extChCommon(2);
      }
      break;
    default:
      break;
  }
}

void DivEngine::sysConversionPost(int firstChan, DivSystem fromSys, DivSystem toSys, int origChans, int newChans) {
  auto extChCommon=[this,firstChan,newChans](int ch) {
    // move channels after ExtCh
    for (int i=newChans-5; i>=(ch+1); i--) {
      swapChannelsAll(firstChan+i,firstChan+i+4);
    }
    // copy channel 3 to cover all operators
    copyChannelAll(firstChan+ch,firstChan+ch+1);
    copyChannelAll(firstChan+ch,firstChan+ch+2);
    copyChannelAll(firstChan+ch,firstChan+ch+3);
  };

  switch (fromSys) {
    case DIV_SYSTEM_YM2203_NEW:
      if (toSys==DIV_SYSTEM_YM2203_EXT_NEW) {
        extChCommon(2);
      }
      break;
    case DIV_SYSTEM_YM2608_NEW:
      if (toSys==DIV_SYSTEM_YM2608_EXT_NEW) {
        extChCommon(2);
      }
      break;
    case DIV_SYSTEM_YM2610_NEW:
      if (toSys==DIV_SYSTEM_YM2610_EXT_NEW) {
        extChCommon(1);
      }
      break;
    case DIV_SYSTEM_YM2610B_NEW:
      if (toSys==DIV_SYSTEM_YM2610B_EXT_NEW) {
        extChCommon(2);
      }
      break;
    case DIV_SYSTEM_YM2612_NEW:
      if (toSys==DIV_SYSTEM_YM2612_EXT_NEW) {
        extChCommon(2);
      }
      break;
    default:
      break;
  }
}
